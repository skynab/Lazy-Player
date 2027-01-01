#include "server/converted.h"

#include <algorithm>
#include <cstdio>
#include <vector>

#include "audio/media.h"
#include "core/text.h"

namespace lazy {
namespace fs = std::filesystem;
namespace {

constexpr std::size_t kAtOnce = 2;  // leaves processor time for playing music

// Changes when the file does. FNV-1a: this only has to tell one person's files apart.
std::string nameFor(const fs::path& track, std::uintmax_t size, fs::file_time_type time) {
    std::uint64_t hash = 14695981039346656037u;
    for (const char c : toUtf8(track) + "|" + std::to_string(size) + "|" + 
                            std::to_string(static_cast<std::int64_t>(time.time_since_epoch().count()))) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211u;
    }
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(text) + ".flac";
}

}  // namespace

ConvertedFiles::ConvertedFiles(fs::path folder, std::uintmax_t limit) : folder_(std::move(folder)), limit_(limit) {
    // Unfinished copies from a run that ended suddenly.
    std::error_code error;
    for (fs::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
        std::error_code ignored;
        if (it->path().extension() == ".part") fs::remove(it->path(), ignored);
    }
}

fs::path ConvertedFiles::get(const fs::path& track) {
    std::error_code error;
    const auto size = fs::file_size(track, error);
    if (error) return {};
    const auto time = fs::last_write_time(track, error);
    if (error) return {};
    const auto name = nameFor(track, size, time);
    const auto file = folder_ / name;

    std::unique_lock lock(mutex_);
    changed_.wait(lock, [&] { return stopping_ || (!running_.contains(name) && running_.size() < kAtOnce); });
    if (stopping_) return {};
    if (fs::is_regular_file(file, error)) {
        fs::last_write_time(file, fs::file_time_type::clock::now(), error);  // recently used
        return file;
    }
    running_.insert(name);
    lock.unlock();

    auto part = file;
    part += ".part";
    fs::create_directories(folder_, error);
    bool ok = convertToFlac(track, part, stopping_);
    if (ok) {
        fs::rename(part, file, error);
        ok = !error;
    }
    if (!ok) fs::remove(part, error);

    lock.lock();
    running_.erase(name);
    if (ok) prune(file);
    lock.unlock();
    changed_.notify_all();
    return ok ? file : fs::path();
}

void ConvertedFiles::stop() {
    {
        std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
}

// Deletes the copies used longest ago. One that is being sent now may not be deletable; it
// goes another time.
void ConvertedFiles::prune(const fs::path& keep) {
    struct Item {
        fs::path path;
        std::uintmax_t size;
        fs::file_time_type time;
    };
    std::vector<Item> items;
    std::uintmax_t total = 0;
    std::error_code error;
    for (fs::directory_iterator it(folder_, error), end; !error && it != end; it.increment(error)) {
        std::error_code itemError;
        if (it->path().extension() != ".flac") continue;
        const auto size = it->file_size(itemError);
        if (itemError) continue;
        total += size;
        items.push_back({it->path(), size, it->last_write_time(itemError)});
    }
    std::ranges::sort(items, {}, &Item::time);
    for (const auto& item : items) {
        if (total <= limit_) return;
        if (item.path != keep && fs::remove(item.path, error)) total -= item.size;
    }
}

}  // namespace lazy
