#include "server/http.h"  // first: it must come before windows.h

#include "server/server.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <utility>

#include "audio/media.h"
#include "audio/player.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"
#include "server/converted.h"
#include "server/health_api.h"
#include "server/levelling.h"
#include "server/library_api.h"
#include "server/list_api.h"
#include "server/listener.h"
#include "server/player_api.h"
#include "server/sharing.h"
#include "server/web_assets.h"

namespace lazy {
namespace {

constexpr const char* kWords = "words";  // the setting that keeps the tray menu's language

}  // namespace

// Puts the parts together: who may ask what on which port, the state that pages follow, and
// the music itself. The other requests are in the files that end in "_api".
struct Server::Impl {
    Player& player;
    Catalog& catalog;
    const ServerOptions options;
    const SendState answerState = [this](bool isHost, httplib::Response& res) { sendState(isHost, res); };
    Listener local{false};
    Sharing sharing;
    HealthApi health;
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

    std::mutex eventMutex;
    std::condition_variable eventWake;
    bool stopping = false;

    Impl(Player& p, Catalog& c, ServerOptions o)
        : player(p), catalog(c), options(std::move(o)), sharing(options, [this](Listener& l) { routes(l); }),
          health(player, catalog, answerState), converted(options.convertedFolder), levelling(catalog, player) {
        routes(local);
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
            body["sharing"] = sharing.state();  // has the pairing code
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
            [this, isHost, token = Sharing::tokenOf(req), sent = std::make_shared<Sent>()](std::size_t, httplib::DataSink& sink) {
                {
                    std::unique_lock lock(eventMutex);
                    if (sent->at != Clock::time_point{})
                        eventWake.wait_for(lock, std::chrono::milliseconds(200), [this] { return stopping; });
                    if (stopping) return false;
                }
                // Ending the stream makes a removed device ask again, and be refused.
                if (!isHost && !sharing.isPaired(token)) return false;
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

    void sendStartup(httplib::Response& res) const {
        send(res, {{"possible", static_cast<bool>(options.startsWithSystem)},
                   {"on", options.startsWithSystem && options.startsWithSystem()}});
    }

    // Music folders and sharing are the host's business alone, so these exist only on
    // the port that other devices cannot reach.
    void hostRoutes(httplib::Server& http) {
        libraryHostRoutes(http, catalog);
        listHostRoutes(http, catalog);
        health.routes(http);
        sharing.hostRoutes(http, answerState);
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
                !sharing.isPaired(Sharing::tokenOf(req))) {
                fail(res, 401, "This device is not paired");
                return Result::Handled;
            }
            return Result::Unhandled;
        });

        if (!isHost) sharing.deviceRoutes(http);
        http.Get("/api/state", [this, isHost](const auto& req, auto& res) {
            if (!isHost) Sharing::setToken(res, Sharing::tokenOf(req));
            sendState(isHost, res);
        });
        http.Get("/api/events", [this, isHost](const auto& req, auto& res) { sendEvents(req, res, isHost); });
        playerRoutes(http, player, catalog, levelling, answerState, isHost);
        libraryRoutes(http, catalog);
        // httplib answers Range requests itself, which is what makes seeking work.
        http.Get(R"(/api/tracks/(-?\d+)/stream)", [this](const auto& req, auto& res) { sendTrack(req, res); });
        listRoutes(http, catalog);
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
    if (!impl_->local.listen("127.0.0.1", impl_->options.port)) return false;
    // If this fails, the interface shows why. The player itself still works.
    if (impl_->options.share || impl_->sharing.remembered()) impl_->sharing.start();
    return true;
}

void Server::stop() {
    {
        std::scoped_lock lock(impl_->eventMutex);
        impl_->stopping = true;
    }
    impl_->eventWake.notify_all();
    impl_->converted.stop();
    impl_->health.cancelPlans();
    // First the host's own port, so nothing can turn sharing on again.
    impl_->local.http.stop();
    if (impl_->local.thread.joinable()) impl_->local.thread.join();
    impl_->sharing.stop();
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
int Server::sharePort() const { return impl_->sharing.port(); }
std::string Server::pairingCode() const { return impl_->sharing.code(); }
std::string Server::shareUrl() const {
    const auto urls = impl_->sharing.urls();
    return urls.empty() ? "" : urls[0];
}

}  // namespace lazy
