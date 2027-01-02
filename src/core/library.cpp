#include "core/library_impl.h"

#include <stdexcept>

#include "core/text.h"

// Opening the library, its tables, and settings.
namespace lazy {
namespace {

constexpr int kSchemaVersion = 5;

constexpr const char* kSchema = R"(
CREATE TABLE folders (id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE);
CREATE TABLE artists (id INTEGER PRIMARY KEY, name TEXT NOT NULL, key TEXT NOT NULL UNIQUE,
  sort TEXT NOT NULL);
CREATE TABLE artwork (id INTEGER PRIMARY KEY, jpeg BLOB NOT NULL UNIQUE);
CREATE TABLE albums (
  id INTEGER PRIMARY KEY, key TEXT NOT NULL UNIQUE, title TEXT NOT NULL, sort TEXT NOT NULL,
  artist_id INTEGER NOT NULL REFERENCES artists(id), year INTEGER NOT NULL,
  compilation INTEGER NOT NULL, artwork_id INTEGER REFERENCES artwork(id),
  artwork_checked INTEGER NOT NULL DEFAULT 0);
CREATE TABLE tracks (
  id INTEGER PRIMARY KEY, folder_id INTEGER NOT NULL REFERENCES folders(id) ON DELETE CASCADE,
  path TEXT NOT NULL UNIQUE, size INTEGER NOT NULL, modified INTEGER NOT NULL,
  available INTEGER NOT NULL DEFAULT 1, status TEXT NOT NULL, title TEXT NOT NULL,
  artist TEXT NOT NULL, main_artist TEXT NOT NULL, album TEXT NOT NULL,
  album_artist TEXT NOT NULL, year INTEGER NOT NULL, disc INTEGER NOT NULL,
  track INTEGER NOT NULL, compilation INTEGER NOT NULL, duration_ms INTEGER NOT NULL,
  guessed INTEGER NOT NULL, garbled INTEGER NOT NULL,
  album_id INTEGER REFERENCES albums(id) ON DELETE SET NULL);
CREATE INDEX tracks_album ON tracks(album_id, disc, track);
CREATE INDEX tracks_folder ON tracks(folder_id);
CREATE TABLE track_artists (
  track_id INTEGER NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,
  artist_id INTEGER NOT NULL REFERENCES artists(id), position INTEGER NOT NULL,
  PRIMARY KEY (track_id, position)) WITHOUT ROWID;
CREATE INDEX track_artists_artist ON track_artists(artist_id);
CREATE TABLE genres (id INTEGER PRIMARY KEY, name TEXT NOT NULL, key TEXT NOT NULL UNIQUE);
CREATE TABLE track_genres (
  track_id INTEGER NOT NULL REFERENCES tracks(id) ON DELETE CASCADE,
  genre_id INTEGER NOT NULL REFERENCES genres(id),
  PRIMARY KEY (track_id, genre_id)) WITHOUT ROWID;
CREATE VIRTUAL TABLE track_search USING fts5(
  title, artist, album, tokenize = 'unicode61 remove_diacritics 2');
)";

// Added in version 2.
constexpr const char* kPlaylistSchema = R"(
CREATE TABLE playlists (id INTEGER PRIMARY KEY, name TEXT NOT NULL);
CREATE TABLE playlist_items (
  id INTEGER PRIMARY KEY, playlist_id INTEGER NOT NULL REFERENCES playlists(id) ON DELETE CASCADE,
  position INTEGER NOT NULL, path TEXT NOT NULL);
CREATE INDEX playlist_items_order ON playlist_items(playlist_id, position);
CREATE TABLE favourites (id INTEGER PRIMARY KEY, path TEXT NOT NULL UNIQUE);
)";

// Added in version 3.
constexpr const char* kListeningSchema = R"(
CREATE TABLE loudness (
  path TEXT PRIMARY KEY, size INTEGER NOT NULL, modified INTEGER NOT NULL, lufs REAL, peak REAL) WITHOUT ROWID;
CREATE TABLE plays (id INTEGER PRIMARY KEY, path TEXT NOT NULL, time INTEGER NOT NULL);
CREATE INDEX plays_path ON plays(path, time);
CREATE TABLE settings (name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;
)";

// Added in version 4. Uses the album's key, because its id can change.
constexpr const char* kCoverSchema = "CREATE TABLE found_covers (key TEXT PRIMARY KEY, jpeg BLOB NOT NULL);";

// Added in version 5.
constexpr const char* kChangesSchema = R"(
CREATE TABLE file_changes (
  id INTEGER PRIMARY KEY, batch INTEGER NOT NULL, time INTEGER NOT NULL, tool TEXT NOT NULL,
  kind TEXT NOT NULL, source TEXT NOT NULL, target TEXT NOT NULL, data TEXT NOT NULL);
CREATE INDEX file_changes_batch ON file_changes(batch);
)";

}  // namespace

Library::Impl::Impl(const std::filesystem::path& path)
    : db(toUtf8(path), SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE, 5000) {
    db.exec("PRAGMA journal_mode = WAL; PRAGMA synchronous = NORMAL; PRAGMA foreign_keys = ON;");
    const int version = db.execAndGet("PRAGMA user_version").getInt();
    if (version > kSchemaVersion)
        throw std::runtime_error("this library was made by a newer version of Lazy Player");
    if (version < kSchemaVersion) {
        Change change(db);
        if (version < 1) db.exec(kSchema);
        if (version < 2) db.exec(kPlaylistSchema);
        if (version < 3) db.exec(kListeningSchema);
        if (version < 4) db.exec(kCoverSchema);
        if (version < 5) db.exec(kChangesSchema);
        db.exec("PRAGMA user_version = " + std::to_string(kSchemaVersion));
        change.commit();
    }
}

Library::Library(const std::filesystem::path& database) : impl_(std::make_unique<Impl>(database)) {}
Library::~Library() = default;

LibraryCounts Library::counts() const {
    const auto count = [&](const char* sql) { return static_cast<int>(impl_->number(sql)); };
    return {count("SELECT count(*) FROM tracks"), count("SELECT count(*) FROM albums"),
            count("SELECT count(*) FROM artists"), count("SELECT count(*) FROM tracks WHERE available = 0")};
}

std::string Library::setting(const std::string& name) const {
    auto& rows = impl_->query("SELECT value FROM settings WHERE name = ?", name);
    std::string out = rows.executeStep() ? rows.getColumn(0).getString() : "";
    rows.reset();
    return out;
}

void Library::saveSetting(const std::string& name, const std::string& value) {
    impl_->run("INSERT OR REPLACE INTO settings(name, value) VALUES(?, ?)", name, value);
}

}  // namespace lazy
