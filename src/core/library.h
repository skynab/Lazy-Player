#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lazy {

struct ScanResult {
    int found = 0;      // music files seen
    int added = 0;
    int updated = 0;
    int unchanged = 0;  // not opened again, unless it could not be read before
    int missing = 0;    // newly unavailable
    bool stopped = false;  // ended early on request
    std::vector<std::string> offlineFolders;
    std::vector<std::string> unreadableFolders;
};

struct AlbumSummary {
    std::int64_t id = 0;
    std::string title, artist;
    int year = 0;
    int tracks = 0;
    int discs = 1;
    std::int64_t durationMs = 0;
    std::string artwork;  // names the cover, for artwork(); "" if there is none
};

struct ArtistSummary {
    std::int64_t id = 0;
    std::string name;
    int albums = 0;  // albums where this is the album artist
    int tracks = 0;  // all tracks by this artist
};

struct GenreSummary {
    std::int64_t id = 0;
    std::string name;
    int albums = 0;
};

struct TrackSummary {
    std::int64_t id = 0;
    std::string title, artist, album, path;
    int disc = 0, track = 0;
    std::int64_t durationMs = 0;
    std::int64_t albumId = 0;  // 0 if it is not on an album
    std::string artwork;
    bool available = true;  // the file was there at the last scan, and is not damaged or protected
};

struct PlaylistSummary {
    std::int64_t id = 0;
    std::string name;
    int tracks = 0;
    std::int64_t durationMs = 0;
};

// One place in a playlist. The same track can have several.
struct PlaylistItem {
    std::int64_t id = 0;
    TrackSummary track;
};

// A place among the files. "path" is relative to the music folder and uses "/", so it
// does not tell where that is on the computer.
struct FolderSummary {
    std::int64_t root = 0;  // which music folder
    std::string path, name;
    int tracks = 0;  // in it and in the folders inside it
};

struct FolderContents {
    std::vector<FolderSummary> folders;
    std::vector<TrackSummary> tracks;  // by file name
};

// A file whose loudness is not known yet.
struct Unmeasured {
    std::int64_t track = 0;
    std::string path;
    std::int64_t size = 0, modified = 0;
};

struct StoredLoudness {
    double lufs = 0, peak = 0;
};

struct PlayedTrack {
    TrackSummary track;
    std::int64_t last = 0;  // seconds since 1970
    int times = 0;
};

struct LibraryCounts {
    int tracks = 0, albums = 0, artists = 0, unavailable = 0;
};

// Files that may need a person to look at them.
struct AttentionItem {
    std::string reason;  // "protected", "unreadable", "garbled", "no album", "guessed", "duplicate"
    std::string path;
};

// Everything that tidying the files needs to know about one of them.
struct FileFacts {
    std::int64_t id = 0;
    std::string root, path;  // its music folder, and the whole path
    std::int64_t size = 0, durationMs = 0;
    bool available = false, readable = false;  // "readable": not damaged or protected
    bool guessed = false, garbled = false, compilation = false;
    std::string title, artist, mainArtist, album, albumArtist;  // as tagged or guessed
    int year = 0, disc = 0, track = 0;
    std::int64_t albumId = 0;  // 0 if it is not on an album
    std::string albumTitle, albumBy, artwork;  // of the whole album
    std::string genre;
};

// One change to the files, kept so that it can be undone. A batch is what one press of a
// button did.
struct FileChange {
    std::int64_t id = 0, batch = 0, time = 0;
    std::string tool;    // what the person chose, such as "organise"
    std::string kind;    // "move", "remove", "cover", "embed" or "tags"
    std::string source, target, data;
};

// Duplicates that were taken away are kept in a folder with this name, inside the music
// folder they came from, until a person deletes them for good. Scans pass it by.
inline constexpr const char* kRemovedFolder = "Lazy Player removed files";

// The library database. It holds facts about music files and never changes the files;
// only "core/health.h" does that.
// Use one object from one thread at a time.
class Library {
public:
    explicit Library(const std::filesystem::path& database);
    ~Library();
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // Remembers a folder for scanning. Folders inside an already added one are covered by it.
    // Returns false if the folder does not exist.
    bool addFolder(const std::filesystem::path& folder);
    std::vector<std::string> folders() const;
    // Forgets a folder and its tracks. The files themselves are not touched.
    void removeFolder(const std::string& folder);

    // Reads new and changed files, then updates albums and covers.
    // The callback returns false to stop early; the next scan continues from there.
    using Progress = std::function<bool(int done, int total)>;
    ScanResult scan(const Progress& progress = {});

