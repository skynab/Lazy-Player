#include "core/library.h"

#include <SQLiteCpp/SQLiteCpp.h>
#include <SQLiteCpp/VariadicBind.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <unordered_map>

#include "core/artwork.h"
#include "core/grouping.h"
#include "core/guess.h"
#include "core/parallel.h"
#include "core/tags.h"
#include "core/text.h"

namespace lazy {
namespace {

namespace fs = std::filesystem;
constexpr int kSchemaVersion = 5;

// Takes the right to write from the start. Otherwise a change that begins by reading would
// fail if the other connection (the scan, or the interface) wrote in between.
struct Change : SQLite::Transaction {
    explicit Change(SQLite::Database& db) : Transaction(db, SQLite::TransactionBehavior::IMMEDIATE) {}
};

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

// A cover's name contains its size, so a browser never shows an old cover that had the same id.
#define ARTWORK_NAME "ifnull((SELECT w.id || '-' || length(w.jpeg) FROM artwork w WHERE w.id = a.artwork_id), '')"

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

struct FoundFile {
    fs::path path;
    std::int64_t size = 0;
    std::int64_t modified = 0;
};

// Lists music files. A folder that cannot be read is reported and skipped.
void walk(const fs::path& folder, std::vector<FoundFile>& files, std::vector<std::string>& failed) {
    std::error_code error;
    std::vector<fs::path> children;
    fs::directory_iterator it(folder, error);
    for (; !error && it != fs::directory_iterator(); it.increment(error)) {
        std::error_code itemError;
        const auto type = it->symlink_status(itemError).type();
        if (itemError) continue;
        if (type == fs::file_type::directory) {
            if (toUtf8(it->path().filename()) != kRemovedFolder) children.push_back(it->path());
        } else if (isMusicFile(it->path()) && it->is_regular_file(itemError)) {
            const auto size = it->file_size(itemError);
            if (itemError) continue;
            const auto time = it->last_write_time(itemError);
            if (itemError) continue;
            files.push_back({it->path(), static_cast<std::int64_t>(size),
                             static_cast<std::int64_t>(time.time_since_epoch().count())});
        }
    }
    if (error) failed.push_back(toUtf8(folder));
    for (const auto& child : children) walk(child, files, failed);
}

bool isInside(fs::path inner, const fs::path& outer) {
    std::error_code error;
    while (true) {
        if (fs::equivalent(inner, outer, error)) return true;
        const auto parent = inner.parent_path();
        if (parent == inner || parent.empty()) return false;
        inner = parent;
    }
}

std::string join(const std::vector<std::string>& parts) {
    std::string out;
    for (const auto& part : parts) out += (out.empty() ? "" : ", ") + part;
    return out;
}

const char* statusName(FileStatus status) {
    return status == FileStatus::Ok ? "ok" : status == FileStatus::Protected ? "protected" : "unreadable";
}

// Combines a file's tags with what its name and folders suggest.
struct TrackRecord {
    FileTags tags;
    bool guessed = false;
};

TrackRecord readTrack(const fs::path& path, const fs::path& root) {
    TrackRecord r{readTags(path)};
    auto& t = r.tags;
    const auto guess = guessFromPath(path.lexically_relative(root));
    if (t.title.empty()) t.title = guess.title, r.guessed = true;
    if (t.artists.empty() && !t.albumArtist.empty()) t.artists = {t.albumArtist};
    if (t.artists.empty() && !guess.artist.empty()) t.artists = {guess.artist}, r.guessed = true;
    if (t.artists.empty()) t.artists = {"Unknown Artist"};
    if (t.album.empty() && !guess.album.empty()) t.album = guess.album, r.guessed = true;
    const int suffix = takeDiscSuffix(t.album);
    if (t.disc == 0) t.disc = guess.disc ? guess.disc : suffix;
    if (t.track == 0) t.track = guess.track;
    return r;
}

}  // namespace

struct Library::Impl {
    SQLite::Database db;
    mutable std::unordered_map<std::string, std::unique_ptr<SQLite::Statement>> statements;

    explicit Impl(const fs::path& path)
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

    // Prepares each statement once.
    template <typename... Args>
    SQLite::Statement& query(const std::string& sql, const Args&... args) const {
        auto& statement = statements[sql];
        if (!statement) statement = std::make_unique<SQLite::Statement>(db, sql);
        statement->reset();
        statement->clearBindings();
        if constexpr (sizeof...(args) > 0) SQLite::bind(*statement, args...);
        return *statement;
    }

