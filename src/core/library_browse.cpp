#include "core/library_impl.h"

#include <algorithm>
#include <filesystem>
#include <unordered_map>
#include <utility>

#include "core/artwork.h"
#include "core/text.h"

// What the pages show: albums, artists, songs, folders and covers.
namespace lazy {

namespace fs = std::filesystem;

std::string trackQuery(const std::string& rest) {
    return "SELECT t.id, t.title, t.artist, t.album, t.path, t.disc, t.track, t.duration_ms,"
           " ifnull(t.album_id, 0), " ARTWORK_NAME ", t.available AND t.status = 'ok'"
           " FROM tracks t LEFT JOIN albums a ON a.id = t.album_id " + rest;
}

std::string albumQuery(const std::string& where) {
    return "SELECT a.id, a.title, r.name, a.year, count(*), max(1, count(DISTINCT max(t.disc, 1))),"
           " sum(t.duration_ms), " ARTWORK_NAME
           " FROM albums a JOIN artists r ON r.id = a.artist_id JOIN tracks t ON t.album_id = a.id " +
           where + " GROUP BY a.id ORDER BY r.sort, a.year, a.sort";
}

std::vector<TrackSummary> Library::Impl::readTracks(SQLite::Statement& rows) {
    std::vector<TrackSummary> out;
    while (rows.executeStep())
        out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(),
                       rows.getColumn(2).getString(), rows.getColumn(3).getString(),
                       rows.getColumn(4).getString(), rows.getColumn(5).getInt(),
                       rows.getColumn(6).getInt(), rows.getColumn(7).getInt64(),
                       rows.getColumn(8).getInt64(), rows.getColumn(9).getString(),
                       rows.getColumn(10).getInt() != 0});
    rows.reset();
    return out;
}

std::vector<AlbumSummary> Library::Impl::readAlbums(SQLite::Statement& rows) {
    std::vector<AlbumSummary> out;
    while (rows.executeStep())
        out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(),
                       rows.getColumn(2).getString(), rows.getColumn(3).getInt(), rows.getColumn(4).getInt(),
                       rows.getColumn(5).getInt(), rows.getColumn(6).getInt64(),
                       rows.getColumn(7).getString()});
    rows.reset();
    return out;
}

// Gives an album without a cover the one that was found for it, if there is one.
void Library::Impl::useFoundCover(std::int64_t album) {
    run("INSERT INTO artwork(jpeg) SELECT f.jpeg FROM found_covers f JOIN albums a ON a.key = f.key"
        " WHERE a.id = ? AND a.artwork_id IS NULL ON CONFLICT(jpeg) DO NOTHING", album);
    run("UPDATE albums SET artwork_id = (SELECT w.id FROM artwork w JOIN found_covers f ON f.jpeg = w.jpeg"
        " WHERE f.key = albums.key) WHERE id = ? AND artwork_id IS NULL", album);
}

std::vector<AlbumSummary> Library::albums() const {
    return Impl::readAlbums(impl_->query(albumQuery("")));
}

std::optional<AlbumSummary> Library::album(std::int64_t id) const {
    auto found = Impl::readAlbums(impl_->query(albumQuery("WHERE a.id = ?"), id));
    return found.empty() ? std::nullopt : std::optional(std::move(found.front()));
}

std::vector<AlbumSummary> Library::artistAlbums(std::int64_t artist) const {
    return Impl::readAlbums(impl_->query(
        albumQuery("WHERE a.artist_id = ?1 OR a.id IN (SELECT x.album_id FROM tracks x"
                   " JOIN track_artists y ON y.track_id = x.id WHERE y.artist_id = ?1)"), artist));
}

std::vector<AlbumSummary> Library::genreAlbums(std::int64_t genre) const {
    return Impl::readAlbums(impl_->query(
        albumQuery("WHERE a.id IN (SELECT x.album_id FROM tracks x"
                   " JOIN track_genres y ON y.track_id = x.id WHERE y.genre_id = ?)"), genre));
}

std::vector<ArtistSummary> Library::artists() const {
    std::vector<ArtistSummary> out;
    auto& rows = impl_->query(
        "SELECT r.id, r.name, (SELECT count(*) FROM albums a WHERE a.artist_id = r.id),"
        " (SELECT count(*) FROM track_artists x WHERE x.artist_id = r.id) FROM artists r ORDER BY r.sort");
    while (rows.executeStep())
        out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(), rows.getColumn(2).getInt(),
                       rows.getColumn(3).getInt()});
    rows.reset();
    return out;
}

