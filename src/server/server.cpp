#include <httplib.h>  // first: it must come before windows.h

#include "server/server.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <optional>
#include <thread>

#include "audio/player.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"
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

bool isLoopback(const std::string& address) {
    return address.starts_with("127.") || address == "::1";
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

}  // namespace

struct Server::Impl {
    Player& player;
    Catalog& catalog;
    ServerOptions options;
    Access access;
    httplib::Server http;
    std::thread thread;
    int port = 0;

    bool isHost(const httplib::Request& req) const {
        return options.trustThisComputer && isLoopback(req.remote_addr);
    }
    bool isAllowed(const httplib::Request& req) const {
        return isHost(req) ||
               access.isPaired(cookieValue(req.get_header_value("Cookie"), kCookie));
    }

    std::string shareUrl() const {
        if (!options.share) return {};
        const auto address = localAddress();
        return address.empty() ? "" : "http://" + address + ":" + std::to_string(port);
    }

    void sendState(const httplib::Request& req, httplib::Response& res) const {
        const auto s = player.state();
        const auto scan = catalog.status();
        const auto current = s.key ? catalog.track(s.track) : std::nullopt;
        const auto failed = s.failures ? catalog.track(s.failedTrack) : std::nullopt;
        json body{
            {"isHost", isHost(req)},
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
        if (isHost(req)) {
            body["library"]["problem"] = scan.problem;  // may name folders, so only for the host
            // Only the host sees the code; a paired device has no need for it.
            if (options.share) body["sharing"] = {{"url", shareUrl()}, {"code", access.code()}};
        }
        send(res, body);
    }

    void control(const httplib::Request& req, httplib::Response& res) {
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
        sendState(req, res);
    }

    void changeQueue(const httplib::Request& req, httplib::Response& res) {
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
        sendState(req, res);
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

    // Which folders are searched for music is the host's business alone.
    void changeFolders(const httplib::Request& req, httplib::Response& res) {
        if (!isHost(req)) return fail(res, 403, "Only the host computer can change music folders");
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

    void libraryRoutes() {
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
        http.Get("/api/library", [this](const auto& req, auto& res) {
            if (!isHost(req)) return fail(res, 403, "Only the host computer can manage the library");
            sendFolders(res);
        });
        http.Post("/api/library/(add|remove|scan)",
                  [this](const auto& req, auto& res) { changeFolders(req, res); });
    }

    void routes() {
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
        http.set_pre_routing_handler([this](const auto& req, auto& res) {
            using Result = httplib::Server::HandlerResponse;
            const auto host = req.get_header_value("Host");
            if (!isAllowedHost(host, options.share) ||
                !isSameOrigin(req.get_header_value("Origin"), host)) {
                fail(res, 403, "Request refused");
                return Result::Handled;
            }
            if (req.path.starts_with("/api/") && req.path != "/api/pair" && !isAllowed(req)) {
                fail(res, 401, "This device is not paired");
                return Result::Handled;
            }
            return Result::Unhandled;
        });

        http.Post("/api/pair", [this](const auto& req, auto& res) {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_object() || !body.contains("code") || !body["code"].is_string())
                return fail(res, 400, "A code is required");
            const auto token = access.pair(body["code"].template get<std::string>());
            if (!token)
                return fail(res, 403, "Wrong code. After five tries, wait one minute.");
            res.set_header("Set-Cookie", std::string(kCookie) + "=" + *token +
                                             "; Path=/; HttpOnly; SameSite=Strict");
            res.status = 204;
        });
        http.Get("/api/state",
                 [this](const auto& req, auto& res) { sendState(req, res); });
        http.Post("/api/player/(play|pause|next|previous|seek|volume|shuffle|repeat)",
                  [this](const auto& req, auto& res) { control(req, res); });
        http.Get("/api/queue", [this](const auto&, auto& res) { sendQueue(res); });
        http.Post("/api/queue/(play|add|remove|move|jump|clear)",
                  [this](const auto& req, auto& res) { changeQueue(req, res); });
        libraryRoutes();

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
    : impl_(new Impl{player, catalog, options, {}, {}, {}, 0}) {
    impl_->routes();
}

Server::~Server() { stop(); }

bool Server::start() {
    const char* address = impl_->options.share ? "0.0.0.0" : "127.0.0.1";
    if (impl_->options.port == 0) {
        impl_->port = impl_->http.bind_to_any_port(address);
        if (impl_->port <= 0) return false;
    } else {
        if (!impl_->http.bind_to_port(address, impl_->options.port)) return false;
        impl_->port = impl_->options.port;
    }
    impl_->thread = std::thread([this] { impl_->http.listen_after_bind(); });
    impl_->http.wait_until_ready();
    return true;
}

void Server::stop() {
    impl_->http.stop();
    if (impl_->thread.joinable()) impl_->thread.join();
}

int Server::port() const { return impl_->port; }
const std::string& Server::pairingCode() const { return impl_->access.code(); }
std::string Server::shareUrl() const { return impl_->shareUrl(); }

}  // namespace lazy
