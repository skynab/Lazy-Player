#include "server/player_api.h"

#include <algorithm>
#include <utility>

#include "audio/player.h"
#include "core/text.h"
#include "server/catalog.h"
#include "server/levelling.h"

namespace lazy {
namespace {

void control(Player& player, const SendState& sendState, const httplib::Request& req, httplib::Response& res, bool isHost) {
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

void changeQueue(Player& player, const Catalog& catalog, const SendState& sendState, const httplib::Request& req, httplib::Response& res, bool isHost) {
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

void sendQueue(const Player& player, const Catalog& catalog, httplib::Response& res) {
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

}  // namespace

void playerRoutes(httplib::Server& http, Player& player, Catalog& catalog, Levelling& levelling,
                  const SendState& sendState, bool isHost) {
    http.Post("/api/player/(play|pause|next|previous|seek|volume|shuffle|repeat)",
              [&player, sendState, isHost](const auto& req, auto& res) { control(player, sendState, req, res, isHost); });
    http.Get("/api/queue", [&player, &catalog](const auto&, auto& res) { sendQueue(player, catalog, res); });
    http.Post("/api/queue/(play|add|remove|move|jump|clear)",
              [&player, &catalog, sendState, isHost](const auto& req, auto& res) { changeQueue(player, catalog, sendState, req, res, isHost); });
    http.Post("/api/levelling", [&levelling, sendState, isHost](const auto& req, auto& res) {
        const auto name = field<std::string>(json::parse(req.body, nullptr, false), "value").value_or("");
        const auto it = std::ranges::find(kLevelNames, name);
        if (it == kLevelNames.end()) return fail(res, 400, "The value must be off, songs or albums");
        levelling.setMode(static_cast<Levelling::Mode>(it - kLevelNames.begin()));
        sendState(isHost, res);
    });
    // For devices that play the music themselves.
    http.Get(R"(/api/tracks/(\d+)/level)", [&levelling](const auto& req, auto& res) {
        send(res, {{"level", levelling.level(number(req.matches[1]))}});
    });
    http.Get(R"(/api/tracks/(-?\d+)/lyrics)", [&catalog](const auto& req, auto& res) {
        const auto track = catalog.track(number(req.matches[1]));
        send(res, track ? toJson(lyricsFor(fromUtf8(track->path))) : json::array());
    });
}

}  // namespace lazy
