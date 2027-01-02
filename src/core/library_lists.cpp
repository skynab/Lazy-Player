#include "core/library_impl.h"

#include <algorithm>
#include <utility>

// Playlists, favourites and the history. They go by file path, and not by track.
namespace lazy {
namespace {

std::string playlistQuery(const std::string& where) {
    return "SELECT p.id, p.name, count(t.id), ifnull(sum(t.duration_ms), 0) FROM playlists p"
           " LEFT JOIN playlist_items i ON i.playlist_id = p.id LEFT JOIN tracks t ON t.path = i.path " +
           where + " GROUP BY p.id ORDER BY p.name COLLATE NOCASE, p.id";
}

std::vector<PlaylistSummary> readPlaylists(SQLite::Statement& rows) {
    std::vector<PlaylistSummary> out;
    while (rows.executeStep())
        out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(), rows.getColumn(2).getInt(),
                       rows.getColumn(3).getInt64()});
    rows.reset();
    return out;
}

std::string playedQuery(const char* order) {
    return std::string("SELECT t.id, p.last, p.times FROM (SELECT path, max(time) AS last, max(id) AS latest,"
                       " count(*) AS times FROM plays GROUP BY path) p JOIN tracks t ON t.path = p.path ORDER BY ") +
           order + " LIMIT ?";
}

std::vector<PlayedTrack> readPlayed(const Library& library, SQLite::Statement& rows) {
    std::vector<PlayedTrack> out;
    while (rows.executeStep()) {
        PlayedTrack item;
        item.track.id = rows.getColumn(0).getInt64();
        item.last = rows.getColumn(1).getInt64();
        item.times = rows.getColumn(2).getInt();
        out.push_back(std::move(item));
    }
    rows.reset();
    for (auto& item : out)
        for (auto& track : library.tracksById({item.track.id})) item.track = std::move(track);
    return out;
}

}  // namespace

std::vector<std::string> Library::trackPaths() const {
    std::vector<std::string> out;
    auto& rows = impl_->query("SELECT path FROM tracks ORDER BY id");
    while (rows.executeStep()) out.push_back(rows.getColumn(0).getString());
    rows.reset();
    return out;
}

std::vector<std::int64_t> Library::trackIds(const std::vector<std::string>& paths) const {
    std::vector<std::int64_t> out;
    for (const auto& path : paths)
        if (const auto id = impl_->number("SELECT id FROM tracks WHERE path = ?", path)) out.push_back(id);
    return out;
}

std::vector<PlaylistSummary> Library::playlists() const {
    return readPlaylists(impl_->query(playlistQuery("")));
}

std::optional<PlaylistSummary> Library::playlist(std::int64_t id) const {
    auto found = readPlaylists(impl_->query(playlistQuery("WHERE p.id = ?"), id));
    return found.empty() ? std::nullopt : std::optional(std::move(found.front()));
}

std::vector<PlaylistItem> Library::playlistItems(std::int64_t playlist) const {
    std::vector<PlaylistItem> out;
    auto& rows = impl_->query(
        "SELECT i.id FROM playlist_items i JOIN tracks t ON t.path = i.path WHERE i.playlist_id = ? ORDER BY i.position",
        playlist);
    while (rows.executeStep()) out.push_back({rows.getColumn(0).getInt64(), {}});
    rows.reset();
    auto tracks = Impl::readTracks(impl_->query(
        trackQuery("JOIN playlist_items i ON i.path = t.path WHERE i.playlist_id = ? ORDER BY i.position"), playlist));
    for (std::size_t i = 0; i < out.size() && i < tracks.size(); ++i) out[i].track = std::move(tracks[i]);
    return out;
}

std::int64_t Library::createPlaylist(const std::string& name) {
    impl_->run("INSERT INTO playlists(name) VALUES(?)", name);
    return impl_->db.getLastInsertRowid();
}

bool Library::renamePlaylist(std::int64_t id, const std::string& name) {
    return impl_->changes("UPDATE playlists SET name = ? WHERE id = ?", name, id);
}

bool Library::deletePlaylist(std::int64_t id) { return impl_->changes("DELETE FROM playlists WHERE id = ?", id); }

bool Library::addToPlaylist(std::int64_t id, const std::vector<std::int64_t>& tracks) {
    Change change(impl_->db);
    if (!impl_->number("SELECT id FROM playlists WHERE id = ?", id)) return false;
    auto position = impl_->number("SELECT ifnull(max(position), 0) FROM playlist_items WHERE playlist_id = ?", id);
    for (const auto track : tracks)
        impl_->run("INSERT INTO playlist_items(playlist_id, position, path) SELECT ?, ?, path FROM tracks WHERE id = ?",
                   id, ++position, track);
    change.commit();
    return true;
}

bool Library::removeFromPlaylist(std::int64_t id, std::int64_t item) {
    return impl_->changes("DELETE FROM playlist_items WHERE playlist_id = ? AND id = ?", id, item);
}

bool Library::moveInPlaylist(std::int64_t id, std::int64_t item, std::int64_t before) {
    Change change(impl_->db);
    std::vector<std::int64_t> order;
    auto& rows = impl_->query("SELECT id FROM playlist_items WHERE playlist_id = ? ORDER BY position", id);
    while (rows.executeStep()) order.push_back(rows.getColumn(0).getInt64());
    rows.reset();
    const auto from = std::ranges::find(order, item);
    if (from == order.end() || item == before) return false;
    order.erase(from);
    const auto to = before ? std::ranges::find(order, before) : order.end();
    if (before && to == order.end()) return false;
    order.insert(to, item);
    for (std::size_t i = 0; i < order.size(); ++i)
        impl_->run("UPDATE playlist_items SET position = ? WHERE id = ?", static_cast<std::int64_t>(i) + 1, order[i]);
    change.commit();
    return true;
}

std::vector<TrackSummary> Library::favourites() const {
    return Impl::readTracks(impl_->query(trackQuery("JOIN favourites f ON f.path = t.path ORDER BY f.id DESC")));
}

bool Library::setFavourite(std::int64_t track, bool on) {
    if (!impl_->number("SELECT id FROM tracks WHERE id = ?", track)) return false;
    if (on) impl_->run("INSERT INTO favourites(path) SELECT path FROM tracks WHERE id = ? ON CONFLICT DO NOTHING", track);
    else impl_->run("DELETE FROM favourites WHERE path = (SELECT path FROM tracks WHERE id = ?)", track);
    return true;
}

void Library::recordPlay(std::int64_t track, std::int64_t time) {
    impl_->run("INSERT INTO plays(path, time) SELECT path, ? FROM tracks WHERE id = ?", time, track);
}

std::vector<PlayedTrack> Library::recentlyPlayed(int limit) const {
    return readPlayed(*this, impl_->query(playedQuery("p.last DESC, p.latest DESC"), limit));
}

std::vector<PlayedTrack> Library::mostPlayed(int limit) const {
    return readPlayed(*this, impl_->query(playedQuery("p.times DESC, p.last DESC"), limit));
}

void Library::clearHistory() { impl_->run("DELETE FROM plays"); }

}  // namespace lazy