std::vector<GenreSummary> Library::genres() const {
    std::vector<GenreSummary> out;
    auto& rows = impl_->query(
        "SELECT g.id, g.name, count(DISTINCT t.album_id) AS n FROM genres g JOIN track_genres x ON x.genre_id = g.id"
        " JOIN tracks t ON t.id = x.track_id GROUP BY g.id HAVING n > 0 ORDER BY g.key");
    while (rows.executeStep())
        out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(), rows.getColumn(2).getInt()});
    rows.reset();
    return out;
}

std::vector<TrackSummary> Library::albumTracks(std::int64_t album) const {
    return Impl::readTracks(impl_->query(
        trackQuery("WHERE t.album_id = ? ORDER BY max(t.disc, 1), t.track = 0, t.track, t.path"), album));
}

std::vector<TrackSummary> Library::artistTracks(std::int64_t artist) const {
    return Impl::readTracks(impl_->query(
        trackQuery("WHERE t.id IN (SELECT track_id FROM track_artists WHERE artist_id = ?)"
                   " ORDER BY a.year, a.sort, max(t.disc, 1), t.track, t.path"), artist));
}

std::vector<TrackSummary> Library::tracks(int offset, int limit) const {
    return Impl::readTracks(impl_->query(
        trackQuery("ORDER BY t.title COLLATE NOCASE, t.id LIMIT ? OFFSET ?"), limit, offset));
}

std::vector<TrackSummary> Library::tracksById(const std::vector<std::int64_t>& ids) const {
    std::vector<TrackSummary> out;
    for (const auto id : ids)
        for (auto& track : Impl::readTracks(impl_->query(trackQuery("WHERE t.id = ?"), id)))
            out.push_back(std::move(track));
    return out;
}

std::vector<TrackSummary> Library::search(const std::string& text, int limit) const {
    // Every word must match the start of a word. Quoting keeps FTS5 operators out.
    std::string match, word;
    for (const char c : tidy(text) + " ") {
        if (c != ' ') {
            word += c;
            if (c == '"') word += c;
        } else if (!word.empty()) {
            match += "\"" + word + "\"* ";
            word.clear();
        }
    }
    if (match.empty()) return {};
    return Impl::readTracks(impl_->query(
        trackQuery("JOIN track_search s ON s.rowid = t.id WHERE track_search MATCH ? ORDER BY s.rank LIMIT ?"),
        match, limit));
}

std::string Library::artwork(const std::string& name) const {
    auto& rows = impl_->query("SELECT jpeg FROM artwork WHERE id || '-' || length(jpeg) = ? AND id = CAST(? AS INTEGER)",
                              name, name);
    std::string out = rows.executeStep() ? rows.getColumn(0).getString() : std::string();
    rows.reset();
    return out;
}

std::vector<AlbumSummary> Library::albumsWithoutCover() const {
    return Impl::readAlbums(impl_->query(albumQuery("WHERE a.artwork_id IS NULL")));
}

std::vector<AlbumSummary> Library::albumsWithFoundCover() const {
    return Impl::readAlbums(impl_->query(albumQuery(
        "WHERE EXISTS (SELECT 1 FROM found_covers f JOIN artwork w ON w.jpeg = f.jpeg"
        " WHERE f.key = a.key AND w.id = a.artwork_id)")));
}

bool Library::setFoundCover(std::int64_t album, const std::string& image) {
    const auto cover = makeThumbnail(image);
    if (!cover) return false;
    Change change(impl_->db);
    if (!impl_->number("SELECT id FROM albums WHERE id = ? AND (artwork_id IS NULL OR key IN (SELECT key FROM found_covers))", album))
        return false;
    auto& insert = impl_->query("INSERT OR REPLACE INTO found_covers(key, jpeg) SELECT key, ? FROM albums WHERE id = ?");
    insert.bind(1, cover->data(), static_cast<int>(cover->size()));
    insert.bind(2, album);
    insert.executeStep();
    insert.reset();
    impl_->run("UPDATE albums SET artwork_id = NULL WHERE id = ?", album);
    impl_->useFoundCover(album);
    change.commit();
    return true;
}

