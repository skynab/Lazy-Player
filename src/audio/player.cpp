#include "audio/player.h"

#include <miniaudio.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "audio/media.h"

namespace lazy {
namespace {

constexpr std::size_t kChannels = 2;
constexpr std::size_t kChunk = 2048;  // frames decoded at a time
constexpr auto kIdleStop = std::chrono::seconds(3);

std::u8string extension(const std::filesystem::path& file) {
    auto ext = file.extension().u8string();
    for (auto& c : ext)
        if (c >= u8'A' && c <= u8'Z') c = static_cast<char8_t>(c + 32);
    return ext;
}

// The formats miniaudio reads.
bool isBuiltIn(const std::filesystem::path& file) {
    const auto ext = extension(file);
    return ext == u8".mp3" || ext == u8".flac" || ext == u8".wav";
}

// An open file, decoded to stereo floats at the file's own sample rate.
class Decoder {
public:
    static std::unique_ptr<Decoder> open(const std::filesystem::path& file) {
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
    ~Decoder() {
        if (open_) ma_decoder_uninit(&decoder_);
    }
    Decoder(const Decoder&) = delete;
    Decoder& operator=(const Decoder&) = delete;

    std::uint32_t rate() const { return media_ ? media_->rate() : decoder_.outputSampleRate; }
    bool seek(double seconds) {
        if (media_) return media_->seek(seconds);
        return ma_decoder_seek_to_pcm_frame(&decoder_, static_cast<ma_uint64>(seconds * rate())) == MA_SUCCESS;
    }
    std::size_t read(float* out, std::size_t frames) {
        if (media_) return media_->read(out, frames);
        ma_uint64 count = 0;
        ma_decoder_read_pcm_frames(&decoder_, out, frames, &count);
        return static_cast<std::size_t>(count);
    }

private:
    Decoder() = default;
    ma_decoder decoder_{};
    bool open_ = false;
    std::unique_ptr<MediaReader> media_;  // used instead for other formats
};

// Converts sample rates. One converter keeps running across tracks of the same rate,
// because starting a new one at each track would leave a tiny click.
class Converter {
public:
    ~Converter() { close(); }
    void reset() { close(); }

    void convert(const float* in, std::size_t frames, std::uint32_t from, std::uint32_t to,
                 std::vector<float>& out) {
        if (from == to) {
            close();
            out.assign(in, in + frames * kChannels);
            return;
        }
        if (!ready_ || from != from_) {
            close();
            auto config = ma_resampler_config_init(ma_format_f32, kChannels, from, to, ma_resample_algorithm_linear);
            config.linear.lpfOrder = 8;
            ready_ = ma_resampler_init(&config, nullptr, &resampler_) == MA_SUCCESS;
            from_ = from;
        }
        out.clear();
        if (!ready_) return;
        out.resize((frames * to / from + 64) * kChannels);
        ma_uint64 used = frames, made = out.size() / kChannels;
        ma_resampler_process_pcm_frames(&resampler_, in, &used, out.data(), &made);
        out.resize(static_cast<std::size_t>(made) * kChannels);
    }

private:
    void close() {
        if (ready_) ma_resampler_uninit(&resampler_, nullptr);
        ready_ = false;
    }
    ma_resampler resampler_{};
    bool ready_ = false;
    std::uint32_t from_ = 0;
};

}  // namespace

struct Player::Impl {
    // Everything below is guarded by this mutex, which is only ever held briefly because
    // the audio device waits for it too. Files are opened and decoded without it.
    mutable std::mutex mutex;
    std::condition_variable wake;   // for the worker
    std::condition_variable ready;  // for render()

    Queue queue;
    std::uint64_t queueVersion = 1;
    bool available = false;
    bool playing = false;
    bool quitting = false;
    float volume = 1;
    float gain = 0;  // moves towards the volume, so starting and stopping do not click
    std::uint32_t rate = 48000;

    // Decoded sound waiting to be heard. "heard" counts frames taken from it.
    std::vector<float> ring;
    std::size_t ringStart = 0, ringCount = 0;  // in frames
    std::uint64_t heard = 0;

    // Which track each part of the stream belongs to.
    struct Part {
        std::uint64_t key;
        std::uint64_t start;  // the stream frame where it begins
        double offset;        // the position in the track at that frame, in seconds
    };
    std::deque<Part> parts;

    // Work for the decoder. Raising "epoch" makes it drop what it has and start again here.
    std::uint64_t epoch = 1;
    double startAt = 0;
    bool finished = false;  // nothing more to decode
    std::uint64_t orderStamp = 0;  // changes with the order of play