    template <typename... Args>
    void run(const std::string& sql, const Args&... args) {
        auto& statement = query(sql, args...);
        while (statement.executeStep()) {}
        statement.reset();
    }

    template <typename... Args>
    std::int64_t number(const std::string& sql, const Args&... args) const {
        auto& statement = query(sql, args...);
        const std::int64_t value = statement.executeStep() ? statement.getColumn(0).getInt64() : 0;
        statement.reset();
        return value;
    }

    std::int64_t artistId(const std::string& name) {
        const auto key = matchKey(name);
        run("INSERT INTO artists(name, key, sort) VALUES(?, ?, ?) ON CONFLICT(key) DO NOTHING", name,
            key, sortKey(name));
        return number("SELECT id FROM artists WHERE key = ?", key);
    }

    void save(std::int64_t folder, const FoundFile& file, const TrackRecord& record) {
        const auto& t = record.tags;
        const auto path = toUtf8(file.path);
        // The row keeps its id, so playlists survive changes to a file's tags.
        run("INSERT INTO tracks(folder_id, path, size, modified, status, title, artist, main_artist,"
            " album, album_artist, year, disc, track, compilation, duration_ms, guessed, garbled)"
            " VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(path) DO UPDATE SET"
            " folder_id=excluded.folder_id, size=excluded.size, modified=excluded.modified,"
            " available=1, status=excluded.status, title=excluded.title, artist=excluded.artist,"
            " main_artist=excluded.main_artist, album=excluded.album,"
            " album_artist=excluded.album_artist, year=excluded.year, disc=excluded.disc,"
            " track=excluded.track, compilation=excluded.compilation,"
            " duration_ms=excluded.duration_ms, guessed=excluded.guessed, garbled=excluded.garbled",
            folder, path, file.size, file.modified, statusName(t.status), t.title, join(t.artists),
            t.artists.front(), t.album, t.albumArtist, t.year, t.disc, t.track,
            static_cast<int>(t.compilation), t.durationMs, static_cast<int>(record.guessed),
            static_cast<int>(t.garbled));
        const auto id = number("SELECT id FROM tracks WHERE path = ?", path);
        run("DELETE FROM track_artists WHERE track_id = ?", id);
        run("DELETE FROM track_genres WHERE track_id = ?", id);
        for (std::size_t i = 0; i < t.artists.size(); ++i)
            run("INSERT INTO track_artists VALUES(?, ?, ?)", id, artistId(t.artists[i]),
                static_cast<int>(i));
        for (const auto& genre : t.genres) {
            const auto key = matchKey(genre);
            run("INSERT INTO genres(name, key) VALUES(?, ?) ON CONFLICT(key) DO NOTHING", genre, key);
            run("INSERT OR IGNORE INTO track_genres SELECT ?, id FROM genres WHERE key = ?", id, key);
        }
        // Its album may have a new cover.
        run("UPDATE albums SET artwork_checked = 0 WHERE id = (SELECT album_id FROM tracks WHERE id = ?)",
            id);
    }

