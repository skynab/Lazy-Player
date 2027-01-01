#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>

namespace lazy {

// FLAC copies of tracks that a browser cannot play itself, such as WMA. They are kept for
// a while, because a browser asks for the same track several times while playing it.
class ConvertedFiles {
public:
    explicit ConvertedFiles(std::filesystem::path folder, std::uintmax_t limit = 2'000'000'000);

    // Makes the copy if there is none yet, which takes a second or so. "" if that fails.
    std::filesystem::path get(const std::filesystem::path& track);
    void stop();  // ends conversions that are running; later calls fail

private:
    void prune(const std::filesystem::path& keep);

    std::filesystem::path folder_;
    std::uintmax_t limit_;
    std::mutex mutex_;
    std::condition_variable changed_;
    std::set<std::string> running_;  // names being made now
    std::atomic<bool> stopping_ = false;
};

}  // namespace lazy