    std::int64_t failedTrack = 0;
    std::uint64_t failures = 0;

    ma_device device{};
    bool hasDevice = false;
    std::thread worker;

    double position() const {
        if (parts.empty()) return startAt;
        const auto& part = parts.front();
        const double seconds = part.offset + static_cast<double>(heard - part.start) / rate;
        const auto* item = queue.currentItem();
        return item && item->duration > 0 ? std::min(seconds, item->duration) : seconds;
    }

    // Starts decoding the current item from a position. Call with the mutex held.
    void restart(double seconds) {
        ++epoch;
        startAt = std::max(0.0, seconds);
        ringStart = ringCount = 0;
        parts.clear();
        finished = !queue.currentItem();
        if (finished) playing = false;
        gain = 0;
        wake.notify_all();
        ready.notify_all();
    }

    // Call after any change to the order of play. If the start of the old next track has
    // already been decoded, go back and decode the right one.
    void orderChanged(bool contents = true) {
        if (contents) ++queueVersion;
        ++orderStamp;
        if (parts.size() > 1 || (finished && queue.currentItem())) {
            const float keep = gain;
            restart(position());
            gain = keep;
        }
    }

    // Takes sound from the stream. Returns the number of frames that were available.
    std::size_t take(float* out, std::size_t frames) {
        std::scoped_lock lock(mutex);
        std::size_t done = 0;
        const float target = playing ? volume * volume : 0;  // squared: closer to how loudness is heard
        const float step = 1.0f / (static_cast<float>(rate) * 0.01f);
        // After a pause the sound fades for up to 10 ms and then stops.
        while (done < frames && ringCount > 0 && (playing || gain > 0)) {
            gain = gain < target ? std::min(target, gain + step) : std::max(target, gain - step);
            out[done * 2] = ring[ringStart * 2] * gain;
            out[done * 2 + 1] = ring[ringStart * 2 + 1] * gain;
            ringStart = (ringStart + 1) % (ring.size() / kChannels);
            --ringCount;
            ++heard;
            ++done;
            if (parts.size() > 1 && heard >= parts[1].start) {
                parts.pop_front();
                queue.select(parts.front().key);
            }
        }
        if (ringCount == 0 && finished && playing) {
            // The end of the queue: stop, ready to play again from the top.
            playing = false;
            if (!queue.items().empty()) queue.select(queue.items().front().key);
            restart(0);
        }
        wake.notify_one();
        return done;
    }

    static void deviceCallback(ma_device* device, void* out, const void*, ma_uint32 frames) {
        // miniaudio clears "out" first, so anything not written is silence.
        static_cast<Impl*>(device->pUserData)->take(static_cast<float*>(out), frames);
    }

    void start(std::uint32_t sampleRate) {
        rate = sampleRate;
        ring.resize(rate / 2 * kChannels);
        available = true;
        worker = std::thread([this] { work(); });
    }

