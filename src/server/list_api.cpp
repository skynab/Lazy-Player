#include "server/list_api.h"

#include <algorithm>
#include <utility>

#include "core/playlist_file.h"
#include "core/text.h"
#include "server/catalog.h"

namespace lazy {
namespace {

std::string playlistName(const json& body) {
    auto name = decodeUtf8(tidy(field<std::string>(body, "name").value_or("")));
    name.resize(std::min<std::size_t>(name.size(), 100));
    return encodeUtf8(name);
}

void changePlaylist(Catalog& catalog, const httplib::Request& req, httplib::Response& res) {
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

void importPlaylist(Catalog& catalog, const httplib::Request& req, httplib::Response& res) {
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
void exportPlaylist(const Catalog& catalog, const httplib::Request& req, httplib::Response& res) {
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

}  // namespace

void listRoutes(httplib::Server& http, Catalog& catalog) {
    http.Get("/api/playlists", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) { return toJson(l.playlists()); }));
    });
    http.Get(R"(/api/playlists/(\d+))", [&catalog](const auto& req, auto& res) {
        const auto id = number(req.matches[1]);
        const auto body = catalog.read([&](const Library& l) {
            const auto p = l.playlist(id);
            return p ? json{{"playlist", toJson(*p)}, {"items", toJson(l.playlistItems(id))}} : json();
        });
        body.is_null() ? fail(res, 404, "That playlist no longer exists") : send(res, body);
    });
    http.Post("/api/playlists/(create|rename|delete|add|remove|move)",
              [&catalog](const auto& req, auto& res) { changePlaylist(catalog, req, res); });
    http.Get("/api/favourites", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) { return toJson(l.favourites()); }));
    });
    http.Post("/api/favourites", [&catalog](const auto& req, auto& res) {
        const auto body = json::parse(req.body, nullptr, false);
        const auto on = field<bool>(body, "on");
        const auto track = field<std::int64_t>(body, "track").value_or(0);
        if (!on) return fail(res, 400, "The value must be true or false");
        if (!catalog.changeLists([&](Library& l) { return l.setFavourite(track, *on); }))
            return fail(res, 404, "Only music in the library can be a favourite");
        send(res, json::object());
    });
    http.Get("/api/history", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) {
            return json{{"recent", toJson(l.recentlyPlayed(100))}, {"most", toJson(l.mostPlayed(100))}};
        }));
    });
    http.Post("/api/history", [&catalog](const auto& req, auto& res) {
        const auto track = field<std::int64_t>(json::parse(req.body, nullptr, false), "track").value_or(0);
        catalog.recordPlay(track);
        send(res, json::object());
    });
}

void listHostRoutes(httplib::Server& http, Catalog& catalog) {
    http.Post("/api/playlist-file", [&catalog](const auto& req, auto& res) { importPlaylist(catalog, req, res); });
    http.Get(R"(/api/playlist-file/(\d+))", [&catalog](const auto& req, auto& res) { exportPlaylist(catalog, req, res); });
    http.Post("/api/history/clear", [&catalog](const auto&, auto& res) {
        catalog.changeLists([](Library& l) { l.clearHistory(); return 0; });
        send(res, json::object());
    });
}

}  // namespace lazy
