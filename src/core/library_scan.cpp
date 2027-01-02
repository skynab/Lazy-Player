#include "core/library_impl.h"

#include <algorithm>
#include <optional>
#include <system_error>
#include <unordered_map>
#include <utility>

#include "core/artwork.h"
#include "core/grouping.h"
#include "core/guess.h"
#include "core/parallel.h"
#include "core/tags.h"
#include "core/text.h"

// Music folders, and reading what is in them.
namespace lazy {

namespace fs = std::filesystem;

struct FoundFile {
    fs::path path;
    std::int64_t size = 0;
    std::int64_t modified = 0;
    bool retry = false;  // has not changed, but could not be read before
};

// Combines a file's tags with what its name and folders suggest.
struct TrackRecord {
    FileTags tags;
    bool guessed = false;
};

namespace {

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

std::int64_t Library::Impl::artistId(const std::string& name) {
    const auto key = matchKey(name);
    run("INSERT INTO artists(name, key, sort) VALUES(?, ?, ?) ON CONFLICT(key) DO NOTHING", name,
        key, sortKey(name));
    return number("SELECT id FROM artists WHERE key = ?", key);
}

void Library::Impl::save(std::int64_t folder, const FoundFile& file, const TrackRecord& record) {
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

void Library::Impl::scanFolder(std::int64_t folder, const fs::path& root, ScanResult& result,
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
        bool available, unreadable, seen = false;
    };
    std::unordered_map<std::string, Known> known;
    auto& rows = query("SELECT path, id, size, modified, available, status = 'unreadable' FROM tracks WHERE folder_id = ?", folder);
    while (rows.executeStep())
        known[rows.getColumn(0).getString()] = {rows.getColumn(1).getInt64(), rows.getColumn(2).getInt64(),
                                                rows.getColumn(3).getInt64(), rows.getColumn(4).getInt() != 0,
                                                rows.getColumn(5).getInt() != 0};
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
                // Another program may have been keeping it to itself.
                if (it->second.unreadable) {
                    file.retry = true;
                    toRead.push_back(std::move(file));
                }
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
        for (std::size_t i = 0; i < count; ++i) {
            const auto& file = toRead[start + i];
            if (file.retry) {
                if (records[i].tags.status == FileStatus::Unreadable) continue;
                --result.unchanged, ++result.updated;
            }
            save(folder, file, records[i]);
        }
        change.commit();
        if (progress && !progress(static_cast<int>(start + count), static_cast<int>(toRead.size()))) {
            result.stopped = true;
            return;
        }
    }
}

void Library::Impl::regroup() {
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

void Library::Impl::updateArtwork(const Progress& progress, ScanResult& result) {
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

}  // namespace lazy