    void work() {
        std::unique_ptr<Decoder> decoder;
        Converter converter;
        std::vector<float> raw(kChunk * kChannels), ready_;
        std::uint64_t myEpoch = 0, key = 0;
        std::size_t failedInARow = 0;
        auto lastPlaying = std::chrono::steady_clock::now();

        std::unique_lock lock(mutex);
        while (!quitting) {
            const bool deviceRunning = hasDevice && ma_device_is_started(&device);
            // Let the device rest when nothing has played for a while.
            const auto now = std::chrono::steady_clock::now();
            if (playing) lastPlaying = now;
            const bool wanted = playing || now - lastPlaying < kIdleStop;
            if (hasDevice && wanted != deviceRunning && (playing || deviceRunning)) {
                lock.unlock();
                const bool ok = wanted ? ma_device_start(&device) == MA_SUCCESS
                                       : ma_device_stop(&device) == MA_SUCCESS;
                lock.lock();
                if (!ok && wanted) playing = false;  // for example, the output was just unplugged
                continue;
            }

            const std::size_t capacity = ring.size() / kChannels;
            if (finished || ringCount + capacity / 4 > capacity) {
                if (deviceRunning) wake.wait_for(lock, std::chrono::milliseconds(50));
                else wake.wait(lock);
                continue;
            }

            if (myEpoch != epoch) {
                myEpoch = epoch;
                key = 0;
                failedInARow = 0;
                converter.reset();
            }
            if (key == 0 || !decoder) {  // open the next file
                const auto* item = key == 0 ? queue.currentItem() : queue.after(key);
                if (!item || failedInARow > queue.items().size()) {
                    finished = true;
                    ready.notify_all();
                    continue;
                }
                const auto next = *item;
                const double from = key == 0 ? startAt : 0;
                const auto stamp = orderStamp;
                lock.unlock();
                decoder = Decoder::open(next.path);
                if (decoder && from > 0 && !decoder->seek(from)) decoder->seek(0);
                lock.lock();
                if (myEpoch != epoch) continue;
                if (stamp != orderStamp) {  // the order changed meanwhile, so choose again
                    decoder.reset();
                    continue;
                }
                key = next.key;
                if (decoder) {
                    parts.push_back({key, heard + ringCount, from});
                    if (parts.size() == 1) queue.select(key);
                } else {
                    ++failedInARow;
                    ++failures;
                    failedTrack = next.track;
                    // With nothing heard yet, move on so the display shows the next track.
                    if (const auto* after = queue.after(key); parts.empty() && after && after->key != key)
                        queue.select(after->key);
                    if (queue.repeat() == Repeat::One) {
                        finished = true;
                        ready.notify_all();
                    }
                }
                continue;
            }

            // At least a quarter of the ring is free here. Read no more than fits after conversion.
            const auto fits = (capacity / 5) * decoder->rate() / rate;
            lock.unlock();
            const auto frames = decoder->read(raw.data(), std::clamp<std::size_t>(fits, 1, kChunk));
            if (frames) converter.convert(raw.data(), frames, decoder->rate(), rate, ready_);
            lock.lock();
            if (myEpoch != epoch) {
                decoder.reset();
                continue;
            }
            if (frames == 0) {
                decoder.reset();  // the next round opens the track after this one
                // A track with no sound at all counts as failed, so it cannot repeat forever.
                if (parts.back().start == heard + ringCount) ++failedInARow;
                continue;
            }
            failedInARow = 0;
            std::size_t at = (ringStart + ringCount) % capacity;
            const auto count = std::min(ready_.size() / kChannels, capacity - ringCount);
            for (std::size_t i = 0; i < count; ++i) {
                ring[at * 2] = ready_[i * 2];
                ring[at * 2 + 1] = ready_[i * 2 + 1];
                at = (at + 1) % capacity;
            }
            ringCount += count;
            ready.notify_all();
        }
    }
};

Player::Player() : impl_(std::make_unique<Impl>()) {
    auto config = ma_device_config_init(ma_device_type_playback);
    config.playback.format = ma_format_f32;
    config.playback.channels = kChannels;
    config.sampleRate = 0;  // the device's own rate
    config.dataCallback = Impl::deviceCallback;
    config.pUserData = impl_.get();
    impl_->hasDevice = ma_device_init(nullptr, &config, &impl_->device) == MA_SUCCESS;
    if (impl_->hasDevice) impl_->start(impl_->device.sampleRate);
}

Player::Player(NoDevice options) : impl_(std::make_unique<Impl>()) { impl_->start(options.sampleRate); }

Player::~Player() {
    {
        std::scoped_lock lock(impl_->mutex);
        impl_->quitting = true;
        impl_->playing = false;
        impl_->wake.notify_all();
        impl_->ready.notify_all();
    }
    if (impl_->worker.joinable()) impl_->worker.join();
    if (impl_->hasDevice) ma_device_uninit(&impl_->device);
}

bool Player::canPlay(const std::filesystem::path& file) {
    static constexpr std::array others{u8".m4a", u8".ogg", u8".oga", u8".opus", u8".wma", u8".aif", u8".aiff"};
    return isBuiltIn(file) || std::ranges::find(others, extension(file)) != others.end();
}

void Player::setQueue(std::vector<QueueItem> items, std::size_t start, bool play, double position) {
    std::scoped_lock lock(impl_->mutex);
    impl_->queue.replace(std::move(items), start);
    ++impl_->queueVersion;
    impl_->playing = play && impl_->available;
    impl_->restart(std::isfinite(position) ? position : 0);
}

void Player::append(std::vector<QueueItem> items) {
    std::scoped_lock lock(impl_->mutex);
    const bool wasEmpty = impl_->queue.items().empty();
    impl_->queue.append(std::move(items));
    impl_->orderChanged();
    if (wasEmpty) impl_->restart(0);
}

void Player::insertNext(std::vector<QueueItem> items) {
    std::scoped_lock lock(impl_->mutex);
    const bool wasEmpty = impl_->queue.items().empty();
    impl_->queue.insertNext(std::move(items));
    impl_->orderChanged();
    if (wasEmpty) impl_->restart(0);
}

bool Player::remove(std::uint64_t key) {
    std::scoped_lock lock(impl_->mutex);
    const auto* current = impl_->queue.currentItem();
    const bool wasCurrent = current && current->key == key;
    const bool wasLast = wasCurrent && impl_->queue.items().back().key == key;
    if (!impl_->queue.remove(key)) return false;
    if (wasCurrent) {
        ++impl_->queueVersion;
        if (wasLast) impl_->playing = false;
        impl_->restart(0);
    } else {
        impl_->orderChanged();
    }
    return true;
}

bool Player::move(std::uint64_t key, std::size_t to) {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->queue.move(key, to)) return false;
    impl_->orderChanged();
    return true;
}

bool Player::jump(std::uint64_t key) {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->available || !impl_->queue.select(key)) return false;
    impl_->playing = true;
    impl_->restart(0);
    return true;
}