    void scanFolder(std::int64_t folder, const fs::path& root, ScanResult& result,
                    const Progress& progress) {
        std::error_code error;
        if (!fs::is_directory(root, error)) {
            // For example an unplugged drive. Keep everything, marked as unavailable.
            result.offlineFolders.push_back(toUtf8(root));
            result.missing += db.exec("UPDATE tracks SET available = 0 WHERE available = 1 AND folder_id = " +
                                      std::to_string(folder));
            return;
        }
        struct Known {
            std::int64_t id, size, modified;
            bool available, seen = false;
        };
        std::unordered_map<std::string, Known> known;
        auto& rows = query("SELECT path, id, size, modified, available FROM tracks WHERE folder_id = ?", folder);
        while (rows.executeStep())
            known[rows.getColumn(0).getString()] = {rows.getColumn(1).getInt64(), rows.getColumn(2).getInt64(),
                                                    rows.getColumn(3).getInt64(), rows.getColumn(4).getInt() != 0};
        rows.reset();

        std::vector<FoundFile> files;
        walk(root, files, result.unreadableFolders);
        result.found += static_cast<int>(files.size());

        std::vector<FoundFile> toRead;
        {
            Change change(db);
            for (auto& file : files) {
                const auto it = known.find(toUtf8(file.path));
                if (it != known.end()) it->second.seen = true;
                if (it == known.end()) {
                    ++result.added;
                    toRead.push_back(std::move(file));
                } else if (it->second.size != file.size || it->second.modified != file.modified) {
                    ++result.updated;
                    toRead.push_back(std::move(file));
                } else {
                    ++result.unchanged;
                    if (!it->second.available)
                        run("UPDATE tracks SET available = 1 WHERE id = ?", it->second.id);
                }
            }
            for (const auto& [path, track] : known) {
                if (track.seen || !track.available) continue;
                run("UPDATE tracks SET available = 0 WHERE id = ?", track.id);
                ++result.missing;
            }
            change.commit();
        }

        constexpr std::size_t kBatch = 200;  // saved as we go, so an interrupted scan can resume
        for (std::size_t start = 0; start < toRead.size(); start += kBatch) {
            const auto count = std::min(kBatch, toRead.size() - start);
            std::vector<TrackRecord> records(count);
            parallelFor(count, [&](std::size_t i) { records[i] = readTrack(toRead[start + i].path, root); });
            Change change(db);
            for (std::size_t i = 0; i < count; ++i) save(folder, toRead[start + i], records[i]);
            change.commit();
            if (progress && !progress(static_cast<int>(start + count), static_cast<int>(toRead.size()))) {
                result.stopped = true;
                return;
            }
        }
    }

    void regroup() {
        std::vector<TrackTags> tracks;
        auto& rows = query(
            "SELECT id, path, album, album_artist, main_artist, year, compilation FROM tracks ORDER BY id");
        while (rows.executeStep()) {
            const auto folder = albumFolder(fromUtf8(rows.getColumn(1).getString()));
            tracks.push_back({rows.getColumn(0).getInt64(), toUtf8(folder), rows.getColumn(2).getString(),
                              rows.getColumn(3).getString(), rows.getColumn(4).getString(),
                              rows.getColumn(5).getInt(), rows.getColumn(6).getInt() != 0});
        }
        rows.reset();

        Change change(db);
        db.exec("CREATE TEMP TABLE IF NOT EXISTS old_albums(track INTEGER PRIMARY KEY, album INTEGER);"
                "DELETE FROM old_albums;"
                "INSERT INTO old_albums SELECT id, album_id FROM tracks;"
                "UPDATE tracks SET album_id = NULL;");
        for (const auto& group : groupAlbums(tracks)) {
            run("INSERT INTO albums(key, title, sort, artist_id, year, compilation) VALUES(?,?,?,?,?,?)"
                " ON CONFLICT(key) DO UPDATE SET title=excluded.title, sort=excluded.sort,"
                " artist_id=excluded.artist_id, year=excluded.year, compilation=excluded.compilation",
                group.key, group.title, sortKey(group.title), artistId(group.artist), group.year,
                static_cast<int>(group.compilation));
            const auto album = number("SELECT id FROM albums WHERE key = ?", group.key);
            for (const auto track : group.tracks)
                run("UPDATE tracks SET album_id = ? WHERE id = ?", album, track);
        }
        db.exec(
            // Look for covers again in albums that gained or lost tracks.
            "UPDATE albums SET artwork_checked = 0 WHERE id IN ("
            "  SELECT t.album_id FROM tracks t JOIN old_albums o ON o.track = t.id WHERE o.album IS NOT t.album_id"
            "  UNION SELECT o.album FROM tracks t JOIN old_albums o ON o.track = t.id WHERE o.album IS NOT t.album_id);"
            "DELETE FROM albums WHERE id NOT IN (SELECT album_id FROM tracks WHERE album_id IS NOT NULL);"
            "DELETE FROM artists WHERE id NOT IN (SELECT artist_id FROM track_artists)"
            "  AND id NOT IN (SELECT artist_id FROM albums);"
            "DELETE FROM genres WHERE id NOT IN (SELECT genre_id FROM track_genres);"
            "DELETE FROM track_search;"
            "INSERT INTO track_search(rowid, title, artist, album)"
            "  SELECT id, title, artist || ' ' || album_artist, album FROM tracks;");
        change.commit();
    }

