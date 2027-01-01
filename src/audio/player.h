#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace lazy {

struct PlayerState {
    bool available = false;  // false when there is no usable audio output
    bool loaded = false;
    bool playing = false;
    double position = 0;  // seconds
    double duration = 0;  // seconds
    float volume = 1;
};

// Plays one file through this computer's speakers. All methods are thread-safe.
class Player {
public:
    enum class Output { Speakers, None };  // None renders only through render(), for tests

    explicit Player(Output output = Output::Speakers);
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    bool load(const std::filesystem::path& file);
    bool play();
    void pause();
    bool seek(double seconds);
    void setVolume(float volume);  // clamped to 0..1
    PlayerState state() const;

    // Only for Output::None: produces interleaved stereo samples at 48 kHz.
    std::vector<float> render(std::uint64_t frames);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
