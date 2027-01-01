#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "audio/queue.h"
#include "core/library.h"
#include "server/watcher.h"

namespace lazy {

struct ScanStatus {
    bool running = false;
    bool changing = false;      // files are being changed; a scan follows
    int done = 0, total = 0;
    std::uint64_t version = 1;  // changes when the library's contents may have
    std::uint64_t lists = 1;    // changes when playlists, favourites or the history may have
    std::string problem;        // what went wrong in the last scan, or ""
};

// The library, shared safely between threads, with scanning in the background.
// Also knows files that were opened directly; those have negative ids.
class Catalog {
public:
    explicit Catalog(const std::filesystem::path& dataFolder);
    ~Catalog();
    Catalog(const Catalog&) = delete;
    Catalog& operator=(const Catalog&) = delete;

    // Runs "use" with exclusive access to the library.
    template <typename Use>
    auto read(const Use& use) const {
        std::scoped_lock lock(mutex_);
        return use(static_cast<const Library&>(library_));
    }

    // Runs "use" to change something that open pages do not have to hear about.
    template <typename Use>
    auto change(const Use& use) {
        std::scoped_lock lock(mutex_);
        return use(library_);
    }

    // Runs "use" to change albums, so that open pages load them again.
    template <typename Use>
    auto changeAlbums(const Use& use) {
        auto result = change(use);
        std::scoped_lock lock(scanMutex_);
        ++status_.version;
        return result;
    }

    // Runs "use" to change playlists, favourites or the history.
    template <typename Use>
    auto changeLists(const Use& use) {
        auto result = [&] {
            std::scoped_lock lock(mutex_);
            return use(library_);
        }();
        std::scoped_lock lock(scanMutex_);
        ++status_.lists;
        return result;
    }

    std::optional<std::int64_t> openFile(const std::filesystem::path& file);  // nullopt if unreadable
    std::vector<TrackSummary> tracks(const std::vector<std::int64_t>& ids) const;
    std::optional<TrackSummary> track(std::int64_t id) const;

    void recordPlay(std::int64_t track);  // now; tracks that are not in the library are ignored

    bool addFolder(const std::filesystem::path& folder);
    bool removeFolder(const std::string& folder);  // false while a scan is running
    void startScan();  // if one is running, it is followed by another
    ScanStatus status() const;

    // Runs "work" in the background with a library connection of its own, then scans. There is
    // never a scan at the same time. Returns false, doing nothing, if one is running now.
    using Work = std::function<void(Library&, const Library::Progress&)>;
    bool startWork(Work work);
    void stopWork();    // ends it early
    void finishWork();  // ends it early, and waits until it has

    // Runs "use" with a library connection of its own, for something that takes long.
    template <typename Use>
    auto aside(const Use& use) const {
        Library library(database_);
        return use(static_cast<const Library&>(library));
    }

private:
    void scanLoop();

    std::filesystem::path database_;
    mutable std::mutex mutex_;  // guards library_ and opened_
    Library library_;
    std::vector<TrackSummary> opened_;

    mutable std::mutex scanMutex_;  // guards the members below
    ScanStatus status_;
    bool scanAgain_ = false;
    std::thread scanner_;
    std::atomic<bool> stopping_ = false, workStopped_ = false;

    FolderWatcher watcher_;  // last, so it stops first
};

// True if the host's audio engine can play this track now.
bool isPlayable(const TrackSummary& track);

// Leaves out tracks that cannot be played. "start" is moved to match.
std::vector<QueueItem> queueItems(const std::vector<TrackSummary>& tracks, std::size_t* start = nullptr);

}  // namespace lazy
