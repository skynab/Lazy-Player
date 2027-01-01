#include "server/catalog.h"

#include <chrono>
#include <exception>

#include "audio/player.h"
#include "core/tags.h"
#include "core/text.h"

namespace lazy {
namespace {

std::filesystem::path prepare(const std::filesystem::path& folder) {
    std::filesystem::create_directories(folder);
    return folder / "library.db";
}

}  // namespace

Catalog::Catalog(const std::filesystem::path& dataFolder)
    : database_(prepare(dataFolder)), library_(database_), watcher_([this] { startScan(); }) {}

Catalog::~Catalog() {
    watcher_.stop();  // it may be about to start a scan
    stopping_ = true;
    if (scanner_.joinable()) scanner_.join();
}

std::optional<std::int64_t> Catalog::openFile(const std::filesystem::path& file) {
    const auto tags = readTags(file);
    if (tags.status != FileStatus::Ok || !Player::canPlay(file)) return std::nullopt;
    TrackSummary track;
    track.title = tags.title.empty() ? toUtf8(file.stem()) : tags.title;
    track.artist = tags.artists.empty() ? "" : tags.artists.front();
    track.album = tags.album;
    track.path = toUtf8(file);
    track.durationMs = tags.durationMs;
    std::scoped_lock lock(mutex_);
    track.id = -static_cast<std::int64_t>(opened_.size()) - 1;
    opened_.push_back(track);
    return track.id;
}

std::vector<TrackSummary> Catalog::tracks(const std::vector<std::int64_t>& ids) const {
    std::scoped_lock lock(mutex_);
    std::vector<TrackSummary> out;
    for (const auto id : ids) {
        if (id > 0) {
            for (auto& track : library_.tracksById({id})) out.push_back(std::move(track));
        } else if (id < 0 && id >= -static_cast<std::int64_t>(opened_.size())) {
            out.push_back(opened_[static_cast<std::size_t>(-(id + 1))]);
        }
    }
    return out;
}

std::optional<TrackSummary> Catalog::track(std::int64_t id) const {
    auto found = tracks({id});
    return found.empty() ? std::nullopt : std::optional(std::move(found.front()));
}

void Catalog::recordPlay(std::int64_t track) {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    changeLists([&](Library& l) {
        l.recordPlay(track, std::chrono::duration_cast<std::chrono::seconds>(now).count());
        return 0;
    });
}

bool Catalog::addFolder(const std::filesystem::path& folder) {
    std::scoped_lock lock(mutex_);
    return library_.addFolder(folder);
}

bool Catalog::removeFolder(const std::string& folder) {
    std::scoped_lock scan(scanMutex_);
    if (status_.running) return false;
    std::scoped_lock lock(mutex_);
    library_.removeFolder(folder);
    watcher_.watch(library_.folders());
    ++status_.version;
    ++status_.lists;
    return true;
}

void Catalog::startScan() {
    std::scoped_lock lock(scanMutex_);
    if (status_.running) {
        scanAgain_ = true;
        return;
    }
    if (scanner_.joinable()) scanner_.join();
    status_.running = true;
    status_.done = status_.total = 0;
    scanner_ = std::thread([this] { scanLoop(); });
}

bool Catalog::startWork(Work work) {
    std::scoped_lock lock(scanMutex_);
    if (status_.running) return false;
    if (scanner_.joinable()) scanner_.join();
    status_.running = status_.changing = true;
    status_.done = status_.total = 0;
    workStopped_ = false;
    scanner_ = std::thread([this, work = std::move(work)] {
        try {
            Library library(database_);
            work(library, [this](int done, int total) {
                std::scoped_lock inner(scanMutex_);
                status_.done = done, status_.total = total;
                return !stopping_ && !workStopped_;
            });
        } catch (const std::exception&) {
            // What was done is written down, and the scan finds out how things are now.
        }
        {
            std::scoped_lock inner(scanMutex_);
            status_.changing = false;
            status_.done = status_.total = 0;
        }
        scanLoop();
    });
    return true;
}

void Catalog::stopWork() { workStopped_ = true; }

void Catalog::finishWork() {
    stopWork();
    while (status().changing) std::this_thread::sleep_for(std::chrono::milliseconds(10));
}

void Catalog::scanLoop() {
    while (true) {
        std::string problem;
        try {
            Library library(database_);  // its own connection, so browsing continues meanwhile
            const auto result = library.scan([this](int done, int total) {
                std::scoped_lock lock(scanMutex_);
                if (total) status_.done = done, status_.total = total;
                return !stopping_;
            });
            for (const auto& folder : result.offlineFolders) problem += "Not connected: " + folder + ". ";
            for (const auto& folder : result.unreadableFolders) problem += "Could not read: " + folder + ". ";
        } catch (const std::exception& e) {
            problem = std::string("The scan stopped: ") + e.what();
        }
        // Every time, because a drive may have been plugged in since the last one.
        watcher_.watch(read([](const Library& l) { return l.folders(); }));
        std::scoped_lock lock(scanMutex_);
        status_.problem = problem;
        ++status_.version;
        ++status_.lists;
        status_.done = status_.total = 0;
        if (!scanAgain_ || stopping_) {
            status_.running = false;
            return;
        }
        scanAgain_ = false;
    }
}

ScanStatus Catalog::status() const {
    std::scoped_lock lock(scanMutex_);
    return status_;
}

bool isPlayable(const TrackSummary& track) {
    return track.available && Player::canPlay(fromUtf8(track.path));
}

std::vector<QueueItem> queueItems(const std::vector<TrackSummary>& tracks, std::size_t* start) {
    std::vector<QueueItem> items;
    std::size_t newStart = 0;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        if (start && i == *start) newStart = items.size();
        if (!isPlayable(tracks[i])) continue;
        QueueItem item;
        item.track = tracks[i].id;
        item.path = fromUtf8(tracks[i].path);
        item.duration = static_cast<double>(tracks[i].durationMs) / 1000;
        items.push_back(std::move(item));
    }
    if (start) *start = newStart < items.size() ? newStart : 0;
    return items;
}

}  // namespace lazy
