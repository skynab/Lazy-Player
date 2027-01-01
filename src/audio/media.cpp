#include "audio/media.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cmath>
#include <vector>

namespace lazy {
namespace {

struct Free {
    void operator()(AVFormatContext* p) const { avformat_close_input(&p); }
    void operator()(AVCodecContext* p) const { avcodec_free_context(&p); }
    void operator()(AVPacket* p) const { av_packet_free(&p); }
    void operator()(AVFrame* p) const { av_frame_free(&p); }
    void operator()(SwrContext* p) const { swr_free(&p); }
};
template <typename T>
using Owned = std::unique_ptr<T, Free>;

// "file:" stops FFmpeg from reading anything else into the name. It expects UTF-8 on every system.
std::string nameOf(const std::filesystem::path& file) {
    const auto text = file.u8string();
    return "file:" + std::string(text.begin(), text.end());
}

// The first audio stream of a file, as decoded pieces of sound.
class Source {
public:
    bool open(const std::filesystem::path& file) {
        static const bool quiet = (av_log_set_level(AV_LOG_QUIET), true);
        (void)quiet;
        AVFormatContext* raw = nullptr;
        if (avformat_open_input(&raw, nameOf(file).c_str(), nullptr, nullptr) < 0) return false;
        format_.reset(raw);
        if (avformat_find_stream_info(raw, nullptr) < 0) return false;
        const AVCodec* codec = nullptr;
        const int index = av_find_best_stream(raw, AVMEDIA_TYPE_AUDIO, -1, -1, &codec, 0);
        if (index < 0 || !codec) return false;
        for (unsigned i = 0; i < raw->nb_streams; ++i)
            if (static_cast<int>(i) != index) raw->streams[i]->discard = AVDISCARD_ALL;  // such as a cover
        stream_ = raw->streams[index];
        decoder_.reset(avcodec_alloc_context3(codec));
        packet_.reset(av_packet_alloc());
        if (!decoder_ || !packet_ || avcodec_parameters_to_context(decoder_.get(), stream_->codecpar) < 0) return false;
        decoder_->pkt_timebase = stream_->time_base;  // needed to remove the silence that encoders add
        return avcodec_open2(decoder_.get(), codec, nullptr) >= 0 && decoder_->sample_rate > 0;
    }

    int rate() const { return decoder_->sample_rate; }
    int channels() const { return decoder_->ch_layout.nb_channels; }
    int bits() const { return std::max(stream_->codecpar->bits_per_raw_sample, 0); }
    const char* codec() const { return avcodec_get_name(stream_->codecpar->codec_id); }

    // Returns false at the end.
    bool next(AVFrame* frame) {
        int problems = 0;
        while (problems < 200) {  // damaged parts are skipped, up to a limit
            av_frame_unref(frame);
            const int got = avcodec_receive_frame(decoder_.get(), frame);
            if (got >= 0) {
                if (frame->nb_samples > 0) return true;
                continue;
            }
            if (got == AVERROR_EOF) return false;
            if (got != AVERROR(EAGAIN)) {
                ++problems;
                continue;
            }
            if (ended_) return false;
            const int read = av_read_frame(format_.get(), packet_.get());
            if (read < 0) {
                ended_ = true;
                avcodec_send_packet(decoder_.get(), nullptr);  // asks for what is still inside
                continue;
            }
            if (packet_->stream_index == stream_->index && avcodec_send_packet(decoder_.get(), packet_.get()) < 0)
                ++problems;
            av_packet_unref(packet_.get());
        }
        return false;
    }

    // The time of a piece in seconds, or a negative number if unknown.
    double time(const AVFrame* frame) const {
        if (frame->best_effort_timestamp == AV_NOPTS_VALUE) return -1;
        return std::max(0.0, static_cast<double>(frame->best_effort_timestamp - begin()) * av_q2d(stream_->time_base));
    }

    bool seek(double seconds) {
        const auto target = begin() + static_cast<std::int64_t>(seconds / av_q2d(stream_->time_base));
        if (av_seek_frame(format_.get(), stream_->index, target, AVSEEK_FLAG_BACKWARD) < 0) return false;
        avcodec_flush_buffers(decoder_.get());
        ended_ = false;
        return true;
    }

private:
    std::int64_t begin() const { return stream_->start_time == AV_NOPTS_VALUE ? 0 : stream_->start_time; }

    Owned<AVFormatContext> format_;
    Owned<AVCodecContext> decoder_;
    Owned<AVPacket> packet_;
    AVStream* stream_ = nullptr;
    bool ended_ = false;
};

// Turns whatever the decoder gives into one fixed kind of interleaved sound.
class Shaper {
public:
    Shaper(AVSampleFormat format, int channels, int rate) : format_(format), rate_(rate) {
        av_channel_layout_default(&layout_, channels);
    }
    ~Shaper() {
        av_channel_layout_uninit(&layout_);
        av_channel_layout_uninit(&inLayout_);
    }
    Shaper(const Shaper&) = delete;
    Shaper& operator=(const Shaper&) = delete;