    void updateArtwork(const Progress& progress, ScanResult& result) {
        struct Job {
            std::int64_t album = 0;
            bool lookInside = false;
            std::vector<fs::path> tracks;
            std::optional<std::string> cover;
        };
        std::vector<Job> jobs;
        auto& rows = query(
            "SELECT a.id, a.artwork_checked, t.path FROM albums a JOIN tracks t ON t.album_id = a.id"
            " WHERE t.available = 1 AND (a.artwork_checked = 0 OR a.artwork_id IS NULL"
            " OR a.key IN (SELECT key FROM found_covers))"
            " ORDER BY a.id, t.disc, t.track, t.id");
        while (rows.executeStep()) {
            const auto album = rows.getColumn(0).getInt64();
            if (jobs.empty() || jobs.back().album != album)
                jobs.push_back({album, rows.getColumn(1).getInt() == 0, {}, {}});
            jobs.back().tracks.push_back(fromUtf8(rows.getColumn(2).getString()));
        }
        rows.reset();

        constexpr std::size_t kBatch = 50;
        for (std::size_t start = 0; start < jobs.size(); start += kBatch) {
            const auto count = std::min(kBatch, jobs.size() - start);
            parallelFor(count, [&](std::size_t i) {
                auto& job = jobs[start + i];
                job.cover = findCover(job.tracks, job.lookInside);
            });
            Change change(db);
            for (std::size_t i = 0; i < count; ++i) {
                auto& job = jobs[start + i];
                if (job.cover) {
                    auto& insert = query("INSERT INTO artwork(jpeg) VALUES(?) ON CONFLICT(jpeg) DO NOTHING");
                    insert.bind(1, job.cover->data(), static_cast<int>(job.cover->size()));
                    insert.executeStep();
                    insert.reset();
                    auto& update = query(
                        "UPDATE albums SET artwork_id = (SELECT id FROM artwork WHERE jpeg = ?) WHERE id = ?");
                    update.bind(1, job.cover->data(), static_cast<int>(job.cover->size()));
                    update.bind(2, job.album);
                    update.executeStep();
                    update.reset();
                    job.cover.reset();
                } else if (job.lookInside) {
                    run("UPDATE albums SET artwork_id = NULL WHERE id = ?", job.album);
                }
                useFoundCover(job.album);
                run("UPDATE albums SET artwork_checked = 1 WHERE id = ?", job.album);
            }
            change.commit();
            if (progress && !progress(0, 0)) {
                result.stopped = true;
                return;
            }
        }
        db.exec("DELETE FROM artwork WHERE id NOT IN"
                " (SELECT artwork_id FROM albums WHERE artwork_id IS NOT NULL)");
    }

    static std::vector<TrackSummary> readTracks(SQLite::Statement& rows) {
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

    // Gives an album without a cover the one that was found for it, if there is one.
    void useFoundCover(std::int64_t album) {
        run("INSERT INTO artwork(jpeg) SELECT f.jpeg FROM found_covers f JOIN albums a ON a.key = f.key"
            " WHERE a.id = ? AND a.artwork_id IS NULL ON CONFLICT(jpeg) DO NOTHING", album);
        run("UPDATE albums SET artwork_id = (SELECT w.id FROM artwork w JOIN found_covers f ON f.jpeg = w.jpeg"
            " WHERE f.key = albums.key) WHERE id = ? AND artwork_id IS NULL", album);
    }

    static std::vector<PlayedTrack> readPlayed(const Library& library, SQLite::Statement& rows) {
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

    static std::vector<PlaylistSummary> readPlaylists(SQLite::Statement& rows) {
        std::vector<PlaylistSummary> out;
        while (rows.executeStep())
            out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(), rows.getColumn(2).getInt(),
                           rows.getColumn(3).getInt64()});
        rows.reset();
        return out;
    }

    // Runs one change and tells whether it had any effect.
    template <typename... Args>
    bool changes(const std::string& sql, const Args&... args) {
        run(sql, args...);
        return db.getChanges() > 0;
    }

