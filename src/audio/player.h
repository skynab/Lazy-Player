#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "audio/queue.h"

namespace lazy {

struct PlayerState {
    bool available = false;  // false when there is no usable audio output
    bool playing = false;
    double position = 0;     // seconds
    double duration = 0;     // seconds
    float volume = 1;
    bool shuffle = false;
    Repeat repeat = Repeat::Off;
    std::uint64_t key = 0;   // the current queue item, or 0
    std::int64_t track = 0;  // and its track
    std::uint64_t queueVersion = 0;  // changes whenever the queue's contents or order do
    std::int64_t failedTrack = 0;    // the last track that could not be played, or 0
    std::uint64_t failures = 0;      // how many could not be played so far
};

// Plays a queue through this computer's speakers, with no gap between tracks.
// All methods are thread-safe.
//
// A worker thread decodes tracks one after another into a single stream, about half a
// second ahead of what is heard. The audio device reads from that stream.
class Player {
public:
    // Without a device, sound is only produced by render(). For tests.
    struct NoDevice {
        std::uint32_t sampleRate = 48000;
    };
    Player();
    explicit Player(NoDevice);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    // True for the file types this player can decode.
    static bool canPlay(const std::filesystem::path& file);

    void setQueue(std::vector<QueueItem> items, std::size_t start, bool play, double position = 0);
    void append(std::vector<QueueItem> items);
    void insertNext(std::vector<QueueItem> items);
    bool remove(std::uint64_t key);
    bool move(std::uint64_t key, std::size_t to);
    bool jump(std::uint64_t key);  // and play
    void clear();
    // For a file that was moved, or replaced by another copy. What plays now is not disturbed.
    void relocate(std::int64_t track, std::int64_t now, const std::filesystem::path& path);
    std::vector<QueueItem> queue() const;

    // While on, and while nothing plays, no file is kept open, so that files can be moved or
    // changed. Returns once they are closed. The place in the song is kept.
    void releaseFiles(bool on);

    bool play();
    void pause();
    void next();
    void previous();  // restarts the track if it has played for more than 3 seconds
    bool seek(double seconds);
    void setVolume(float volume);  // 0 to 1, clamped
    void setShuffle(bool on);
    void setRepeat(Repeat repeat);
    PlayerState state() const;

    // Asks "levelOf" how loud to play each track as it is opened; 1 leaves it as it is. It is
    // called on another thread. After this returns, the previous function is not called again.
    void setLevels(std::function<float(std::int64_t track)> levelOf);
    void updateLevels();  // asks again for what is playing now

    // The tracks that have been heard for long enough since the last call.
    std::vector<std::int64_t> takePlayed();

    // Returns interleaved stereo samples. Shorter than asked if playback stops.
    std::vector<float> render(std::size_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