bool Library::removeFoundCover(std::int64_t album) {
    Change change(impl_->db);
    impl_->run("UPDATE albums SET artwork_id = NULL WHERE id = ? AND artwork_id IN"
               " (SELECT w.id FROM artwork w JOIN found_covers f ON f.jpeg = w.jpeg WHERE f.key = albums.key)", album);
    const bool removed = impl_->changes("DELETE FROM found_covers WHERE key = (SELECT key FROM albums WHERE id = ?)", album);
    change.commit();
    return removed;
}

std::vector<FolderSummary> Library::musicFolders() const {
    std::vector<FolderSummary> out;
    auto& rows = impl_->query(
        "SELECT f.id, f.path, (SELECT count(*) FROM tracks t WHERE t.folder_id = f.id) FROM folders f ORDER BY f.path");
    while (rows.executeStep()) {
        const auto path = fromUtf8(rows.getColumn(1).getString());
        auto name = toUtf8(path.filename());
        if (name.empty()) name = toUtf8(path.root_name());  // a whole drive, such as "D:"
        out.push_back({rows.getColumn(0).getInt64(), "", name.empty() ? "Music" : name, rows.getColumn(2).getInt()});
    }
    rows.reset();
    return out;
}

FolderContents Library::folder(std::int64_t root, const std::string& path, bool inside) const {
    FolderContents out;
    auto& base = impl_->query("SELECT path FROM folders WHERE id = ?", root);
    const bool known = base.executeStep();
    auto prefix = known ? base.getColumn(0).getString() : "";
    base.reset();
    if (!known) return out;

    constexpr char separator = static_cast<char>(fs::path::preferred_separator);
    if (!prefix.ends_with(separator)) prefix += separator;
    if (!path.empty()) {
        auto local = path;
        std::ranges::replace(local, '/', separator);
        prefix += local + separator;
    }
    // "t.path > ?" lets the database start at the right place in its index.
    auto tracks = Impl::readTracks(impl_->query(
        trackQuery("WHERE t.folder_id = ?1 AND t.path > ?2 AND substr(t.path, 1, length(?2)) = ?2 ORDER BY t.path"),
        root, prefix));

    struct Child {
        std::string key;
        FolderSummary folder;
    };
    std::unordered_map<std::string, std::size_t> seen;
    std::vector<Child> children;
    std::vector<std::pair<std::string, TrackSummary>> here;
    for (auto& track : tracks) {
        const auto rest = track.path.substr(prefix.size());
        const auto end = rest.find(separator);
        if (inside || end == std::string::npos) {
            here.emplace_back(matchKey(rest), std::move(track));
            continue;
        }
        const auto name = rest.substr(0, end);
        const auto [it, added] = seen.emplace(name, children.size());
        if (added) children.push_back({matchKey(name), {root, path.empty() ? name : path + "/" + name, name, 0}});
        ++children[it->second].folder.tracks;
    }
    std::ranges::stable_sort(children, {}, &Child::key);
    // Keep the order of whole folders when listing everything; sort by name inside one.
    if (!inside) std::ranges::stable_sort(here, {}, &std::pair<std::string, TrackSummary>::first);
    for (auto& child : children) out.folders.push_back(std::move(child.folder));
    for (auto& item : here) out.tracks.push_back(std::move(item.second));
    return out;
}

std::vector<AttentionItem> Library::needsAttention() const {
    std::vector<AttentionItem> out;
    auto& rows = impl_->query(
        "SELECT CASE WHEN status <> 'ok' THEN status WHEN garbled THEN 'garbled' WHEN album = ''"
        " THEN 'no album' ELSE 'guessed' END AS reason, path FROM tracks"
        " WHERE available = 1 AND (status <> 'ok' OR garbled OR guessed OR album = '')"
        " UNION ALL "
        "SELECT 'duplicate', t.path FROM tracks t WHERE t.available = 1 AND t.status = 'ok' AND EXISTS ("
        "  SELECT 1 FROM tracks o WHERE o.album_id = t.album_id AND o.id < t.id AND o.available = 1"
        "  AND o.status = 'ok' AND max(o.disc, 1) = max(t.disc, 1) AND o.track = t.track"
        "  AND o.title = t.title COLLATE NOCASE AND abs(o.duration_ms - t.duration_ms) < 3000)"
        " ORDER BY 1, 2");
    while (rows.executeStep()) out.push_back({rows.getColumn(0).getString(), rows.getColumn(1).getString()});
    rows.reset();
    return out;
}

}  // namespace lazy