void Player::clear() {
    std::scoped_lock lock(impl_->mutex);
    impl_->queue.clear();
    ++impl_->queueVersion;
    impl_->restart(0);
}

std::vector<QueueItem> Player::queue() const {
    std::scoped_lock lock(impl_->mutex);
    return impl_->queue.items();
}

bool Player::play() {
    std::scoped_lock lock(impl_->mutex);
    if (!impl_->available || !impl_->queue.currentItem()) return false;
    if (impl_->finished && impl_->ringCount == 0) impl_->restart(0);
    impl_->playing = true;
    impl_->wake.notify_all();
    return true;
}

void Player::pause() {
    std::scoped_lock lock(impl_->mutex);
    impl_->playing = false;
    impl_->ready.notify_all();
}

void Player::next() {
    std::scoped_lock lock(impl_->mutex);
    const auto* item = impl_->queue.next();
    if (!item) return;
    impl_->queue.select(item->key);
    impl_->restart(0);
}

void Player::previous() {
    std::scoped_lock lock(impl_->mutex);
    const auto* item = impl_->queue.previous();
    if (item && impl_->position() <= 3) impl_->queue.select(item->key);
    if (impl_->queue.currentItem()) impl_->restart(0);
}

bool Player::seek(double seconds) {
    std::scoped_lock lock(impl_->mutex);
    const auto* item = impl_->queue.currentItem();
    if (!item || !std::isfinite(seconds)) return false;
    if (item->duration > 0) seconds = std::min(seconds, item->duration);
    impl_->restart(seconds);
    return true;
}

void Player::setVolume(float volume) {
    std::scoped_lock lock(impl_->mutex);
    if (std::isfinite(volume)) impl_->volume = std::clamp(volume, 0.0f, 1.0f);
}

void Player::setShuffle(bool on) {
    std::scoped_lock lock(impl_->mutex);
    if (on == impl_->queue.shuffle()) return;
    impl_->queue.setShuffle(on);
    impl_->orderChanged();
}

void Player::setRepeat(Repeat repeat) {
    std::scoped_lock lock(impl_->mutex);
    if (repeat == impl_->queue.repeat()) return;
    impl_->queue.setRepeat(repeat);
    impl_->orderChanged(false);
}

PlayerState Player::state() const {
    std::scoped_lock lock(impl_->mutex);
    PlayerState s;
    s.available = impl_->available;
    s.playing = impl_->playing;
    s.volume = impl_->volume;
    s.shuffle = impl_->queue.shuffle();
    s.repeat = impl_->queue.repeat();
    s.queueVersion = impl_->queueVersion;
    s.failedTrack = impl_->failedTrack;
    s.failures = impl_->failures;
    if (const auto* item = impl_->queue.currentItem()) {
        s.key = item->key;
        s.track = item->track;
        s.duration = item->duration;
        s.position = impl_->position();
    }
    return s;
}

std::vector<float> Player::render(std::size_t frames) {
    std::vector<float> out(frames * kChannels);
    std::size_t done = 0;
    while (done < frames) {
        {
            std::unique_lock lock(impl_->mutex);
            if (!impl_->ready.wait_for(lock, std::chrono::seconds(5), [&] {
                    return impl_->ringCount > 0 || impl_->finished || !impl_->playing;
                }))
                break;
            if (!impl_->playing && (impl_->gain == 0 || impl_->ringCount == 0)) break;
        }
        const auto got = impl_->take(out.data() + done * kChannels, frames - done);
        done += got;
    }
    out.resize(done * kChannels);
    return out;
}

}  // namespace lazy
