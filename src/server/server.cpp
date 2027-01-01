#include <httplib.h>  // first: it must come before windows.h

#include "server/server.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <thread>

#include "audio/player.h"
#include "server/access.h"
#include "server/network.h"
#include "server/web_assets.h"

namespace lazy {
namespace {

using nlohmann::json;
constexpr const char* kCookie = "lazyplayer";

std::string utf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::string extension(const std::filesystem::path& path) {
    auto ext = utf8(path.extension());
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

}  // namespace

struct Server::Impl {
    Player& player;
    std::filesystem::path track;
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
        json body{
            {"isHost", isHost(req)},
            {"track", nullptr},
            {"player",
             {{"available", s.available && s.loaded},
              {"playing", s.playing},
              {"position", s.position},
              {"duration", s.duration},
              {"volume", s.volume}}},
        };
        if (!track.empty()) {
            auto format = extension(track);
            body["track"] = {{"title", utf8(track.stem())},
                             {"format", format.empty() ? "" : format.substr(1)}};
        }
        // Only the host sees the code; a paired device has no need for it.
        if (isHost(req) && options.share)
            body["sharing"] = {{"url", shareUrl()}, {"code", access.code()}};
        res.set_content(body.dump(-1, ' ', false, json::error_handler_t::replace),
                        "application/json");
    }

    void control(const httplib::Request& req, httplib::Response& res) {
        const auto& action = req.matches[1];
        if (action == "play") {
            if (!player.play()) return fail(res, 409, "Nothing can be played on the host");
        } else if (action == "pause") {
            player.pause();
        } else {
            const auto body = json::parse(req.body, nullptr, false);
            if (!body.is_object() || !body.contains("value") || !body["value"].is_number())
                return fail(res, 400, "A numeric value is required");
            const auto value = body["value"].get<double>();
            if (action == "volume")
                player.setVolume(static_cast<float>(value));
            else if (!player.seek(value))
                return fail(res, 409, "Nothing is loaded");
        }
        sendState(req, res);
    }

    void routes() {
        http.set_payload_max_length(64 * 1024);
        http.set_default_headers({
            {"X-Content-Type-Options", "nosniff"},
            {"Referrer-Policy", "no-referrer"},
            {"Content-Security-Policy",
             "default-src 'self'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'"},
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
        http.Post("/api/player/(play|pause|seek|volume)",
                  [this](const auto& req, auto& res) { control(req, res); });
        // httplib answers Range requests itself, which is what makes seeking work.
        http.Get("/api/stream", [this](const auto&, auto& res) {
            std::error_code error;
            if (track.empty() || !std::filesystem::is_regular_file(track, error))
                return fail(res, 404, "No track");
            res.set_header("Cache-Control", "no-store");
            res.set_file_content(utf8(track), mimeType(track));
        });

        for (const auto& asset : webAssets()) {
            const std::string path = asset.path;
            const auto send = [&asset, path](const auto&, auto& res) {
                res.set_header("Cache-Control", "no-cache");
                res.set_content(reinterpret_cast<const char*>(asset.data), asset.size,
                                mimeType(path));
            };
            http.Get(path == "/index.html" ? "/" : path, send);
        }
    }
};

Server::Server(Player& player, std::filesystem::path track, ServerOptions options)
    : impl_(new Impl{player, std::move(track), options, {}, {}, {}, 0}) {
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
