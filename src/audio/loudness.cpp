#include "audio/loudness.h"

#include <ebur128.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "audio/decoder.h"

namespace lazy {

std::optional<Loudness> measureLoudness(const std::filesystem::path& file, const std::atomic<bool>& stop) {
    const auto decoder = Decoder::open(file);
    if (!decoder) return std::nullopt;
    struct Free {
        void operator()(ebur128_state* s) const { ebur128_destroy(&s); }
    };
    const std::unique_ptr<ebur128_state, Free> state(
        ebur128_init(kChannels, decoder->rate(), EBUR128_MODE_I | EBUR128_MODE_SAMPLE_PEAK));
    if (!state) return std::nullopt;
    constexpr std::size_t kFrames = 8192;
    std::vector<float> buffer(kFrames * kChannels);
    while (const auto frames = decoder->read(buffer.data(), kFrames)) {
        if (stop || ebur128_add_frames_float(state.get(), buffer.data(), frames) != EBUR128_SUCCESS) return std::nullopt;
    }
    Loudness out;
    if (ebur128_loudness_global(state.get(), &out.lufs) != EBUR128_SUCCESS || !std::isfinite(out.lufs)) return std::nullopt;
    for (unsigned channel = 0; channel < kChannels; ++channel) {
        double peak = 0;
        ebur128_sample_peak(state.get(), channel, &peak);
        out.peak = std::max(out.peak, peak);
    }
    return out;
}

float levelFor(const Loudness& loudness) {
    constexpr double kTarget = -18;  // the level that ReplayGain 2 uses
    const double level = std::pow(10, std::clamp(kTarget - loudness.lufs, -24.0, 12.0) / 20);
    return static_cast<float>(loudness.peak > 0 ? std::min(level, std::max(1 / loudness.peak, 0.05)) : level);
}

}  // namespace lazy
