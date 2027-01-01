#include <httplib.h>  // first: it must come before windows.h

#include "server/server.h"

#include <nlohmann/json.hpp>
#include <qrcodegen.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

#include "audio/player.h"
#include "core/files.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"
#include "server/discovery.h"
#include "server/network.h"
#include "server/web_assets.h"

namespace lazy {
namespace {

using nlohmann::json;
constexpr const char* kCookie = "lazyplayer";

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

constexpr std::array<const char*, 3> kRepeatNames = {"off", "all", "one"};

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

    // Numbers the states that are sent, so that a browser can ignore one that arrives late.
    mutable std::mutex stateMutex;
    mutable std::int64_t stateNumber =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
            .count();

    std::mutex eventMutex;
    std::condition_variable eventWake;
    bool stopping = false;

    Impl(Player& p, Catalog& c, ServerOptions o) : Impl(p, c, o, readSharing(o.sharingFile)) {}
    Impl(Player& p, Catalog& c, ServerOptions o, SavedSharing saved)
        : player(p), catalog(c), options(std::move(o)), remembered(saved.on),
          access(std::move(saved.devices), [this](const std::vector<Device>& devices) { save(devices); }) {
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
            {"library",
             {{"version", scan.version},
              {"scanning", scan.running},
              {"done", scan.done},
              {"total", scan.total}}},
        };
        if (isHost) {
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
            std::vector<std::int64_t> ids;
            if (body.is_object() && body.contains("tracks") && body["tracks"].is_array())
                for (const auto& id : body["tracks"])
                    if (id.is_number_integer()) ids.push_back(id.get<std::int64_t>());
            const auto tracks = catalog.tracks(ids);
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
            const auto track = catalog.track(number(req.matches[1]));
            std::error_code error;
            if (!track || !std::filesystem::is_regular_file(fromUtf8(track->path), error))
                return fail(res, 404, "That track is not available");
            res.set_header("Cache-Control", "no-store");
            res.set_file_content(track->path, mimeType(fromUtf8(track->path)));
        });
    }

    // Music folders and sharing are the host's business alone, so these exist only on
    // the port that other devices cannot reach.
    void hostRoutes(httplib::Server& http) {
        http.Get("/api/library", [this](const auto&, auto& res) { sendFolders(res); });
        http.Post("/api/library/(add|remove|scan)",
                  [this](const auto& req, auto& res) { changeFolders(req, res); });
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
        http.set_payload_max_length(2 * 1024 * 1024);
        http.set_default_headers({
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "no-referrer"},
            {"Content-Security-Policy",
             "default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'"},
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
    // First the host's own port, so nothing can turn sharing on again.
    impl_->local.http.stop();
    if (impl_->local.thread.joinable()) impl_->local.thread.join();
    impl_->stopSharing();
}

int Server::port() const { return impl_->local.port; }
int Server::sharePort() const { return impl_->sharePort(); }
std::string Server::pairingCode() const { return impl_->access.code(); }
std::string Server::shareUrl() const {
    const auto urls = impl_->shareUrls();
    return urls.empty() ? "" : urls[0];
}

}  // namespace lazy
