#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace lazy {

struct ScanResult {
    int found = 0;      // music files seen
    int added = 0;
    int updated = 0;
    int unchanged = 0;  // not opened again
    int missing = 0;    // newly unavailable
    std::vector<std::string> offlineFolders;
    std::vector<std::string> unreadableFolders;
};

struct AlbumSummary {
    std::int64_t id = 0;
    std::string title, artist;
    int year = 0;
    int tracks = 0;
    int discs = 1;
    bool hasArtwork = false;
};

struct TrackSummary {
    std::int64_t id = 0;
    std::string title, artist, album, path;
    int disc = 0, track = 0;
    std::int64_t durationMs = 0;
};

struct LibraryCounts {
    int tracks = 0, albums = 0, artists = 0, unavailable = 0;
};

// Files that may need a person to look at them.
struct AttentionItem {
    std::string reason;  // "protected", "unreadable", "garbled", "no album", "guessed", "duplicate"
    std::string path;
};

// The library database. It holds facts about music files and never changes the files.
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

    // Reads new and changed files, then updates albums and covers.
    using Progress = std::function<void(int done, int total)>;
    ScanResult scan(const Progress& progress = {});

    LibraryCounts counts() const;
    std::vector<AlbumSummary> albums() const;
    std::vector<TrackSummary> albumTracks(std::int64_t album) const;
    std::vector<TrackSummary> search(const std::string& text, int limit = 50) const;
    std::string artwork(std::int64_t album) const;  // JPEG data, or ""
    std::vector<AttentionItem> needsAttention() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
