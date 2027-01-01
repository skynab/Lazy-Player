#include "server/levelling.h"

#include <algorithm>
#include <chrono>
#include <exception>

#ifdef _WIN32
#include <windows.h>
#endif

#include "audio/loudness.h"
#include "audio/player.h"
#include "core/text.h"
#include "server/catalog.h"

namespace lazy {
namespace {

constexpr const char* kSetting = "levelling";

// Measuring gives way to other work. Only the measuring: a slow thread that holds the
// library would make everyone else wait for it.
struct GiveWay {
#ifdef _WIN32
    GiveWay() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL); }
    ~GiveWay() { SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL); }
#else
    GiveWay() {}
#endif
};

// The track playing now and the next few.
std::vector<std::int64_t> upcoming(const Player& player) {
    const auto key = player.state().key;
    const auto queue = player.queue();
    std::vector<std::int64_t> out;
    for (auto it = std::ranges::find(queue, key, &QueueItem::key); it != queue.end() && out.size() < 5; ++it)
        out.push_back(it->track);
    return out;
}

}  // namespace

Levelling::Levelling(Catalog& catalog, Player& player) : catalog_(catalog), player_(player) {
    const auto saved = catalog_.read([](const Library& l) { return l.setting(kSetting); });
    mode_ = saved == "songs" ? Mode::Songs : saved == "albums" ? Mode::Albums : Mode::Off;
    player_.setLevels([this](std::int64_t track) { return level(track); });
    thread_ = std::thread([this] { run(); });
}

Levelling::~Levelling() {
    player_.setLevels({});
    {
        std::scoped_lock lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void Levelling::setMode(Mode mode) {
    {
        std::scoped_lock lock(mutex_);
        mode_ = mode;
    }
    catalog_.change([&](Library& l) {
        l.saveSetting(kSetting, mode == Mode::Songs ? "songs" : mode == Mode::Albums ? "albums" : "off");
    });
    wake_.notify_all();
    player_.updateLevels();
}

float Levelling::level(std::int64_t track) const {
    const Mode mode = mode_;
    if (mode == Mode::Off) return 1;
    const auto stored = catalog_.read(
        [&](const Library& l) { return mode == Mode::Albums ? l.albumLoudness(track) : l.trackLoudness(track); });
    return stored ? levelFor({stored->lufs, stored->peak}) : 1;
}

void Levelling::run() {
    while (!stopping_) {
        std::optional<Unmeasured> next;
        if (mode_ != Mode::Off && !catalog_.status().changing) {  // a file that is read cannot be moved
            try {
                const auto first = upcoming(player_);
                next = catalog_.read([&](const Library& l) {
                    left_ = l.unmeasured();
                    return l.nextUnmeasured(first);
                });
                if (next) {
                    const auto loudness = [&] {
                        const GiveWay slower;
                        return measureLoudness(fromUtf8(next->path), stopping_);
                    }();
                    if (stopping_) return;
                    catalog_.change([&](Library& l) {
                        l.saveLoudness(*next, loudness ? std::optional(StoredLoudness{loudness->lufs, loudness->peak})
                                                       : std::nullopt);
                    });
                    // Just turned on: the song playing now should not have to wait for the next one.
                    if (next->track == player_.state().track) player_.updateLevels();
                }
            } catch (const std::exception&) {
                next.reset();  // the library is busy; try again after a pause
            }
        }
        if (next) continue;
        // Nothing to do. New music is noticed by looking again now and then.
        std::unique_lock lock(mutex_);
        const auto before = mode_.load();
        wake_.wait_for(lock, std::chrono::seconds(15), [&] { return stopping_ || mode_ != before; });
    }
}

}  // namespace lazy
