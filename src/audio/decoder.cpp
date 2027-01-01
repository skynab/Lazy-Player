#include "audio/decoder.h"

namespace lazy {

std::u8string lowerExtension(const std::filesystem::path& file) {
    auto ext = file.extension().u8string();
    for (auto& c : ext)
        if (c >= u8'A' && c <= u8'Z') c = static_cast<char8_t>(c + 32);
    return ext;
}

bool isBuiltIn(const std::filesystem::path& file) {
    const auto ext = lowerExtension(file);
    return ext == u8".mp3" || ext == u8".flac" || ext == u8".wav";
}

std::unique_ptr<Decoder> Decoder::open(const std::filesystem::path& file) {
    std::unique_ptr<Decoder> d(new Decoder);
    if (!isBuiltIn(file)) {
        d->media_ = MediaReader::open(file);
        return d->media_ ? std::move(d) : nullptr;
    }
    const auto config = ma_decoder_config_init(ma_format_f32, kChannels, 0);
#ifdef _WIN32
    // Wide characters, so names such as "Björk" and "坂本龍一" open correctly.
    const auto result = ma_decoder_init_file_w(file.c_str(), &config, &d->decoder_);
#else
    const auto result = ma_decoder_init_file(file.c_str(), &config, &d->decoder_);
#endif
    d->open_ = result == MA_SUCCESS;
    return d->open_ ? std::move(d) : nullptr;
}

Decoder::~Decoder() {
    if (open_) ma_decoder_uninit(&decoder_);
}

std::uint32_t Decoder::rate() const { return media_ ? media_->rate() : decoder_.outputSampleRate; }

bool Decoder::seek(double seconds) {
    if (media_) return media_->seek(seconds);
    return ma_decoder_seek_to_pcm_frame(&decoder_, static_cast<ma_uint64>(seconds * rate())) == MA_SUCCESS;
}

std::size_t Decoder::read(float* out, std::size_t frames) {
    if (media_) return media_->read(out, frames);
    ma_uint64 count = 0;
    ma_decoder_read_pcm_frames(&decoder_, out, frames, &count);
    return static_cast<std::size_t>(count);
}

}  // namespace lazy
