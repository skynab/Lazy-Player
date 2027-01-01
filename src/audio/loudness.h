#pragma once
#include <atomic>
#include <filesystem>
#include <optional>

namespace lazy {

struct Loudness {
    double lufs = 0;  // how loud it sounds on average, by the broadcasting standard EBU R 128
    double peak = 0;  // the largest sample; 1 is full scale
};

// Reads the whole file, which takes a second or so. Returns nothing if the file cannot be
// read or is silent, or if "stop" becomes true.
std::optional<Loudness> measureLoudness(const std::filesystem::path& file, const std::atomic<bool>& stop);

// What to multiply the sound by, so that it plays at a common loudness without distorting.
float levelFor(const Loudness& loudness);

}  // namespace lazy
