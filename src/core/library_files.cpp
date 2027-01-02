#include "core/library_impl.h"

#include <utility>

#include "core/guess.h"
#include "core/text.h"

// For core/health.h: what is known about each file, keeping up when files change, and the
// record of changes that can be undone.
namespace lazy {
namespace {

std::vector<FileChange> readChanges(SQLite::Statement& rows) {
    std::vector<FileChange> out;
    while (rows.executeStep())
        out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getInt64(), rows.getColumn(2).getInt64(),
                       rows.getColumn(3).getString(), rows.getColumn(4).getString(), rows.getColumn(5).getString(),
                       rows.getColumn(6).getString(), rows.getColumn(7).getString()});
    rows.reset();
    return out;
}

}  // namespace

std::vector<FileFacts> Library::files() const {
    std::vector<FileFacts> out;
    auto& rows = impl_->query(
        "SELECT t.id, f.path, t.path, t.size, t.duration_ms, t.available, t.status = 'ok', t.guessed, t.garbled,"
        " t.compilation, t.title, t.artist, t.main_artist, t.album, t.album_artist, t.year, t.disc, t.track,"
        " ifnull(a.id, 0), ifnull(a.title, ''), ifnull(r.name, ''), " ARTWORK_NAME ","
        " ifnull((SELECT g.name FROM track_genres x JOIN genres g ON g.id = x.genre_id WHERE x.track_id = t.id"
        "  ORDER BY g.id LIMIT 1), '')"
        " FROM tracks t JOIN folders f ON f.id = t.folder_id LEFT JOIN albums a ON a.id = t.album_id"
        " LEFT JOIN artists r ON r.id = a.artist_id ORDER BY t.path");
    while (rows.executeStep()) {
        int i = 0;
        const auto number = [&] { return rows.getColumn(i++).getInt64(); };
        const auto text = [&] { return rows.getColumn(i++).getString(); };
        FileFacts f;
        f.id = number();
        f.root = text();
        f.path = text();
        f.size = number();
        f.durationMs = number();
        f.available = number() != 0;
        f.readable = number() != 0;
        f.guessed = number() != 0;
        f.garbled = number() != 0;
        f.compilation = number() != 0;
        f.title = text();
        f.artist = text();
        f.mainArtist = text();
        f.album = text();
        f.albumArtist = text();
        f.year = static_cast<int>(number());
        f.disc = static_cast<int>(number());
        f.track = static_cast<int>(number());
        f.albumId = number();
        f.albumTitle = text();
        f.albumBy = text();
        f.artwork = text();
        f.genre = text();
        out.push_back(std::move(f));
    }
    rows.reset();
    return out;
}

void Library::fileMoved(const std::string& from, const std::string& to) {
    Change change(impl_->db);
    // The key of some compilations contains their folder. A cover that was found for one
    // has to follow it.
    auto& rows = impl_->query("SELECT a.key FROM albums a JOIN tracks t ON t.album_id = a.id WHERE t.path = ?", from);
    const std::string key = rows.executeStep() ? rows.getColumn(0).getString() : "";
    rows.reset();
    const auto ending = "\n" + toUtf8(albumFolder(fromUtf8(from)));
    if (key.ends_with(ending))
        impl_->run("INSERT OR IGNORE INTO found_covers(key, jpeg) SELECT ?, jpeg FROM found_covers WHERE key = ?",
                   key.substr(0, key.size() - ending.size()) + "\n" + toUtf8(albumFolder(fromUtf8(to))), key);
    // What the library knew at the new place is about a file that is gone.
    impl_->run("DELETE FROM tracks WHERE path = ?1 AND EXISTS (SELECT 1 FROM tracks WHERE path = ?2)", to, from);
    impl_->run("UPDATE tracks SET path = ? WHERE path = ?", to, from);
    impl_->run("UPDATE OR REPLACE loudness SET path = ? WHERE path = ?", to, from);
    impl_->run("UPDATE OR REPLACE favourites SET path = ? WHERE path = ?", to, from);
    impl_->run("UPDATE playlist_items SET path = ? WHERE path = ?", to, from);
    impl_->run("UPDATE plays SET path = ? WHERE path = ?", to, from);
    change.commit();
}

void Library::fileReplaced(const std::string& path, const std::string& instead) {
    Change change(impl_->db);
    impl_->run("UPDATE OR IGNORE favourites SET path = ? WHERE path = ?", instead, path);
    impl_->run("DELETE FROM favourites WHERE path = ?", path);
    impl_->run("UPDATE playlist_items SET path = ? WHERE path = ?", instead, path);
    impl_->run("UPDATE plays SET path = ? WHERE path = ?", instead, path);
    impl_->run("DELETE FROM loudness WHERE path = ?", path);
    impl_->run("DELETE FROM tracks WHERE path = ?", path);
    change.commit();
}

void Library::fileRewritten(const std::string& path, std::int64_t size, std::int64_t modified) {
    impl_->run("UPDATE loudness SET size = ?, modified = ? WHERE path = ?", size, modified, path);
}

void Library::forgetTrack(std::int64_t track) { impl_->run("DELETE FROM tracks WHERE id = ?", track); }

std::int64_t Library::addChange(const FileChange& c) {
    impl_->run("INSERT INTO file_changes(batch, time, tool, kind, source, target, data) VALUES(?,?,?,?,?,?,?)", c.batch,
               c.time, c.tool, c.kind, c.source, c.target, c.data);
    return impl_->db.getLastInsertRowid();
}

void Library::dropChange(std::int64_t id) { impl_->run("DELETE FROM file_changes WHERE id = ?", id); }

std::int64_t Library::nextBatch() const { return impl_->number("SELECT ifnull(max(batch), 0) + 1 FROM file_changes"); }

std::vector<FileChange> Library::lastBatch() const {
    return readChanges(impl_->query(
        "SELECT id, batch, time, tool, kind, source, target, data FROM file_changes"
        " WHERE batch = (SELECT max(batch) FROM file_changes) ORDER BY id DESC"));
}

std::vector<FileChange> Library::removedFiles() const {
    return readChanges(impl_->query("SELECT id, batch, time, tool, kind, source, target, data FROM file_changes"
                                    " WHERE kind = 'remove' ORDER BY id"));
}

}  // namespace lazy
