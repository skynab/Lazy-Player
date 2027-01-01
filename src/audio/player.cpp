#include "audio/player.h"

#include <miniaudio.h>

#include <algorithm>
#include <cmath>
#include <mutex>

namespace lazy {

struct Player::Impl {
    mutable std::mutex mutex;
    ma_engine engine{};
    ma_sound sound{};
    bool engineReady = false;
    bool soundReady = false;
    ma_uint32 sampleRate = 0;
    ma_uint64 length = 0;  // frames, at the file's own sample rate

    void unload() {
        if (soundReady) ma_sound_uninit(&sound);
        soundReady = false;
    }
};

Player::Player(Output output) : impl_(std::make_unique<Impl>()) {
    ma_engine_config config = ma_engine_config_init();
    if (output == Output::None) {
        config.noDevice = MA_TRUE;
        config.channels = 2;
        config.sampleRate = 48000;
    }
    impl_->engineReady = ma_engine_init(&config, &impl_->engine) == MA_SUCCESS;
}

Player::~Player() {
    impl_->unload();
    if (impl_->engineReady) ma_engine_uninit(&impl_->engine);
}

bool Player::load(const std::filesystem::path& file) {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->engineReady) return false;
    impl_->unload();

    const ma_uint32 flags =
        MA_SOUND_FLAG_STREAM | MA_SOUND_FLAG_NO_PITCH | MA_SOUND_FLAG_NO_SPATIALIZATION;
#ifdef _WIN32
    // Wide characters, so names such as "Björk" and "坂本龍一" open correctly.
    const ma_result result = ma_sound_init_from_file_w(
        &impl_->engine, file.c_str(), flags, nullptr, nullptr, &impl_->sound);
#else
    const ma_result result = ma_sound_init_from_file(
        &impl_->engine, file.c_str(), flags, nullptr, nullptr, &impl_->sound);
#endif
    if (result != MA_SUCCESS) return false;
    impl_->soundReady = true;
    ma_sound_get_data_format(&impl_->sound, nullptr, nullptr, &impl_->sampleRate, nullptr, 0);
    if (ma_sound_get_length_in_pcm_frames(&impl_->sound, &impl_->length) != MA_SUCCESS)
        impl_->length = 0;
    return true;
}

bool Player::play() {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->soundReady) return false;
    if (ma_sound_at_end(&impl_->sound)) ma_sound_seek_to_pcm_frame(&impl_->sound, 0);
    return ma_sound_start(&impl_->sound) == MA_SUCCESS;
}

void Player::pause() {
    std::scoped_lock lock(impl_->mutex);
    if (impl_->soundReady) ma_sound_stop(&impl_->sound);
}

bool Player::seek(double seconds) {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->soundReady || !std::isfinite(seconds)) return false;
    const double end = static_cast<double>(impl_->length);
    const double frame = std::clamp(seconds * impl_->sampleRate, 0.0, end);
    return ma_sound_seek_to_pcm_frame(&impl_->sound, static_cast<ma_uint64>(frame)) == MA_SUCCESS;
}

void Player::setVolume(float volume) {
    std::scoped_lock lock(impl_->mutex);
    if (impl_->engineReady && std::isfinite(volume))
        ma_engine_set_volume(&impl_->engine, std::clamp(volume, 0.0f, 1.0f));
}

PlayerState Player::state() const {
    std::scoped_lock lock(impl_->mutex);
    PlayerState s;
    s.available = impl_->engineReady;
    if (impl_->engineReady) s.volume = ma_engine_get_volume(&impl_->engine);
    if (!impl_->soundReady) return s;
    s.loaded = true;
    s.playing = ma_sound_is_playing(&impl_->sound) && !ma_sound_at_end(&impl_->sound);
    ma_uint64 cursor = 0;
    ma_sound_get_cursor_in_pcm_frames(&impl_->sound, &cursor);
    if (impl_->sampleRate > 0) {
        s.position = static_cast<double>(cursor) / impl_->sampleRate;
        s.duration = static_cast<double>(impl_->length) / impl_->sampleRate;
    }
    return s;
}

std::vector<float> Player::render(std::uint64_t frames) {
    std::vector<float> samples(static_cast<std::size_t>(frames * 2));
    if (impl_->engineReady)
        ma_engine_read_pcm_frames(&impl_->engine, samples.data(), frames, nullptr);
    return samples;
}

}  // namespace lazy