    LibraryCounts counts() const;
    std::vector<AlbumSummary> albums() const;
    std::optional<AlbumSummary> album(std::int64_t id) const;
    std::vector<AlbumSummary> artistAlbums(std::int64_t artist) const;
    std::vector<AlbumSummary> genreAlbums(std::int64_t genre) const;
    std::vector<ArtistSummary> artists() const;
    std::vector<GenreSummary> genres() const;
    std::vector<TrackSummary> albumTracks(std::int64_t album) const;
    std::vector<TrackSummary> artistTracks(std::int64_t artist) const;
    std::vector<TrackSummary> tracks(int offset, int limit) const;  // by title
    // In the order given. Unknown ids are left out.
    std::vector<TrackSummary> tracksById(const std::vector<std::int64_t>& ids) const;
    std::vector<TrackSummary> search(const std::string& text, int limit = 50) const;
    std::string artwork(const std::string& name) const;  // JPEG data, or ""
    std::vector<AlbumSummary> albumsWithoutCover() const;
    std::vector<AlbumSummary> albumsWithFoundCover() const;
    // A cover that came from a person or from the internet. It is kept here, never in the
    // music folder, and is used only while the album has no cover of its own.
    // Returns false if the album is gone or the image cannot be read.
    bool setFoundCover(std::int64_t album, const std::string& image);
    bool removeFoundCover(std::int64_t album);
    std::vector<FolderSummary> musicFolders() const;
    // Looks only in the library, never at the disk. With "inside", lists every track in the
    // folders inside it as well, and no folders.
    FolderContents folder(std::int64_t root, const std::string& path, bool inside = false) const;
    std::vector<AttentionItem> needsAttention() const;

    // Loudness, measured once for each version of a file. Tracks in "first" come first.
    std::optional<Unmeasured> nextUnmeasured(const std::vector<std::int64_t>& first) const;
    int unmeasured() const;
    void saveLoudness(const Unmeasured& file, std::optional<StoredLoudness> loudness);  // nothing: cannot be measured
    std::optional<StoredLoudness> trackLoudness(std::int64_t track) const;
    // Of the whole album that the track is on, as far as it has been measured.
    std::optional<StoredLoudness> albumLoudness(std::int64_t track) const;

    // What has been played, by file path like playlists.
    void recordPlay(std::int64_t track, std::int64_t time);
    std::vector<PlayedTrack> recentlyPlayed(int limit) const;
    std::vector<PlayedTrack> mostPlayed(int limit) const;
    void clearHistory();

    std::string setting(const std::string& name) const;  // "" if it was never set
    void saveSetting(const std::string& name, const std::string& value);
    // For core/health.h, which changes files and then tells the library.
    std::vector<FileFacts> files() const;  // by path
    // Playlists, favourites, the history and the track's id follow the file.
    void fileMoved(const std::string& from, const std::string& to);
    // Forgets the file. Playlists and so on use "instead" from now on.
    void fileReplaced(const std::string& path, const std::string& instead);
    void fileRewritten(const std::string& path, std::int64_t size, std::int64_t modified);  // with the same sound
    void forgetTrack(std::int64_t track);

    std::int64_t addChange(const FileChange& change);  // returns its id
    void dropChange(std::int64_t id);
    std::int64_t nextBatch() const;
    std::vector<FileChange> lastBatch() const;      // newest first
    std::vector<FileChange> removedFiles() const;

    std::vector<std::string> trackPaths() const;  // by id
    std::vector<std::int64_t> trackIds(const std::vector<std::string>& paths) const;  // unknown ones are left out

    // Playlists and favourites remember file paths. They outlast an unplugged drive, and
    // also a folder that is removed and added again. Tracks not in the library are hidden.
    std::vector<PlaylistSummary> playlists() const;
    std::optional<PlaylistSummary> playlist(std::int64_t id) const;
    std::vector<PlaylistItem> playlistItems(std::int64_t playlist) const;
    std::int64_t createPlaylist(const std::string& name);
    bool renamePlaylist(std::int64_t id, const std::string& name);
    bool deletePlaylist(std::int64_t id);
    bool addToPlaylist(std::int64_t id, const std::vector<std::int64_t>& tracks);
    bool removeFromPlaylist(std::int64_t id, std::int64_t item);
    // Puts the item just before another one, or last if "before" is 0.
    bool moveInPlaylist(std::int64_t id, std::int64_t item, std::int64_t before);
    std::vector<TrackSummary> favourites() const;  // newest first
    bool setFavourite(std::int64_t track, bool on);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