    void reset() { swr_.reset(); }

    // Adds the sound to "out". With no frame, adds what is still inside the converter.
    bool add(const AVFrame* frame, std::vector<std::uint8_t>& out) {
        if (!frame && !swr_) return true;
        if (frame && (!swr_ || frame->format != inFormat_ || frame->sample_rate != inRate_ ||
                      av_channel_layout_compare(&frame->ch_layout, &inLayout_) != 0)) {
            if (swr_ && !add(nullptr, out)) return false;
            SwrContext* raw = nullptr;
            const int made = swr_alloc_set_opts2(&raw, &layout_, format_, rate_, &frame->ch_layout,
                                                 static_cast<AVSampleFormat>(frame->format), frame->sample_rate, 0, nullptr);
            swr_.reset(raw);
            if (made < 0) return false;
            if (format_ == AV_SAMPLE_FMT_S16) av_opt_set_int(raw, "dither_method", SWR_DITHER_TRIANGULAR, 0);
            // FFmpeg would make one channel quieter when it spreads it over two speakers.
            constexpr double same[] = {1, 1};
            if (frame->ch_layout.nb_channels == 1 && layout_.nb_channels == 2 && swr_set_matrix(raw, same, 1) < 0) {
                swr_.reset();
                return false;
            }
            if (swr_init(raw) < 0 || av_channel_layout_copy(&inLayout_, &frame->ch_layout) < 0) {
                swr_.reset();
                return false;
            }
            inFormat_ = frame->format;
            inRate_ = frame->sample_rate;
        }
        const int room = swr_get_out_samples(swr_.get(), frame ? frame->nb_samples : 0);
        if (room <= 0) return room == 0;
        const auto size = frameSize();
        const auto start = out.size();
        out.resize(start + static_cast<std::size_t>(room) * size);
        std::uint8_t* to = out.data() + start;
        const int count = swr_convert(swr_.get(), &to, room, frame ? frame->extended_data : nullptr,
                                      frame ? frame->nb_samples : 0);
        out.resize(start + static_cast<std::size_t>(std::max(count, 0)) * size);
        return count >= 0;
    }
    std::size_t frameSize() const {
        return static_cast<std::size_t>(av_get_bytes_per_sample(format_) * layout_.nb_channels);
    }
    const AVChannelLayout& layout() const { return layout_; }

private:
    AVSampleFormat format_;
    int rate_;
    AVChannelLayout layout_{}, inLayout_{};
    int inFormat_ = -1, inRate_ = 0;
    Owned<SwrContext> swr_;
};

}  // namespace

struct MediaReader::Impl {
    Source source;
    std::unique_ptr<Shaper> shaper;
    Owned<AVFrame> frame{av_frame_alloc()};
    std::vector<std::uint8_t> sound;  // decoded and not yet read
    std::size_t at = 0;               // in bytes
    double skipTo = -1;               // after seeking: drop everything before this time
    bool ended = false;
};

MediaReader::MediaReader() : impl_(std::make_unique<Impl>()) {}
MediaReader::~MediaReader() = default;

std::unique_ptr<MediaReader> MediaReader::open(const std::filesystem::path& file) {
    std::unique_ptr<MediaReader> reader(new MediaReader);
    auto& i = *reader->impl_;
    if (!i.frame || !i.source.open(file)) return nullptr;
    i.shaper = std::make_unique<Shaper>(AV_SAMPLE_FMT_FLT, 2, i.source.rate());
    return reader;
}

std::uint32_t MediaReader::rate() const { return static_cast<std::uint32_t>(impl_->source.rate()); }

bool MediaReader::seek(double seconds) {
    auto& i = *impl_;
    // Some formats need a moment of earlier sound before they decode correctly.
    if (!i.source.seek(std::max(0.0, seconds - 0.1))) return false;
    i.shaper->reset();
    i.sound.clear();
    i.at = 0;
    i.skipTo = seconds;
    i.ended = false;
    return true;
}

std::size_t MediaReader::read(float* out, std::size_t frames) {
    auto& i = *impl_;
    const auto size = i.shaper->frameSize();
    while (i.at == i.sound.size() && !i.ended) {
        i.sound.clear();
        i.at = 0;
        if (!i.source.next(i.frame.get())) {
            i.ended = true;
            i.shaper->add(nullptr, i.sound);
            break;
        }
        const double time = i.skipTo >= 0 ? i.source.time(i.frame.get()) : -1;
        if (!i.shaper->add(i.frame.get(), i.sound)) {
            i.ended = true;
            break;
        }
        if (i.skipTo < 0) continue;
        const auto early = time < 0 ? 0 : std::llround((i.skipTo - time) * i.source.rate());
        const auto have = i.sound.size() / size;
        i.at = std::min(have, static_cast<std::size_t>(std::max(0ll, static_cast<long long>(early)))) * size;
        if (i.at < i.sound.size()) i.skipTo = -1;
    }
    const auto count = std::min(frames, (i.sound.size() - i.at) / size);
    std::copy_n(i.sound.data() + i.at, count * size, reinterpret_cast<std::uint8_t*>(out));
    i.at += count * size;
    return count;
}

std::string mediaCodec(const std::filesystem::path& file) {
    Source source;
    return source.open(file) ? source.codec() : "";
}

namespace {

// Writes one FLAC file. Everything returns false on failure.
class FlacWriter {
public:
    ~FlacWriter() {
        if (!format_) return;
        if (format_->pb) avio_closep(&format_->pb);
        avformat_free_context(format_);
    }

