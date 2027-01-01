#include "server/watcher.h"

#include <chrono>
#include <condition_variable>
#include <efsw/efsw.hpp>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include "core/tags.h"
#include "core/text.h"

namespace lazy {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kQuiet = std::chrono::seconds(3);
constexpr auto kLongest = std::chrono::minutes(1);

// Other programs may write files of their own in a music folder, which is no reason to scan.
bool matters(const std::filesystem::path& path, efsw::Action action) {
    const auto ext = matchKey(toUtf8(path.extension()));
    if (isMusicFile(path) || ext == ".jpg" || ext == ".jpeg" || ext == ".png") return true;
    // A folder that has gone cannot be asked what it was. "Modified" on a folder is just noise.
    std::error_code error;
    if (action == efsw::Actions::Modified) return false;
    return !std::filesystem::exists(path, error) ? ext.empty() || ext.find(' ') != std::string::npos
                                                 : std::filesystem::is_directory(path, error);
}

}  // namespace

struct FolderWatcher::Impl : efsw::FileWatchListener {
    std::function<void()> changed;
    std::mutex mutex;
    std::condition_variable wake;
    std::optional<Clock::time_point> first, last;  // of the changes not yet reported
    bool stopping = false;
    std::thread thread;

    std::mutex watchMutex;  // guards the members below
    std::unique_ptr<efsw::FileWatcher> watcher;
    std::map<std::string, efsw::WatchID> watched;

    void handleFileAction(efsw::WatchID, const std::string& folder, const std::string& name, efsw::Action action,
                          const std::string&) override {
        if (matters(fromUtf8(folder) / fromUtf8(name), action)) noteChange();
    }
    // Too much happened at once for the system to list it all.
    void handleMissedFileActions(efsw::WatchID, const std::string&) override { noteChange(); }

    void noteChange() {
        std::scoped_lock lock(mutex);
        last = Clock::now();
        if (!first) first = last;
        wake.notify_all();
    }

    void run() {
        std::unique_lock lock(mutex);
        while (!stopping) {
            if (!first) {
                wake.wait(lock);
                continue;
            }
            const auto due = std::min(*last + kQuiet, *first + kLongest);
            if (Clock::now() < due) {
                wake.wait_until(lock, due);
                continue;
            }
            first.reset();
            last.reset();
            lock.unlock();
            changed();
            lock.lock();
        }
    }
};

FolderWatcher::FolderWatcher(std::function<void()> changed) : impl_(std::make_unique<Impl>()) {
    impl_->changed = std::move(changed);
    impl_->thread = std::thread([i = impl_.get()] { i->run(); });
}

FolderWatcher::~FolderWatcher() { stop(); }

void FolderWatcher::stop() {
    {
        std::scoped_lock lock(impl_->mutex);
        impl_->stopping = true;
    }
    impl_->wake.notify_all();
    if (impl_->thread.joinable()) impl_->thread.join();
    std::scoped_lock lock(impl_->watchMutex);
    impl_->watcher.reset();
    impl_->watched.clear();
}

void FolderWatcher::watch(const std::vector<std::string>& folders) {
    {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->stopping) return;
    }
    std::scoped_lock lock(impl_->watchMutex);
    std::map<std::string, efsw::WatchID> keep;
    for (const auto& folder : folders) {
        std::error_code error;
        if (!std::filesystem::is_directory(fromUtf8(folder), error)) continue;
        if (const auto it = impl_->watched.find(folder); it != impl_->watched.end()) {
            keep.insert(*it);
            continue;
        }
        if (!impl_->watcher) {
            impl_->watcher = std::make_unique<efsw::FileWatcher>();
            impl_->watcher->watch();
        }
        if (const auto id = impl_->watcher->addWatch(folder, impl_.get(), true); id > 0) keep[folder] = id;
    }
    for (const auto& [folder, id] : impl_->watched)
        if (!keep.contains(folder)) impl_->watcher->removeWatch(id);
    impl_->watched = std::move(keep);
}

}  // namespace lazy
