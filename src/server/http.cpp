#include "server/http.h"

#include <algorithm>
#include <cctype>
#include <charconv>

#include "core/text.h"
#include "server/catalog.h"

namespace lazy {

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
    if (ext == ".png") return "image/png";
    if (ext == ".webmanifest") return "application/manifest+json";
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

std::int64_t number(const std::string& text, std::int64_t fallback) {
    std::int64_t value = fallback;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return value;
}

std::vector<std::int64_t> idList(const json& body, const char* name) {
    std::vector<std::int64_t> ids;
    if (body.is_object() && body.contains(name) && body[name].is_array())
        for (const auto& id : body[name])
            if (id.is_number_integer()) ids.push_back(id.get<std::int64_t>());
    return ids;
}

}  // namespace lazy