    bool open(const std::filesystem::path& file, const AVChannelLayout& layout, AVSampleFormat type, int rate) {
        const auto name = nameOf(file);
        const AVCodec* codec = avcodec_find_encoder(AV_CODEC_ID_FLAC);
        if (!codec || avformat_alloc_output_context2(&format_, nullptr, "flac", name.c_str()) < 0) return false;
        encoder_.reset(avcodec_alloc_context3(codec));
        packet_.reset(av_packet_alloc());
        frame_.reset(av_frame_alloc());
        AVStream* stream = avformat_new_stream(format_, nullptr);
        if (!encoder_ || !packet_ || !frame_ || !stream) return false;
        encoder_->sample_fmt = type;
        encoder_->sample_rate = rate;
        encoder_->time_base = {1, rate};
        encoder_->compression_level = 3;  // quick; the copy is temporary
        if (type == AV_SAMPLE_FMT_S32) encoder_->bits_per_raw_sample = 24;
        if (av_channel_layout_copy(&encoder_->ch_layout, &layout) < 0 ||
            avcodec_open2(encoder_.get(), codec, nullptr) < 0 ||
            avcodec_parameters_from_context(stream->codecpar, encoder_.get()) < 0)
            return false;
        stream->time_base = encoder_->time_base;
        return avio_open(&format_->pb, name.c_str(), AVIO_FLAG_WRITE) >= 0 &&
               avformat_write_header(format_, nullptr) >= 0;
    }

    std::size_t pieceFrames() const { return static_cast<std::size_t>(encoder_->frame_size); }

    bool write(const std::uint8_t* data, std::size_t frames, std::size_t bytes) {
        av_frame_unref(frame_.get());
        frame_->format = encoder_->sample_fmt;
        frame_->sample_rate = encoder_->sample_rate;
        frame_->nb_samples = static_cast<int>(frames);
        frame_->pts = written_;
        if (av_channel_layout_copy(&frame_->ch_layout, &encoder_->ch_layout) < 0 ||
            av_frame_get_buffer(frame_.get(), 0) < 0)
            return false;
        std::copy_n(data, bytes, frame_->data[0]);
        written_ += static_cast<std::int64_t>(frames);
        return avcodec_send_frame(encoder_.get(), frame_.get()) >= 0 && drain();
    }

    bool finish() {
        return avcodec_send_frame(encoder_.get(), nullptr) >= 0 && drain() && av_write_trailer(format_) >= 0 &&
               written_ > 0 && avio_closep(&format_->pb) >= 0;
    }

private:
    bool drain() {
        while (true) {
            const int got = avcodec_receive_packet(encoder_.get(), packet_.get());
            if (got == AVERROR(EAGAIN) || got == AVERROR_EOF) return true;
            if (got < 0) return false;
            av_packet_rescale_ts(packet_.get(), encoder_->time_base, format_->streams[0]->time_base);
            if (av_interleaved_write_frame(format_, packet_.get()) < 0) return false;
        }
    }

    AVFormatContext* format_ = nullptr;
    Owned<AVCodecContext> encoder_;
    Owned<AVPacket> packet_;
    Owned<AVFrame> frame_;
    std::int64_t written_ = 0;
};

}  // namespace

bool convertToFlac(const std::filesystem::path& from, const std::filesystem::path& to, const std::atomic<bool>& stop) {
    Source source;
    Owned<AVFrame> frame(av_frame_alloc());
    if (!frame || !source.open(from)) return false;
    // Keep the quality of 24-bit lossless files. Everything else fits in 16 bits.
    const auto type = source.bits() > 16 ? AV_SAMPLE_FMT_S32 : AV_SAMPLE_FMT_S16;
    Shaper shaper(type, std::clamp(source.channels(), 1, 2), source.rate());
    FlacWriter writer;
    if (!writer.open(to, shaper.layout(), type, source.rate())) return false;

    const auto piece = writer.pieceFrames(), size = shaper.frameSize();
    std::vector<std::uint8_t> sound;
    bool more = true;
    while (more) {
        if (stop) return false;
        more = source.next(frame.get());
        if (!shaper.add(more ? frame.get() : nullptr, sound)) return false;
        std::size_t at = 0;
        while (sound.size() - at >= piece * size || (!more && at < sound.size())) {
            const auto bytes = std::min(piece * size, sound.size() - at);
            if (!writer.write(sound.data() + at, bytes / size, bytes)) return false;
            at += bytes;
        }
        sound.erase(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(at));
    }
    return writer.finish();
}

}  // namespace lazy
