#include <httplib.h>  // first: it must come before windows.h

#include "server/server.h"

#include <nlohmann/json.hpp>
#include <qrcodegen.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

#include "audio/media.h"
#include "audio/player.h"
#include "core/files.h"
#include "core/health.h"
#include "core/lyrics.h"
#include "core/playlist_file.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"
#include "server/converted.h"
#include "server/discovery.h"
#include "server/levelling.h"
#include "server/network.h"
#include "server/web_assets.h"

namespace lazy {
namespace {

using nlohmann::json;
constexpr const char* kCookie = "lazyplayer";
constexpr const char* kWords = "words";  // the setting that keeps the tray menu's language

std::string extension(const std::filesystem::path& path) {
    auto ext = toUtf8(path.extension());
    std::ranges::transform(ext, ext.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext;
}

std::string mimeType(const std::filesystem::path& path) {
    const auto ext = extension(path);
    if (ext == ".html") return "text/html; charset=utf-8";
    if (ext == ".js") return "text/javascript; charset=utf-8";
    if (ext == ".css") return "text/css; charset=utf-8";
    if (ext == ".svg") return "image/svg+xml";
    if (ext == ".flac") return "audio/flac";
    if (ext == ".mp3") return "audio/mpeg";
    if (ext == ".wav") return "audio/wav";
    if (ext == ".m4a") return "audio/mp4";
    if (ext == ".ogg" || ext == ".oga" || ext == ".opus") return "audio/ogg";
    return "application/octet-stream";
}

void fail(httplib::Response& res, int status, const char* message) {
    res.status = status;
    res.set_content(json{{"error", message}}.dump(), "application/json");
}

void send(httplib::Response& res, const json& body) {
    res.set_header("Cache-Control", "no-store");
    res.set_content(body.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");
}

json toJson(const TrackSummary& t) {
    // The path stays private: other devices have no use for it.
    return {{"id", t.id},           {"title", t.title}, {"artist", t.artist},
            {"album", t.album},     {"albumId", t.albumId}, {"artwork", t.artwork},
            {"disc", t.disc},       {"track", t.track}, {"duration", static_cast<double>(t.durationMs) / 1000},
            {"playable", isPlayable(t)}};
}
json toJson(const AlbumSummary& a) {
    return {{"id", a.id},         {"title", a.title}, {"artist", a.artist},
            {"year", a.year},     {"tracks", a.tracks}, {"discs", a.discs},
            {"duration", static_cast<double>(a.durationMs) / 1000}, {"artwork", a.artwork}};
}
json toJson(const ArtistSummary& a) {
    return {{"id", a.id}, {"name", a.name}, {"albums", a.albums}, {"tracks", a.tracks}};
}
json toJson(const PlaylistSummary& p) {
    return {{"id", p.id}, {"name", p.name}, {"tracks", p.tracks}, {"duration", static_cast<double>(p.durationMs) / 1000}};
}
json toJson(const PlayedTrack& p) { return {{"track", toJson(p.track)}, {"last", p.last}, {"times", p.times}}; }
json toJson(const LyricLine& l) { return {{"time", l.time}, {"text", l.text}}; }
json toJson(const FolderSummary& f) { return {{"root", f.root}, {"path", f.path}, {"name", f.name}, {"tracks", f.tracks}}; }
json toJson(const PlaylistItem& i) { return {{"item", i.id}, {"track", toJson(i.track)}}; }
json toJson(const GenreSummary& g) { return {{"id", g.id}, {"name", g.name}, {"albums", g.albums}}; }

template <typename T>
json toJson(const std::vector<T>& list) {
    json out = json::array();
    for (const auto& item : list) out.push_back(toJson(item));
    return out;
}

std::int64_t number(const std::string& text, std::int64_t fallback = 0) {
    std::int64_t value = fallback;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

// Reads a value of the right type from a request, or nothing.
template <typename T>
std::optional<T> field(const json& body, const char* name) {
    if (!body.is_object() || !body.contains(name)) return std::nullopt;
    const auto& value = body[name];
    if constexpr (std::is_same_v<T, bool>) {
        if (!value.is_boolean()) return std::nullopt;
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!value.is_string()) return std::nullopt;
    } else if constexpr (std::is_integral_v<T>) {
        if (!value.is_number_integer() || value.template get<std::int64_t>() < 0) return std::nullopt;
    } else {
        if (!value.is_number()) return std::nullopt;
    }
    return value.template get<T>();
}

std::vector<std::int64_t> idList(const json& body, const char* name) {
    std::vector<std::int64_t> ids;
    if (body.is_object() && body.contains(name) && body[name].is_array())
        for (const auto& id : body[name])
            if (id.is_number_integer()) ids.push_back(id.get<std::int64_t>());
    return ids;
}

constexpr std::array<const char*, 3> kRepeatNames = {"off", "all", "one"};
constexpr std::array<const char*, 3> kLevelNames = {"off", "songs", "albums"};

// Two programs must not share a port, or the second copy would appear to start and
// then receive only some of the requests. The library's own default allows it.
void ownPort(socket_t s) {
#ifdef _WIN32
    const int option = SO_EXCLUSIVEADDRUSE;
#else
    const int option = SO_REUSEADDR;  // here this only means restarting without a wait
#endif
    const int on = 1;
    setsockopt(s, SOL_SOCKET, option, reinterpret_cast<const char*>(&on), sizeof(on));
}

// A QR code as a picture, with the white border that cameras need.
std::string qrPicture(const std::string& text) {
    const auto qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
    const auto size = std::to_string(qr.getSize() + 8);
    std::string path;
    for (int y = 0; y < qr.getSize(); ++y)
        for (int x = 0; x < qr.getSize(); ++x)
            if (qr.getModule(x, y))
                path += "M" + std::to_string(x + 4) + " " + std::to_string(y + 4) + "h1v1h-1z";
    return "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 " + size + " " + size +
           "\" shape-rendering=\"crispEdges\"><path fill=\"#fff\" d=\"M0 0h" + size + "v" + size +
           "H0z\"/><path d=\"" + path + "\"/></svg>";
}

struct SavedSharing {
    bool on = false;
    std::vector<Device> devices;
};

SavedSharing readSharing(const std::filesystem::path& file) {
    SavedSharing out;
    if (file.empty()) return out;
    try {
        const auto saved = json::parse(readFile(file));
        out.on = saved.at("on").get<bool>();
        for (const auto& d : saved.at("devices")) {
            Device device{d.at("id").get<std::string>(), d.at("name").get<std::string>(),
                          d.at("token").get<std::string>(), d.at("seen").get<std::int64_t>()};
            if (device.token.size() == 64) out.devices.push_back(std::move(device));
        }
    } catch (const json::exception&) {
        // Without a readable file, sharing is off and devices have to pair again.
        return {};
    }
    return out;
}

}  // namespace

struct Server::Impl {
    // One port. "shared" is the one for other devices.
    struct Listener {
        explicit Listener(bool isShared) : shared(isShared) {}
        httplib::Server http;
        std::thread thread;
        const bool shared;
        int port = 0;
    };

    Player& player;
    Catalog& catalog;
    const ServerOptions options;
    const std::string instanceId = randomId();
    Listener local{false};

    std::mutex switchMutex;  // held while sharing is being turned on or off
    mutable std::mutex mutex;  // guards the members below
    std::unique_ptr<Listener> shared;
    std::unique_ptr<Announcer> announcer;
    std::string problem;  // why sharing could not be turned on, or ""
    bool remembered = false;  // the sharing switch, as saved
    mutable std::vector<std::string> addresses;
    mutable std::chrono::steady_clock::time_point addressesRead{};

    Access access;
    ConvertedFiles converted;
    Levelling levelling;
    // While another device plays, this computer should not go to sleep. It fetches a whole
    // song in seconds, so this looks ahead to the end of the song.
    std::atomic<std::chrono::steady_clock::rep> streamingUntil = 0;

    // Numbers the states that are sent, so that a browser can ignore one that arrives late.
    mutable std::mutex stateMutex;
    mutable std::int64_t stateNumber =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();

    mutable std::mutex healthMutex;  // guards the members below
    std::optional<FilePlan> plan;    // what the page showed last
    std::string planId;
    std::optional<WorkResult> lastWork;
    std::atomic<bool> planCancelled = false;

    std::mutex eventMutex;
    std::condition_variable eventWake;
    bool stopping = false;

    Impl(Player& p, Catalog& c, ServerOptions o) : Impl(p, c, o, readSharing(o.sharingFile)) {}
    Impl(Player& p, Catalog& c, ServerOptions o, SavedSharing saved)
        : player(p), catalog(c), options(std::move(o)), remembered(saved.on),
          access(std::move(saved.devices), [this](const std::vector<Device>& devices) { save(devices); }),
          converted(options.convertedFolder), levelling(catalog, player) {
        routes(local);
    }

    // Called by "access" while it is locked, so this must not use it.
    void save(const std::vector<Device>& devices) const {
        if (options.sharingFile.empty()) return;
        json list = json::array();
        for (const auto& d : devices)
            list.push_back({{"id", d.id}, {"name", d.name}, {"token", d.token}, {"seen", d.seen}});
        std::scoped_lock lock(mutex);
        writeFile(options.sharingFile, json{{"on", remembered}, {"devices", list}}.dump());
    }

    bool listen(Listener& l, const std::string& address, int port) {
        l.http.set_socket_options(ownPort);
        if (port == 0) {
            l.port = l.http.bind_to_any_port(address);
            if (l.port <= 0) return false;
        } else {
            if (!l.http.bind_to_port(address, port)) return false;
            l.port = port;
        }
        l.thread = std::thread([&l] { l.http.listen_after_bind(); });
        l.http.wait_until_ready();
        return true;
    }

    bool startSharing() {
        std::scoped_lock switching(switchMutex);
        {
            std::scoped_lock lock(mutex);
            if (shared) return true;
        }
        auto listener = std::make_unique<Listener>(true);
        routes(*listener);
        const int port = options.port == 0 ? 0 : options.port + 1;
        const bool ok = listen(*listener, options.shareAddress, port);
        std::unique_ptr<Announcer> announce;
        if (ok && options.announce) announce = std::make_unique<Announcer>(computerName(), instanceId, listener->port);
        std::scoped_lock lock(mutex);
        problem = ok ? "" : "Port " + std::to_string(port) + " is used by another program, so sharing could not start.";
        if (!ok) return false;
        shared = std::move(listener);
        announcer = std::move(announce);
        return true;
    }

    // Returns when every device has been disconnected.
    void stopSharing() {
        std::scoped_lock switching(switchMutex);
        std::unique_ptr<Listener> listener;
        std::unique_ptr<Announcer> announce;
        {
            std::scoped_lock lock(mutex);
            listener = std::move(shared);
            announce = std::move(announcer);
            problem.clear();
        }
        if (!listener) return;
        listener->http.stop();
        listener->thread.join();
    }

    void setSharing(bool on) {
        if (on) startSharing();
        else stopSharing();
        {
            std::scoped_lock lock(mutex);
            remembered = on && shared;
        }
        access.save();
    }

    int sharePort() const {
        std::scoped_lock lock(mutex);
        return shared ? shared->port : 0;
    }

    // Every address other devices could use, the most likely one first.
    std::vector<std::string> shareUrls() const {
        std::scoped_lock lock(mutex);
        std::vector<std::string> out;
        if (!shared) return out;
        // Looking them up takes a moment, and they seldom change.
        const auto now = std::chrono::steady_clock::now();
        if (addressesRead == std::chrono::steady_clock::time_point{} || now - addressesRead > std::chrono::seconds(5)) {
            addresses = localAddresses();
            addressesRead = now;
        }
        for (const auto& address : addresses)
            out.push_back("http://" + address + ":" + std::to_string(shared->port));
        return out;
    }

    // Opens the page and pairs in one step. The code is after the "#", so browsers
    // do not send it to the server or keep it in the address of other requests.
    std::string pairingLink() const {
        const auto urls = shareUrls();
        return urls.empty() ? "" : urls[0] + "/#/pair/" + access.code();
    }

    json sharingState() const {
        json devices = json::array();
        for (const auto& d : access.devices()) devices.push_back({{"id", d.id}, {"name", d.name}, {"seen", d.seen}});
        json body{{"on", sharePort() != 0}, {"urls", shareUrls()}, {"code", access.code()}, {"devices", devices}};
        std::scoped_lock lock(mutex);
        body["problem"] = problem;
        return body;
    }

    json state(bool isHost) const {
        std::scoped_lock order(stateMutex);
        const auto s = player.state();
        const auto scan = catalog.status();
        const auto current = s.key ? catalog.track(s.track) : std::nullopt;
        const auto failed = s.failures ? catalog.track(s.failedTrack) : std::nullopt;
        json body{
            {"number", ++stateNumber},
            {"isHost", isHost},
            {"version", options.version},
            {"player",
             {{"available", s.available},
              {"playing", s.playing},
              {"position", s.position},
              {"duration", s.duration},
              {"volume", s.volume},
              {"shuffle", s.shuffle},
              {"repeat", kRepeatNames[static_cast<std::size_t>(s.repeat)]},
              {"key", s.key},
              {"track", current ? toJson(*current) : json()},
              {"queueVersion", s.queueVersion},
              {"failures", s.failures},
              {"failedTitle", failed ? failed->title : ""}}},
            {"levelling",
             {{"mode", kLevelNames[static_cast<std::size_t>(levelling.mode())]}, {"left", levelling.left()}}},
            {"library",
             {{"version", scan.version},
              {"lists", scan.lists},
              {"scanning", scan.running},
              {"done", scan.done},
              {"total", scan.total}}},
        };
        if (isHost) {
            body["library"]["changing"] = scan.changing;
            body["library"]["problem"] = scan.problem;  // may name folders, so only for the host
            body["sharing"] = sharingState();  // has the pairing code
        }
        return body;
    }

    void sendState(bool isHost, httplib::Response& res) const { send(res, state(isHost)); }

    // Sends the state now and after every change, for as long as the page is open.
    void sendEvents(const httplib::Request& req, httplib::Response& res, bool isHost) {
        using Clock = std::chrono::steady_clock;
        struct Sent {
            std::string text;  // without the parts that change all the time
            double position = 0;
            bool playing = false;
            Clock::time_point at{};
        };
        res.set_header("Cache-Control", "no-store");
        res.set_chunked_content_provider(
            "text/event-stream",
            [this, isHost, token = tokenOf(req), sent = std::make_shared<Sent>()](std::size_t, httplib::DataSink& sink) {
                {
                    std::unique_lock lock(eventMutex);
                    if (sent->at != Clock::time_point{})
                        eventWake.wait_for(lock, std::chrono::milliseconds(200), [this] { return stopping; });
                    if (stopping) return false;
                }
                // Ending the stream makes a removed device ask again, and be refused.
                if (!isHost && !access.isPaired(token)) return false;
                auto body = state(isHost);
                const auto full = body.dump(-1, ' ', false, json::error_handler_t::replace);
                const double position = body["player"]["position"];
                body.erase("number");
                body["player"].erase("position");
                auto text = body.dump(-1, ' ', false, json::error_handler_t::replace);

                // The page moves the position along by itself, so only jumps are news.
                const auto now = Clock::now();
                const double passed = std::chrono::duration<double>(now - sent->at).count();
                const double expected = sent->position + (sent->playing ? passed : 0);
                std::string message;
                if (text != sent->text || std::abs(position - expected) > 0.3) {
                    message = "data: " + full + "\n\n";
                    *sent = {std::move(text), position, body["player"]["playing"].get<bool>(), now};
                } else if (passed > 15) {
                    message = "data: " + full + "\n\n";  // also finds out if the page has gone
                    sent->position = position;
                    sent->at = now;
                }
                return message.empty() || sink.write(message.data(), message.size());
            });
    }

    static std::string tokenOf(const httplib::Request& req) {
        return cookieValue(req.get_header_value("Cookie"), kCookie);
    }
    // Renewed on use, because browsers forget cookies after about a year.
    static void setToken(httplib::Response& res, const std::string& token) {
        res.set_header("Set-Cookie",
                       std::string(kCookie) + "=" + token + "; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict");
    }

    void control(const httplib::Request& req, httplib::Response& res, bool isHost) {
        const std::string action = req.matches[1];
        const auto body = json::parse(req.body, nullptr, false);
        if (action == "play") {
            if (!player.play()) return fail(res, 409, "There is nothing to play on the host");
        } else if (action == "pause") {
            player.pause();
        } else if (action == "next") {
            player.next();
        } else if (action == "previous") {
            player.previous();
        } else if (action == "shuffle") {
            const auto on = field<bool>(body, "value");
            if (!on) return fail(res, 400, "The value must be true or false");
            player.setShuffle(*on);
        } else if (action == "repeat") {
            const auto name = field<std::string>(body, "value").value_or("");
            const auto it = std::ranges::find(kRepeatNames, name);
            if (it == kRepeatNames.end()) return fail(res, 400, "The value must be off, all or one");
            player.setRepeat(static_cast<Repeat>(it - kRepeatNames.begin()));
        } else {
            const auto value = field<double>(body, "value");
            if (!value) return fail(res, 400, "A numeric value is required");
            if (action == "volume") player.setVolume(static_cast<float>(*value));
            else if (!player.seek(*value)) return fail(res, 409, "Nothing is loaded");
        }
        sendState(isHost, res);
    }

    void changeQueue(const httplib::Request& req, httplib::Response& res, bool isHost) {
        const std::string action = req.matches[1];
        const auto body = json::parse(req.body, nullptr, false);
        if (action == "clear") {
            player.clear();
        } else if (action == "play" || action == "add") {
            const auto tracks = catalog.tracks(idList(body, "tracks"));
            auto start = field<std::size_t>(body, "start").value_or(0);
            auto items = queueItems(tracks, &start);
            if (items.empty()) return fail(res, 409, "None of these tracks can be played yet");
            if (action == "play") {
                // "shuffle" turns shuffle on or off as part of starting to play.
                if (const auto shuffle = field<bool>(body, "shuffle")) player.setShuffle(*shuffle);
                player.setQueue(std::move(items), start, true);
            } else if (field<bool>(body, "next").value_or(false)) {
                player.insertNext(std::move(items));
            } else {
                player.append(std::move(items));
            }
        } else {
            const auto key = field<std::uint64_t>(body, "key").value_or(0);
            const bool ok = action == "jump"     ? player.jump(key)
                            : action == "remove" ? player.remove(key)
                                                 : player.move(key, field<std::size_t>(body, "to").value_or(0));
            if (!ok) return fail(res, 409, "The queue has changed. Try again.");
        }
        sendState(isHost, res);
    }

    void sendQueue(httplib::Response& res) const {
        // The version is read first: if the queue changes now, the client asks again.
        const auto version = player.state().queueVersion;
        json items = json::array();
        const auto queue = player.queue();
        std::vector<std::int64_t> ids;
        for (const auto& item : queue) ids.push_back(item.track);
        const auto tracks = catalog.tracks(ids);
        std::size_t t = 0;
        for (const auto& item : queue) {
            if (t < tracks.size() && tracks[t].id == item.track)
                items.push_back({{"key", item.key}, {"track", toJson(tracks[t++])}});
            else  // no longer in the library
                items.push_back({{"key", item.key},
                                 {"track", toJson(TrackSummary{item.track, toUtf8(item.path.stem())})}});
        }
        send(res, {{"version", version}, {"items", items}});
    }

    void sendFolders(httplib::Response& res) const {
        send(res, catalog.read([](const Library& l) {
            json attention = json::object();
            for (const auto& item : l.needsAttention()) attention[item.reason].push_back(item.path);
            const auto c = l.counts();
            return json{{"folders", l.folders()}, {"tracks", c.tracks},           {"albums", c.albums},
                        {"artists", c.artists},   {"unavailable", c.unavailable}, {"attention", attention}};
        }));
    }

    void changeFolders(const httplib::Request& req, httplib::Response& res) {
        const std::string action = req.matches[1];
        if (action != "scan") {
            const auto path = field<std::string>(json::parse(req.body, nullptr, false), "path").value_or("");
            if (path.empty()) return fail(res, 400, "A folder is required");
            if (action == "add") {
                const auto folder = fromUtf8(path);
                if (!folder.is_absolute()) return fail(res, 400, "Enter the full path of the folder");
                if (!catalog.addFolder(folder)) return fail(res, 404, "That folder was not found");
            } else if (!catalog.removeFolder(path)) {
                return fail(res, 409, "Wait for the scan to finish first");
            }
        }
        if (action != "remove") catalog.startScan();
        sendFolders(res);
    }

    void sendTrack(const httplib::Request& req, httplib::Response& res) {
        const auto track = catalog.track(number(req.matches[1]));
        auto path = track ? fromUtf8(track->path) : std::filesystem::path();
        std::error_code error;
        if (!track || !std::filesystem::is_regular_file(path, error))
            return fail(res, 404, "That track is not available");
        const auto ext = extension(path);
        if (ext != ".mp3" && ext != ".flac" && ext != ".wav") {
            // The browser says what else it can play, such as "aac,opus".
            const auto codec = mimeType(path).starts_with("audio/") ? mediaCodec(path) : "";
            const auto can = "," + req.get_param_value("can") + ",";
            if (codec.empty() || can.find("," + codec + ",") == std::string::npos) path = converted.get(path);
            if (path.empty()) return fail(res, 500, "That track could not be converted for this device");
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(track->durationMs) +
                           std::chrono::minutes(2);
        streamingUntil = std::max(streamingUntil.load(), until.time_since_epoch().count());
        res.set_header("Cache-Control", "no-store");
        res.set_file_content(toUtf8(path), mimeType(path));
    }

    static std::string playlistName(const json& body) {
        auto name = decodeUtf8(tidy(field<std::string>(body, "name").value_or("")));
        name.resize(std::min<std::size_t>(name.size(), 100));
        return encodeUtf8(name);
    }

    void changePlaylist(const httplib::Request& req, httplib::Response& res) {
        const std::string action = req.matches[1];
        const auto body = json::parse(req.body, nullptr, false);
        const auto id = field<std::int64_t>(body, "id").value_or(0);
        const auto item = field<std::int64_t>(body, "item").value_or(0);
        const auto name = playlistName(body);
        if (name.empty() && (action == "create" || action == "rename")) return fail(res, 400, "Enter a name");
        if (action == "create") {
            const auto made = catalog.changeLists([&](Library& l) {
                const auto playlist = l.createPlaylist(name);
                l.addToPlaylist(playlist, idList(body, "tracks"));
                return playlist;
            });
            return send(res, {{"id", made}});
        }
        const bool ok = catalog.changeLists([&](Library& l) {
            if (action == "rename") return l.renamePlaylist(id, name);
            if (action == "delete") return l.deletePlaylist(id);
            if (action == "add") return l.addToPlaylist(id, idList(body, "tracks"));
            if (action == "remove") return l.removeFromPlaylist(id, item);
            return l.moveInPlaylist(id, item, field<std::int64_t>(body, "before").value_or(0));
        });
        ok ? send(res, json::object()) : fail(res, 409, "The playlist has changed. Try again.");
    }

    void listeningRoutes(httplib::Server& http, bool isHost) {
        http.Post("/api/levelling", [this, isHost](const auto& req, auto& res) {
            const auto name = field<std::string>(json::parse(req.body, nullptr, false), "value").value_or("");
            const auto it = std::ranges::find(kLevelNames, name);
            if (it == kLevelNames.end()) return fail(res, 400, "The value must be off, songs or albums");
            levelling.setMode(static_cast<Levelling::Mode>(it - kLevelNames.begin()));
            sendState(isHost, res);
        });
        // For devices that play the music themselves.
        http.Get(R"(/api/tracks/(\d+)/level)", [this](const auto& req, auto& res) {
            send(res, {{"level", levelling.level(number(req.matches[1]))}});
        });
        http.Get(R"(/api/tracks/(-?\d+)/lyrics)", [this](const auto& req, auto& res) {
            const auto track = catalog.track(number(req.matches[1]));
            send(res, track ? toJson(lyricsFor(fromUtf8(track->path))) : json::array());
        });
        http.Get("/api/history", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) {
                return json{{"recent", toJson(l.recentlyPlayed(100))}, {"most", toJson(l.mostPlayed(100))}};
            }));
        });
        http.Post("/api/history", [this](const auto& req, auto& res) {
            const auto track = field<std::int64_t>(json::parse(req.body, nullptr, false), "track").value_or(0);
            catalog.recordPlay(track);
            send(res, json::object());
        });
        if (isHost)
            http.Post("/api/history/clear", [this](const auto&, auto& res) {
                catalog.changeLists([](Library& l) { l.clearHistory(); return 0; });
                send(res, json::object());
            });
    }

