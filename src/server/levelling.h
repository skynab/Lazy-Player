#pragma once
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace lazy {

class Catalog;
class Player;

// Makes loud and quiet music play at a similar level. Each track is measured once, in the
// background, and only while this is turned on. The files are not changed.
class Levelling {
public:
    // Songs: every song at the same level. Albums: every album at the same level, which
    // keeps the quiet and loud songs inside an album as they were meant to be.
    enum class Mode { Off, Songs, Albums };

    Levelling(Catalog& catalog, Player& player);
    ~Levelling();
    Levelling(const Levelling&) = delete;
    Levelling& operator=(const Levelling&) = delete;

    Mode mode() const { return mode_; }
    void setMode(Mode mode);
    int left() const { return left_; }  // tracks still to measure, while turned on
    float level(std::int64_t track) const;  // 1 if off, or if the track is not measured yet

private:
    void run();

    Catalog& catalog_;
    Player& player_;
    std::atomic<Mode> mode_ = Mode::Off;
    std::atomic<int> left_ = 0;
    std::atomic<bool> stopping_ = false;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::thread thread_;
};

}  // namespace lazy
