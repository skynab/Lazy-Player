#pragma once
// For use inside the audio library only.
#include <miniaudio.h>

#include <cstdint>
#include <filesystem>
#include <memory>

#include "audio/media.h"

namespace lazy {

inline constexpr std::size_t kChannels = 2;

std::u8string lowerExtension(const std::filesystem::path& file);

// The formats miniaudio reads: MP3, FLAC and WAV.
bool isBuiltIn(const std::filesystem::path& file);

// An open file, decoded to stereo floats at the file's own sample rate.
class Decoder {
public:
    static std::unique_ptr<Decoder> open(const std::filesystem::path& file);
    ~Decoder();
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    std::uint32_t rate() const;
    bool seek(double seconds);
    std::size_t read(float* out, std::size_t frames);  // 0 only at the end

private:
    Decoder() = default;
    ma_decoder decoder_{};
    bool open_ = false;
    std::unique_ptr<MediaReader> media_;  // used instead for other formats
};

}  // namespace lazy