    void listRoutes(httplib::Server& http) {
        http.Get("/api/playlists", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) { return toJson(l.playlists()); }));
        });
        http.Get(R"(/api/playlists/(\d+))", [this](const auto& req, auto& res) {
            const auto id = number(req.matches[1]);
            const auto body = catalog.read([&](const Library& l) {
                const auto p = l.playlist(id);
                return p ? json{{"playlist", toJson(*p)}, {"items", toJson(l.playlistItems(id))}} : json();
            });
            body.is_null() ? fail(res, 404, "That playlist no longer exists") : send(res, body);
        });
        http.Post("/api/playlists/(create|rename|delete|add|remove|move)",
                  [this](const auto& req, auto& res) { changePlaylist(req, res); });
        http.Get("/api/favourites", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) { return toJson(l.favourites()); }));
        });
        http.Post("/api/favourites", [this](const auto& req, auto& res) {
            const auto body = json::parse(req.body, nullptr, false);
            const auto on = field<bool>(body, "on");
            const auto track = field<std::int64_t>(body, "track").value_or(0);
            if (!on) return fail(res, 400, "The value must be true or false");
            if (!catalog.changeLists([&](Library& l) { return l.setFavourite(track, *on); }))
                return fail(res, 404, "Only music in the library can be a favourite");
            send(res, json::object());
        });
    }

    void sendStartup(httplib::Response& res) const {
        send(res, {{"possible", static_cast<bool>(options.startsWithSystem)},
                   {"on", options.startsWithSystem && options.startsWithSystem()}});
    }

    void importPlaylist(const httplib::Request& req, httplib::Response& res) {
        const auto name = tidy(req.get_param_value("name"));
        const auto entries = readM3u(req.body);
        if (entries.empty()) return fail(res, 400, "No songs are listed in that file");
        std::size_t found = 0;
        const auto id = catalog.changeLists([&](Library& l) -> std::int64_t {
            const auto library = l.trackPaths();
            std::vector<std::string> paths;
            for (const int i : matchPaths(entries, library))
                if (i >= 0) paths.push_back(library[static_cast<std::size_t>(i)]);
            const auto ids = l.trackIds(paths);
            found = ids.size();
            if (ids.empty()) return 0;
            const auto playlist = l.createPlaylist(name.empty() ? "Imported playlist" : name.substr(0, 400));
            l.addToPlaylist(playlist, ids);
            return playlist;
        });
        if (!id) return fail(res, 404, "None of the songs in that file are in your library");
        send(res, {{"id", id}, {"found", found}, {"missing", entries.size() - found}});
    }

    // Playlist files contain paths, which are only useful, and only shown, on this computer.
    void exportPlaylist(const httplib::Request& req, httplib::Response& res) {
        const auto id = number(req.matches[1]);
        const auto text = catalog.read([&](const Library& l) {
            if (!l.playlist(id)) return std::string();
            std::vector<TrackSummary> tracks;
            for (auto& item : l.playlistItems(id)) tracks.push_back(std::move(item.track));
            return writeM3u(tracks);
        });
        if (text.empty()) return fail(res, 404, "That playlist no longer exists");
        res.set_content(text, "audio/x-mpegurl; charset=utf-8");
    }

    void libraryRoutes(httplib::Server& http) {
        http.Get("/api/albums", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) { return toJson(l.albums()); }));
        });
        http.Get(R"(/api/albums/(\d+))", [this](const auto& req, auto& res) {
            const auto id = number(req.matches[1]);
            const auto body = catalog.read([&](const Library& l) {
                const auto album = l.album(id);
                return album ? json{{"album", toJson(*album)}, {"tracks", toJson(l.albumTracks(id))}} : json();
            });
            body.is_null() ? fail(res, 404, "That album is no longer in the library") : send(res, body);
        });
        http.Get("/api/artists", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) { return toJson(l.artists()); }));
        });
        http.Get(R"(/api/artists/(\d+))", [this](const auto& req, auto& res) {
            const auto id = number(req.matches[1]);
            send(res, catalog.read([&](const Library& l) {
                return json{{"albums", toJson(l.artistAlbums(id))}, {"tracks", toJson(l.artistTracks(id))}};
            }));
        });
        http.Get("/api/genres", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) { return toJson(l.genres()); }));
        });
        http.Get(R"(/api/genres/(\d+))", [this](const auto& req, auto& res) {
            const auto id = number(req.matches[1]);
            send(res, catalog.read([&](const Library& l) { return toJson(l.genreAlbums(id)); }));
        });
        http.Get("/api/folders", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) { return toJson(l.musicFolders()); }));
        });
        http.Get(R"(/api/folders/(\d+))", [this](const auto& req, auto& res) {
            const auto path = req.get_param_value("path");
            const bool inside = req.has_param("inside");
            send(res, catalog.read([&](const Library& l) {
                const auto f = l.folder(number(req.matches[1]), path, inside);
                return json{{"folders", toJson(f.folders)}, {"tracks", toJson(f.tracks)}};
            }));
        });
        http.Get("/api/tracks", [this](const auto& req, auto& res) {
            const auto offset = std::clamp<std::int64_t>(number(req.get_param_value("offset")), 0, 100000000);
            const auto limit = std::clamp<std::int64_t>(number(req.get_param_value("limit"), 200), 1, 500);
            send(res, catalog.read([&](const Library& l) {
                return json{{"total", l.counts().tracks},
                            {"tracks", toJson(l.tracks(static_cast<int>(offset), static_cast<int>(limit)))}};
            }));
        });
        http.Get("/api/search", [this](const auto& req, auto& res) {
            const auto text = req.get_param_value("q").substr(0, 200);
            send(res, catalog.read([&](const Library& l) { return toJson(l.search(text, 100)); }));
        });
        http.Get(R"(/api/artwork/(\d+-\d+))", [this](const auto& req, auto& res) {
            const std::string name = req.matches[1];
            const auto jpeg = catalog.read([&](const Library& l) { return l.artwork(name); });
            if (jpeg.empty()) return fail(res, 404, "No cover");
            res.set_header("Cache-Control", "private, max-age=604800");
            res.set_content(jpeg, "image/jpeg");
        });
        // httplib answers Range requests itself, which is what makes seeking work.
        http.Get(R"(/api/tracks/(-?\d+)/stream)", [this](const auto& req, auto& res) {
            sendTrack(req, res);
        });
    }

    // --- File health: the only requests that change music files ---

    static std::optional<FilePlan> makePlan(const Library& l, const std::string& tool, const std::string& option,
                                            bool rename, const Cancel& cancel) {
        static const std::map<std::string, Layout> layouts = {
            {"artist-album", Layout::ArtistAlbum}, {"album", Layout::Album}, {"genre", Layout::Genre},
            {"artist", Layout::Artist}, {"songs", Layout::Songs}};
        if (tool == "duplicates") return planDuplicates(l, cancel);
        if (tool == "rename") return planLayout(l, Layout::Keep, true, cancel);
        if (tool == "names") return planNames(l, cancel);
        if (tool == "tags") return planMissingTags(l, cancel);
        if (tool == "covers") return planCovers(l, false, cancel);
        if (tool == "embed") return planCovers(l, true, cancel);
        if (tool == "forget") return planForget(l);
        if (const auto it = layouts.find(option); tool == "organise" && it != layouts.end())
            return planLayout(l, it->second, rename, cancel);
        return std::nullopt;
    }

    void sendHealth(httplib::Response& res) const {
        const auto body = catalog.read([](const Library& l) {
            const auto last = l.lastBatch();
            const auto removed = l.removedFiles();
            std::uintmax_t bytes = 0;
            for (const auto& file : removed) {
                std::error_code error;
                const auto size = std::filesystem::file_size(fromUtf8(file.target), error);
                if (!error) bytes += size;
            }
            json out{{"undo", nullptr}, {"removed", {{"files", removed.size()}, {"bytes", bytes}, {"folder", kRemovedFolder}}}};
            if (!last.empty()) out["undo"] = {{"tool", last[0].tool}, {"time", last[0].time}, {"changes", last.size()}};
            return out;
        });
        json out = body;
        std::scoped_lock lock(healthMutex);
        out["result"] = nullptr;
        if (lastWork) {
            json failed = json::array();
            for (const auto& f : lastWork->failed) failed.push_back({{"path", f.path}, {"reason", f.reason}});
            out["result"] = {{"tool", lastWork->tool}, {"undone", lastWork->undone}, {"done", lastWork->done},
                             {"stopped", lastWork->stopped}, {"failed", failed}};
        }
        send(res, out);
    }

    void sendPlan(const httplib::Request& req, httplib::Response& res) {
        const auto body = json::parse(req.body, nullptr, false);
        if (catalog.status().running) return fail(res, 409, "Lazy Player is still going through your files. Try again in a moment.");
        auto made = catalog.aside([&](const Library& l) {
            return makePlan(l, field<std::string>(body, "tool").value_or(""), field<std::string>(body, "option").value_or(""),
                            field<bool>(body, "rename").value_or(false), planCancelled);
        });
        if (!made || planCancelled) return fail(res, 400, "This cannot be changed here");
        json items = json::array();
        for (const auto& item : made->items) {
            items.push_back({{"from", item.from}, {"to", item.to}, {"sure", item.sure}, {"files", item.files}});
            if (made->tool != "names") continue;
            // A song can need both another artist and another album name, and is still one file.
            std::set<std::int64_t> tracks;
            for (const auto& step : item.steps) tracks.insert(step.track);
            items.back()["tracks"] = tracks;
        }
        std::scoped_lock lock(healthMutex);
        plan = std::move(made);
        planId = randomId();
        send(res, {{"id", planId}, {"items", std::move(items)}, {"leftOut", plan->leftOut}});
    }

    bool startWork(std::function<WorkResult(Library&, const Library::Progress&, const Relocated&)> work) {
        return catalog.startWork([this, work = std::move(work)](Library& l, const Library::Progress& progress) {
            {
                std::scoped_lock lock(healthMutex);
                lastWork.reset();
            }
            WorkResult result;
            result.stopped = true;  // in case the library fails halfway
            player.releaseFiles(true);
            try {
                result = work(l, progress, [this](std::int64_t track, std::int64_t now, const std::string& path) {
                    player.relocate(track, now, fromUtf8(path));
                });
            } catch (const std::exception&) {
            }
            player.releaseFiles(false);
            std::scoped_lock lock(healthMutex);
            lastWork = std::move(result);
        });
    }

    // Does the part of the last plan that a person has agreed to, and nothing else.
    void applyItems(const httplib::Request& req, httplib::Response& res) {
        const auto body = json::parse(req.body, nullptr, false);
        FilePlan chosen;
        {
            std::scoped_lock lock(healthMutex);
            if (!plan || field<std::string>(body, "id") != planId)
                return fail(res, 409, "This list is out of date. Look again.");
            chosen.tool = plan->tool;
            std::set<std::int64_t> wanted;
            for (const auto i : idList(body, "items")) wanted.insert(i);
            for (const auto i : wanted)
                if (i >= 0 && static_cast<std::size_t>(i) < plan->items.size())
                    chosen.items.push_back(plan->items[static_cast<std::size_t>(i)]);
        }
        if (chosen.items.empty()) return fail(res, 400, "Nothing was chosen");
        const bool started = startWork([chosen = std::move(chosen)](Library& l, const auto& progress, const auto& relocated) {
            return applyPlan(l, chosen, progress, relocated);
        });
        if (!started) return fail(res, 409, "Lazy Player is still going through your files. Try again in a moment.");
        {
            std::scoped_lock lock(healthMutex);
            plan.reset();
        }
        sendState(true, res);
    }

    void healthRoutes(httplib::Server& http) {
        http.Get("/api/health", [this](const auto&, auto& res) { sendHealth(res); });
        http.Post("/api/health/plan", [this](const auto& req, auto& res) { sendPlan(req, res); });
        http.Post("/api/health/apply", [this](const auto& req, auto& res) { applyItems(req, res); });
        http.Post("/api/health/(undo|delete)", [this](const auto& req, auto& res) {
            const bool undo = req.matches[1] == "undo";
            const bool started = startWork([undo](Library& l, const auto& progress, const auto& relocated) {
                return undo ? undoLast(l, progress, relocated) : deleteRemoved(l, progress);
            });
            if (!started) return fail(res, 409, "Lazy Player is still going through your files. Try again in a moment.");
            sendState(true, res);
        });
        http.Post("/api/health/stop", [this](const auto&, auto& res) {
            catalog.stopWork();
            sendState(true, res);
        });
    }

    // Music folders and sharing are the host's business alone, so these exist only on
    // the port that other devices cannot reach.
    void hostRoutes(httplib::Server& http) {
        http.Get("/api/library", [this](const auto&, auto& res) { sendFolders(res); });
        http.Post("/api/library/(add|remove|scan)",
                  [this](const auto& req, auto& res) { changeFolders(req, res); });
        healthRoutes(http);
        http.Get("/api/startup", [this](const auto&, auto& res) { sendStartup(res); });
        http.Post("/api/startup", [this](const auto& req, auto& res) {
            const auto on = field<bool>(json::parse(req.body, nullptr, false), "on");
            if (!on || !options.setStartWithSystem) return fail(res, 400, "This cannot be changed here");
            if (!options.setStartWithSystem(*on)) return fail(res, 500, "Windows did not allow the change");
            sendStartup(res);
        });
        // The window tells the tray menu its words, so that all translations are in one place.
        http.Post("/api/words", [this](const auto& req, auto& res) {
            const auto words = json::parse(req.body, nullptr, false);
            const auto isText = [](const json& word) { return word.is_string(); };
            if (!words.is_object() || req.body.size() > 20000 || !std::ranges::all_of(words, isText))
                return fail(res, 400, "This cannot be changed here");
            catalog.change([&](Library& l) { l.saveSetting(kWords, words.dump()); });
            send(res, json::object());
        });
        http.Get("/api/covers", [this](const auto&, auto& res) {
            send(res, catalog.read([](const Library& l) {
                return json{{"missing", toJson(l.albumsWithoutCover())}, {"found", toJson(l.albumsWithFoundCover())}};
            }));
        });
        http.Post(R"(/api/covers/(\d+))", [this](const auto& req, auto& res) {
            const auto id = number(req.matches[1]);
            if (!catalog.changeAlbums([&](Library& l) { return l.setFoundCover(id, req.body); }))
                return fail(res, 400, "That picture could not be used. JPEG, PNG, GIF and BMP files work.");
            send(res, json::object());
        });
        http.Post(R"(/api/covers/(\d+)/remove)", [this](const auto& req, auto& res) {
            const auto id = number(req.matches[1]);
            catalog.changeAlbums([&](Library& l) { return l.removeFoundCover(id); });
            send(res, json::object());
        });
        http.Post("/api/playlist-file", [this](const auto& req, auto& res) { importPlaylist(req, res); });
        http.Get(R"(/api/playlist-file/(\d+))", [this](const auto& req, auto& res) { exportPlaylist(req, res); });
        http.Post("/api/sharing/(on|off)", [this](const auto& req, auto& res) {
            setSharing(req.matches[1] == "on");
            sendState(true, res);
        });
        http.Post("/api/sharing/remove", [this](const auto& req, auto& res) {
            access.remove(field<std::string>(json::parse(req.body, nullptr, false), "id").value_or(""));
            sendState(true, res);
        });
        http.Get("/api/sharing/qr", [this](const auto&, auto& res) {
            const auto link = pairingLink();
            if (link.empty()) return fail(res, 404, "Sharing is off");
            res.set_header("Cache-Control", "no-store");
            res.set_content(qrPicture(link), "image/svg+xml");
        });
        http.Get("/api/hosts", [this](const auto&, auto& res) {
            json list = json::array();
            for (const auto& h : findHosts(std::chrono::milliseconds(1500)))
                if (h.id != instanceId) list.push_back({{"name", h.name}, {"url", h.url}});
            send(res, list);
        });
    }

    void routes(Listener& listener) {
        auto& http = listener.http;
        const bool isHost = !listener.shared;
        http.set_payload_max_length((isHost ? 30 : 2) * 1024 * 1024);  // the host can send pictures
        http.set_default_headers({
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "no-referrer"},
            // The host's page may ask these sites for missing covers, when a person says so.
            {"Content-Security-Policy",
             std::string("default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'") +
                 (isHost ? "; connect-src 'self' https://musicbrainz.org https://coverartarchive.org"
                           " https://archive.org https://*.archive.org"
                         : "")},
        });

        http.set_exception_handler([](const auto&, auto& res, std::exception_ptr) {
            fail(res, 500, "The library could not be read");
        });
        http.set_pre_routing_handler([this, isHost](const auto& req, auto& res) {
            using Result = httplib::Server::HandlerResponse;
            const auto host = req.get_header_value("Host");
            if (!isAllowedHost(host, !isHost) ||
                !isSameOrigin(req.get_header_value("Origin"), host)) {
                fail(res, 403, "Request refused");
                return Result::Handled;
            }
            if (req.path.starts_with("/api/") && req.path != "/api/pair" && !isHost &&
                !access.isPaired(tokenOf(req))) {
                fail(res, 401, "This device is not paired");
                return Result::Handled;
            }
            return Result::Unhandled;
        });

        if (!isHost)
            http.Post("/api/pair", [this](const auto& req, auto& res) {
                const auto code = field<std::string>(json::parse(req.body, nullptr, false), "code");
                if (!code) return fail(res, 400, "A code is required");
                const auto token = access.pair(*code, deviceName(req.get_header_value("User-Agent")));
                if (!token) return fail(res, 403, "Wrong code. After five tries, wait one minute.");
                setToken(res, *token);
                res.status = 204;
            });
        http.Get("/api/state", [this, isHost](const auto& req, auto& res) {
            if (!isHost) setToken(res, tokenOf(req));
            sendState(isHost, res);
        });
        http.Get("/api/events", [this, isHost](const auto& req, auto& res) { sendEvents(req, res, isHost); });
        http.Post("/api/player/(play|pause|next|previous|seek|volume|shuffle|repeat)",
                  [this, isHost](const auto& req, auto& res) { control(req, res, isHost); });
        http.Get("/api/queue", [this](const auto&, auto& res) { sendQueue(res); });
        http.Post("/api/queue/(play|add|remove|move|jump|clear)",
                  [this, isHost](const auto& req, auto& res) { changeQueue(req, res, isHost); });
        libraryRoutes(http);
        listRoutes(http);
        listeningRoutes(http, isHost);
        if (isHost) hostRoutes(http);

        for (const auto& asset : webAssets()) {
            const std::string path = asset.path;
            const auto sendAsset = [&asset, path](const auto&, auto& res) {
                res.set_header("Cache-Control", "no-cache");
                res.set_content(reinterpret_cast<const char*>(asset.data), asset.size,
                                mimeType(path));
            };
            http.Get(path == "/index.html" ? "/" : path, sendAsset);
        }
    }
};

