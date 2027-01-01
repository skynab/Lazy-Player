#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace lazy {

// Reads the formats that miniaudio does not: AAC and Apple Lossless (M4A), Ogg Vorbis,
// Opus, WMA and AIFF. This is the only part of the program that uses FFmpeg.
class MediaReader {
public:
    static std::unique_ptr<MediaReader> open(const std::filesystem::path& file);  // nullptr if it cannot
    ~MediaReader();
    MediaReader(const MediaReader&) = delete;
    MediaReader& operator=(const MediaReader&) = delete;

    std::uint32_t rate() const;
    bool seek(double seconds);
    // Interleaved stereo. Returns the number of frames, which is 0 only at the end.
    std::size_t read(float* out, std::size_t frames);

private:
    MediaReader();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// What is inside the file, such as "aac", "alac", "vorbis", "opus" or "wmav2"; "" if unknown.
std::string mediaCodec(const std::filesystem::path& file);

// Makes a FLAC copy, which every current browser can play. Returns false if that fails or
// "stop" becomes true; "to" may then hold an unfinished file.
bool convertToFlac(const std::filesystem::path& from, const std::filesystem::path& to, const std::atomic<bool>& stop);

}  // namespace lazy
