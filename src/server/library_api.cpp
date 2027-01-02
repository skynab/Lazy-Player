#include "server/library_api.h"

#include <algorithm>

#include "core/text.h"
#include "server/catalog.h"

namespace lazy {
namespace {

void sendFolders(const Catalog& catalog, httplib::Response& res) {
    send(res, catalog.read([](const Library& l) {
        json attention = json::object();
        for (const auto& item : l.needsAttention()) attention[item.reason].push_back(item.path);
        const auto c = l.counts();
        return json{{"folders", l.folders()}, {"tracks", c.tracks},           {"albums", c.albums},
                    {"artists", c.artists},   {"unavailable", c.unavailable}, {"attention", attention}};
    }));
}

void changeFolders(Catalog& catalog, const httplib::Request& req, httplib::Response& res) {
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
    sendFolders(catalog, res);
}

}  // namespace

void libraryRoutes(httplib::Server& http, Catalog& catalog) {
    http.Get("/api/albums", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) { return toJson(l.albums()); }));
    });
    http.Get(R"(/api/albums/(\d+))", [&catalog](const auto& req, auto& res) {
        const auto id = number(req.matches[1]);
        const auto body = catalog.read([&](const Library& l) {
            const auto album = l.album(id);
            return album ? json{{"album", toJson(*album)}, {"tracks", toJson(l.albumTracks(id))}} : json();
        });
        body.is_null() ? fail(res, 404, "That album is no longer in the library") : send(res, body);
    });
    http.Get("/api/artists", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) { return toJson(l.artists()); }));
    });
    http.Get(R"(/api/artists/(\d+))", [&catalog](const auto& req, auto& res) {
        const auto id = number(req.matches[1]);
        send(res, catalog.read([&](const Library& l) {
            return json{{"albums", toJson(l.artistAlbums(id))}, {"tracks", toJson(l.artistTracks(id))}};
        }));
    });
    http.Get("/api/genres", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) { return toJson(l.genres()); }));
    });
    http.Get(R"(/api/genres/(\d+))", [&catalog](const auto& req, auto& res) {
        const auto id = number(req.matches[1]);
        send(res, catalog.read([&](const Library& l) { return toJson(l.genreAlbums(id)); }));
    });
    http.Get("/api/folders", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) { return toJson(l.musicFolders()); }));
    });
    http.Get(R"(/api/folders/(\d+))", [&catalog](const auto& req, auto& res) {
        const auto path = req.get_param_value("path");
        const bool inside = req.has_param("inside");
        send(res, catalog.read([&](const Library& l) {
            const auto f = l.folder(number(req.matches[1]), path, inside);
            return json{{"folders", toJson(f.folders)}, {"tracks", toJson(f.tracks)}};
        }));
    });
    http.Get("/api/tracks", [&catalog](const auto& req, auto& res) {
        const auto offset = std::clamp<std::int64_t>(number(req.get_param_value("offset")), 0, 100000000);
        const auto limit = std::clamp<std::int64_t>(number(req.get_param_value("limit"), 200), 1, 500);
        send(res, catalog.read([&](const Library& l) {
            return json{{"total", l.counts().tracks},
                        {"tracks", toJson(l.tracks(static_cast<int>(offset), static_cast<int>(limit)))}};
        }));
    });
    http.Get("/api/search", [&catalog](const auto& req, auto& res) {
        const auto text = req.get_param_value("q").substr(0, 200);
        send(res, catalog.read([&](const Library& l) { return toJson(l.search(text, 100)); }));
    });
    http.Get(R"(/api/artwork/(\d+-\d+))", [&catalog](const auto& req, auto& res) {
        const std::string name = req.matches[1];
        const auto jpeg = catalog.read([&](const Library& l) { return l.artwork(name); });
        if (jpeg.empty()) return fail(res, 404, "No cover");
        res.set_header("Cache-Control", "private, max-age=604800");
        res.set_content(jpeg, "image/jpeg");
    });
}

void libraryHostRoutes(httplib::Server& http, Catalog& catalog) {
    http.Get("/api/library", [&catalog](const auto&, auto& res) { sendFolders(catalog, res); });
    http.Post("/api/library/(add|remove|scan)",
              [&catalog](const auto& req, auto& res) { changeFolders(catalog, req, res); });
    http.Get("/api/covers", [&catalog](const auto&, auto& res) {
        send(res, catalog.read([](const Library& l) {
            return json{{"missing", toJson(l.albumsWithoutCover())}, {"found", toJson(l.albumsWithFoundCover())}};
        }));
    });
    http.Post(R"(/api/covers/(\d+))", [&catalog](const auto& req, auto& res) {
        const auto id = number(req.matches[1]);
        if (!catalog.changeAlbums([&](Library& l) { return l.setFoundCover(id, req.body); }))
            return fail(res, 400, "That picture could not be used. JPEG, PNG, GIF and BMP files work.");
        send(res, json::object());
    });
    http.Post(R"(/api/covers/(\d+)/remove)", [&catalog](const auto& req, auto& res) {
        const auto id = number(req.matches[1]);
        catalog.changeAlbums([&](Library& l) { return l.removeFoundCover(id); });
        send(res, json::object());
    });
}

}  // namespace lazy