Server::Server(Player& player, Catalog& catalog, ServerOptions options)
    : impl_(new Impl(player, catalog, std::move(options))) {}

Server::~Server() { stop(); }

bool Server::start() {
    if (!impl_->listen(impl_->local, "127.0.0.1", impl_->options.port)) return false;
    // If this fails, the interface shows why. The player itself still works.
    if (impl_->options.share || impl_->remembered) impl_->startSharing();
    return true;
}

void Server::stop() {
    {
        std::scoped_lock lock(impl_->eventMutex);
        impl_->stopping = true;
    }
    impl_->eventWake.notify_all();
    impl_->converted.stop();
    impl_->planCancelled = true;
    // First the host's own port, so nothing can turn sharing on again.
    impl_->local.http.stop();
    if (impl_->local.thread.joinable()) impl_->local.thread.join();
    impl_->stopSharing();
    impl_->catalog.finishWork();  // it uses the player and this server
}

int Server::port() const { return impl_->local.port; }
std::string Server::word(const std::string& english) const {
    const auto saved = impl_->catalog.read([](const Library& l) { return l.setting(kWords); });
    const auto words = json::parse(saved, nullptr, false);
    return words.is_object() ? words.value(english, english) : english;
}

bool Server::streaming() const {
    return std::chrono::steady_clock::now().time_since_epoch().count() < impl_->streamingUntil.load();
}
int Server::sharePort() const { return impl_->sharePort(); }
std::string Server::pairingCode() const { return impl_->access.code(); }
std::string Server::shareUrl() const {
    const auto urls = impl_->shareUrls();
    return urls.empty() ? "" : urls[0];
}

}  // namespace lazy