    static std::vector<AlbumSummary> readAlbums(SQLite::Statement& rows) {
        std::vector<AlbumSummary> out;
        while (rows.executeStep())
            out.push_back({rows.getColumn(0).getInt64(), rows.getColumn(1).getString(),
                           rows.getColumn(2).getString(), rows.getColumn(3).getInt(), rows.getColumn(4).getInt(),
                           rows.getColumn(5).getInt(), rows.getColumn(6).getInt64(),
                           rows.getColumn(7).getString()});
        rows.reset();
        return out;
    }
};

Library::Library(const fs::path& database) : impl_(std::make_unique<Impl>(database)) {}
Library::~Library() = default;

bool Library::addFolder(const fs::path& folder) {
    std::error_code error;
    if (!fs::is_directory(folder, error)) return false;
    auto path = fs::absolute(folder).lexically_normal();
    if (!path.has_filename() && path.has_relative_path()) path = path.parent_path();  // trailing slash

    std::vector<std::pair<std::int64_t, fs::path>> existing;
    auto& rows = impl_->query("SELECT id, path FROM folders");
    while (rows.executeStep())
        existing.emplace_back(rows.getColumn(0).getInt64(), fromUtf8(rows.getColumn(1).getString()));
    rows.reset();
    for (const auto& [id, other] : existing)
        if (isInside(path, other)) return true;

    Change change(impl_->db);
    impl_->run("INSERT INTO folders(path) VALUES(?)", toUtf8(path));
    const auto added = impl_->db.getLastInsertRowid();
    for (const auto& [id, other] : existing) {
        if (!isInside(other, path)) continue;
        impl_->run("UPDATE tracks SET folder_id = ? WHERE folder_id = ?", added, id);
        impl_->run("DELETE FROM folders WHERE id = ?", id);
    }
    change.commit();
    return true;
}

std::vector<std::string> Library::folders() const {
    std::vector<std::string> out;
    auto& rows = impl_->query("SELECT path FROM folders ORDER BY path");
    while (rows.executeStep()) out.push_back(rows.getColumn(0).getString());
    rows.reset();
    return out;
}

void Library::removeFolder(const std::string& folder) {
    Change change(impl_->db);
    impl_->run("DELETE FROM folders WHERE path = ?", folder);  // its tracks go with it
    change.commit();
    impl_->regroup();
}

ScanResult Library::scan(const Progress& progress) {
    ScanResult result;
    std::vector<std::pair<std::int64_t, std::string>> list;
    auto& rows = impl_->query("SELECT id, path FROM folders ORDER BY id");
    while (rows.executeStep()) list.emplace_back(rows.getColumn(0).getInt64(), rows.getColumn(1).getString());
    rows.reset();
    for (const auto& [id, path] : list)
        if (!result.stopped) impl_->scanFolder(id, fromUtf8(path), result, progress);
    // Always regroup: it is quick, and completes the work of an interrupted scan.
    impl_->regroup();
    if (!result.stopped) impl_->updateArtwork(progress, result);
    return result;
}

LibraryCounts Library::counts() const {
    const auto count = [&](const char* sql) { return static_cast<int>(impl_->number(sql)); };
    return {count("SELECT count(*) FROM tracks"), count("SELECT count(*) FROM albums"),
            count("SELECT count(*) FROM artists"), count("SELECT count(*) FROM tracks WHERE available = 0")};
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

std::vector<FileChange> Library::lastBatch() const {
    return readChanges(impl_->query(
        "SELECT id, batch, time, tool, kind, source, target, data FROM file_changes"
        " WHERE batch = (SELECT max(batch) FROM file_changes) ORDER BY id DESC"));
}

std::vector<FileChange> Library::removedFiles() const {
    return readChanges(impl_->query("SELECT id, batch, time, tool, kind, source, target, data FROM file_changes"
                                    " WHERE kind = 'remove' ORDER BY id"));
}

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

namespace {
std::string playlistQuery(const std::string& where) {
    return "SELECT p.id, p.name, count(t.id), ifnull(sum(t.duration_ms), 0) FROM playlists p"
           " LEFT JOIN playlist_items i ON i.playlist_id = p.id LEFT JOIN tracks t ON t.path = i.path " +
           where + " GROUP BY p.id ORDER BY p.name COLLATE NOCASE, p.id";
}
}  // namespace

std::vector<PlaylistSummary> Library::playlists() const {
    return Impl::readPlaylists(impl_->query(playlistQuery("")));
}

std::optional<PlaylistSummary> Library::playlist(std::int64_t id) const {
    auto found = Impl::readPlaylists(impl_->query(playlistQuery("WHERE p.id = ?"), id));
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

namespace {
// The stored loudness of a track "t", if it is for the file as it is now.
constexpr const char* kMeasured = " JOIN loudness l ON l.path = t.path AND l.size = t.size AND l.modified = t.modified ";
constexpr const char* kUnmeasured =
    " FROM tracks t WHERE t.available = 1 AND t.status = 'ok' AND NOT EXISTS"
    " (SELECT 1 FROM loudness l WHERE l.path = t.path AND l.size = t.size AND l.modified = t.modified) ";
}  // namespace

std::optional<Unmeasured> Library::nextUnmeasured(const std::vector<std::int64_t>& first) const {
    const auto read = [](SQLite::Statement& rows) {
        std::optional<Unmeasured> out;
        if (rows.executeStep())
            out = Unmeasured{rows.getColumn(0).getInt64(), rows.getColumn(1).getString(), rows.getColumn(2).getInt64(),
                             rows.getColumn(3).getInt64()};
        rows.reset();
        return out;
    };
    const std::string select = std::string("SELECT t.id, t.path, t.size, t.modified") + kUnmeasured;
    for (const auto id : first)
        if (auto found = read(impl_->query(select + "AND t.id = ?", id))) return found;
    return read(impl_->query(select + "ORDER BY t.album_id, t.id LIMIT 1"));
}

int Library::unmeasured() const {
    return static_cast<int>(impl_->number(std::string("SELECT count(*)") + kUnmeasured));
}

void Library::saveLoudness(const Unmeasured& file, std::optional<StoredLoudness> loudness) {
    auto& row = impl_->query("INSERT OR REPLACE INTO loudness(path, size, modified, lufs, peak) VALUES(?,?,?,?,?)");
    row.bind(1, file.path);
    row.bind(2, file.size);
    row.bind(3, file.modified);
    if (loudness) {
        row.bind(4, loudness->lufs);
        row.bind(5, loudness->peak);
    }
    row.executeStep();
    row.reset();
}

std::optional<StoredLoudness> Library::trackLoudness(std::int64_t track) const {
    auto& rows = impl_->query(
        std::string("SELECT l.lufs, l.peak FROM tracks t") + kMeasured + "WHERE t.id = ? AND l.lufs IS NOT NULL", track);
    std::optional<StoredLoudness> out;
    if (rows.executeStep()) out = StoredLoudness{rows.getColumn(0).getDouble(), rows.getColumn(1).getDouble()};
    rows.reset();
    return out;
}

std::optional<StoredLoudness> Library::albumLoudness(std::int64_t track) const {
    auto& rows = impl_->query(std::string("SELECT l.lufs, l.peak, t.duration_ms FROM tracks t") + kMeasured +
                                  "WHERE t.album_id = (SELECT album_id FROM tracks WHERE id = ?) AND l.lufs IS NOT NULL",
                              track);
    // The average of the sound's power, in which long tracks count for more.
    double power = 0, time = 0, peak = 0;
    while (rows.executeStep()) {
        const double duration = std::max(1.0, rows.getColumn(2).getDouble());
        power += duration * std::pow(10, rows.getColumn(0).getDouble() / 10);
        time += duration;
        peak = std::max(peak, rows.getColumn(1).getDouble());
    }
    rows.reset();
    if (time == 0) return trackLoudness(track);  // not on an album
    return StoredLoudness{10 * std::log10(power / time), peak};
}

void Library::recordPlay(std::int64_t track, std::int64_t time) {
    impl_->run("INSERT INTO plays(path, time) SELECT path, ? FROM tracks WHERE id = ?", time, track);
}

namespace {
std::string playedQuery(const char* order) {
    return std::string("SELECT t.id, p.last, p.times FROM (SELECT path, max(time) AS last, max(id) AS latest,"
                       " count(*) AS times FROM plays GROUP BY path) p JOIN tracks t ON t.path = p.path ORDER BY ") +
           order + " LIMIT ?";
}
}  // namespace

std::vector<PlayedTrack> Library::recentlyPlayed(int limit) const {
    return impl_->readPlayed(*this, impl_->query(playedQuery("p.last DESC, p.latest DESC"), limit));
}

std::vector<PlayedTrack> Library::mostPlayed(int limit) const {
    return impl_->readPlayed(*this, impl_->query(playedQuery("p.times DESC, p.last DESC"), limit));
}

void Library::clearHistory() { impl_->run("DELETE FROM plays"); }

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
