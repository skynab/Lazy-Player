#include <doctest/doctest.h>
#include <miniaudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>
#include <string>
#include <thread>

#include "audio/loudness.h"
#include "audio/media.h"
#include "audio/player.h"

using namespace lazy;
namespace fs = std::filesystem;

static const fs::path kData = TEST_DATA_DIR;

static std::vector<QueueItem> files(std::initializer_list<const char*> names) {
    std::vector<QueueItem> out;
    for (const char* name : names) {
        QueueItem item;
        item.track = static_cast<std::int64_t>(out.size()) + 1;
        item.path = kData / name;
        out.push_back(item);
    }
    return out;
}

static std::vector<float> renderAll(Player& player) {
    std::vector<float> all;
    for (int i = 0; i < 2000; ++i) {  // at most 200 seconds of sound
        const auto part = player.render(4800);
        all.insert(all.end(), part.begin(), part.end());
        if (part.size() < 4800 * 2) break;
    }
    return all;
}

// In a pure tone each sample follows from the two before it. Returns the largest error,
// which any gap, click or repeat would raise, between two frames of the left channel.
static double unevenness(const std::vector<float>& s, double frequency, double rate, std::size_t from, std::size_t to) {
    const double k = 2 * std::cos(2 * std::numbers::pi * frequency / rate);
    double worst = 0;
    for (std::size_t i = from + 2; i < to; ++i)
        worst = std::max(worst, std::abs(s[i * 2] - k * s[(i - 1) * 2] + s[(i - 2) * 2]));
    return worst;
}

// gap-a and gap-b are one 441 Hz tone of 88200 samples, cut in the middle of a wave.
TEST_CASE("there is no gap between tracks") {
    for (const std::uint32_t rate : {44100u, 48000u}) {
        CAPTURE(rate);
        Player player(Player::NoDevice{rate});
        player.setQueue(files({"gap-a.flac", "gap-b.flac"}), 0, true);
        const auto sound = renderAll(player);
        const auto frames = sound.size() / 2;
        CHECK(std::abs(static_cast<double>(frames) - 2.0 * rate) < 20);
        REQUIRE(frames > rate);
        // Leave out the 10 ms fade at the start, and the very end of the file.
        CHECK(unevenness(sound, 441, rate, rate / 50, frames - rate / 50) < 0.0005);
    }
}

// MP3 changes the sound slightly where a file starts and ends, so the check above is too
// strict. Instead: no samples added or lost, and always close to the original tone.
TEST_CASE("the silence that MP3 encoders add is removed") {
    Player player(Player::NoDevice{44100});
    player.setQueue(files({"gap-a.mp3", "gap-b.mp3"}), 0, true);
    const auto sound = renderAll(player);
    REQUIRE(sound.size() == 88200 * 2);
    double worst = 0;
    for (std::size_t i = 1000; i < 87200; ++i) {
        const double tone = 16000.0 / 32768 * std::sin(2 * std::numbers::pi * static_cast<double>(i) / 100);
        worst = std::max(worst, std::abs(sound[i * 2] - tone));
    }
    CHECK(worst < 0.06);
}

TEST_CASE("the gapless check notices a gap of one sample") {
    std::vector<float> tone;
    for (int i = 0; i < 1000; ++i) {
        const int n = i < 537 ? i : i + 1;
        tone.insert(tone.end(), 2, static_cast<float>(0.5 * std::sin(2 * std::numbers::pi * 441 * n / 44100)));
    }
    CHECK(unevenness(tone, 441, 44100, 0, 500) < 0.0005);
    CHECK(unevenness(tone, 441, 44100, 0, 1000) > 0.01);
}

TEST_CASE("the display follows the sound into the next track, then stops at the end") {
    Player player(Player::NoDevice{});
    player.setQueue(files({"short.flac", "short.mp3"}), 0, true);
    player.render(48000 * 7 / 10);
    CHECK(player.state().track == 1);  // although the next track is already being decoded
    CHECK(player.state().position == doctest::Approx(0.7).epsilon(0.01));
    player.render(48000 / 2);
    CHECK(player.state().track == 2);
    CHECK(player.state().position == doctest::Approx(0.2).epsilon(0.05));
    renderAll(player);
    CHECK_FALSE(player.state().playing);
    CHECK(player.state().track == 1);
    CHECK(player.state().position == 0);
    REQUIRE(player.play());
    CHECK(player.render(4800).size() == 9600);
}

TEST_CASE("pause fades out, and play and seek continue from the right place") {
    Player player(Player::NoDevice{});
    player.setQueue(files({"tone.flac"}), 0, true);
    player.render(48000);
    player.pause();
    const auto fade = player.render(4800);
    CHECK(fade.size() / 2 <= 480);
    CHECK(std::abs(fade.back()) < 0.001f);
    CHECK(player.render(4800).empty());
    CHECK(player.state().position == doctest::Approx(1.01).epsilon(0.01));
    CHECK(player.seek(8));
    CHECK(player.state().position == doctest::Approx(8));
    CHECK_FALSE(player.state().playing);
    player.play();
    player.render(4800);
    CHECK(player.state().position == doctest::Approx(8.1).epsilon(0.01));
    CHECK_FALSE(player.seek(std::numeric_limits<double>::quiet_NaN()));
    CHECK(player.seek(-5));
    CHECK(player.state().position == 0);
    player.setVolume(7);
    CHECK(player.state().volume == 1);
}

TEST_CASE("the queue can change while the next track is already being decoded") {
    Player player(Player::NoDevice{});
    player.setQueue(files({"short.flac", "short.mp3"}), 0, true);
    player.render(48000 * 8 / 10);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    auto extra = files({"tone.flac"});
    extra[0].track = 99;
    player.insertNext(extra);
    player.render(48000 / 2);
    CHECK(player.state().track == 99);
    CHECK(player.state().position == doctest::Approx(0.3).epsilon(0.1));
    player.setRepeat(Repeat::One);
    player.seek(9.9);
    player.render(48000 / 2);
    CHECK(player.state().track == 99);
    CHECK(player.state().position == doctest::Approx(0.4).epsilon(0.1));
}

TEST_CASE("next, previous, jump and remove") {
    Player player(Player::NoDevice{});
    player.setQueue(files({"tone.flac", "tone.mp3", "short.wav"}), 0, true);
    player.next();
    CHECK(player.state().track == 2);
    player.render(48000 * 4);
    player.previous();  // well into the track, so it starts again
    CHECK(player.state().track == 2);
    CHECK(player.state().position == 0);
    player.previous();
    CHECK(player.state().track == 1);
    const auto queue = player.queue();
    CHECK(player.jump(queue[2].key));
    CHECK(player.state().track == 3);
    player.next();  // nothing follows
    CHECK(player.state().track == 3);
    CHECK(player.remove(queue[2].key));
    CHECK_FALSE(player.state().playing);
    CHECK(player.state().track == 1);
    player.clear();
    CHECK(player.state().key == 0);
    CHECK_FALSE(player.play());
}

TEST_CASE("files that cannot be played are skipped and reported") {
    Player player(Player::NoDevice{});
    player.setQueue(files({"missing.flac", "../main.cpp", "short.flac"}), 0, true);
    player.render(4800);
    CHECK(player.state().track == 3);
    CHECK(player.state().failures == 2);
    CHECK(player.state().failedTrack == 2);

    for (const auto repeat : {Repeat::Off, Repeat::All, Repeat::One}) {  // never forever
        Player broken(Player::NoDevice{});
        broken.setRepeat(repeat);
        broken.setQueue(files({"missing.flac", "missing.mp3"}), 0, true);
        CHECK(broken.render(4800).empty());
        CHECK_FALSE(broken.state().playing);
    }
}

TEST_CASE("files with different sample rates play at the right speed") {
    Player player(Player::NoDevice{44100});
    player.setQueue(files({"short.wav", "short.flac"}), 0, true);  // 8 kHz mono, then 44.1 kHz stereo
    const auto sound = renderAll(player);
    CHECK(static_cast<double>(sound.size()) / 2 == doctest::Approx(88200).epsilon(0.01));
    int crossings = 0;
    for (std::size_t i = 4411; i < 30000; ++i) crossings += sound[(i - 1) * 2] < 0 && sound[i * 2] >= 0;
    CHECK(crossings == doctest::Approx(440.0 * (30000 - 4411) / 44100).epsilon(0.02));
}

TEST_CASE("commands from many threads are safe") {
    Player player(Player::NoDevice{});
    player.setQueue(files({"short.flac", "short.mp3", "tone.flac", "missing.mp3"}), 0, true);
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t)
        threads.emplace_back([&player, t] {
            for (int i = 0; i < 200; ++i) {
                switch ((i + t) % 8) {
                    case 0: player.next(); break;
                    case 1: player.seek(0.5); break;
                    case 2: player.setShuffle(i % 3 == 0); break;
                    case 3: player.append(files({"short.wav"})); break;
                    case 4: if (const auto s = player.state(); s.key) player.remove(s.key); break;
                    case 5: player.previous(); break;
                    case 6: player.play(); break;
                    default: player.insertNext(files({"short.mp3"})); break;
                }
            }
        });
    for (int i = 0; i < 100; ++i) player.render(480);
    for (auto& thread : threads) thread.join();
    player.setQueue(files({"tone.flac"}), 0, true);
    CHECK(player.render(4800).size() == 9600);
}

TEST_CASE("opens file names in any language") {
    const auto copy = fs::temp_directory_path() / u8"lazy Björk 坂本龍一.flac";
    fs::copy_file(kData / "short.flac", copy, fs::copy_options::overwrite_existing);
    {
        Player player(Player::NoDevice{});
        auto items = files({""});
        items[0].path = copy;
        player.setQueue(items, 0, true);
        CHECK(player.render(480).size() == 960);
    }
    fs::remove(copy);
    CHECK(Player::canPlay(fs::path(u8"音楽.FLAC")));
    for (const char* name : {"a.m4a", "a.OGG", "a.opus", "a.wma", "a.aiff"}) CHECK(Player::canPlay(name));
    CHECK_FALSE(Player::canPlay("a.m4p"));  // copy-protected
    CHECK_FALSE(Player::canPlay("a.txt"));
}

TEST_CASE("plays M4A, Ogg, Opus, WMA and AIFF") {
    for (const char* name : {"short.m4a", "short.ogg", "short.opus", "short.wma", "short.aiff"}) {
        CAPTURE(name);
        Player player(Player::NoDevice{48000});
        player.setQueue(files({name}), 0, true);
        const auto sound = renderAll(player);
        CHECK(std::abs(static_cast<double>(sound.size()) / 2 / 48000 - 1) < 0.06);
        CHECK(std::ranges::max(sound) > 0.05);
        CHECK(player.state().failures == 0);
    }
}

TEST_CASE("the silence that AAC encoders add is removed") {
    Player player(Player::NoDevice{44100});
    player.setQueue(files({"gap-a.m4a", "gap-b.m4a"}), 0, true);
    const auto sound = renderAll(player);
    CHECK(sound.size() == 88200 * 2);
    double worst = 0;
    // The encoder itself disturbs the first and last moments of each file a little.
    for (std::size_t i = 3000; i < std::min<std::size_t>(sound.size() / 2, 85200); ++i) {
        if (i > 41000 && i < 47200) continue;
        const double tone = 16000.0 / 32768 * std::sin(2 * std::numbers::pi * static_cast<double>(i) / 100);
        worst = std::max(worst, std::abs(sound[i * 2] - tone));
    }
    CHECK(worst < 0.2);  // the FFmpeg program gives 0.155 for these files too
}

TEST_CASE("one channel is as loud as two") {
    const auto loudest = [](const char* name) {
        Player player(Player::NoDevice{48000});
        player.setQueue(files({name}), 0, true);
        return std::ranges::max(renderAll(player));
    };
    CHECK(loudest("short.aiff") == doctest::Approx(loudest("short.wav")).epsilon(0.02));
}

TEST_CASE("seeks to the right place in every format") {
    for (const std::string name : {"six.m4a", "six.ogg", "six.opus", "six.wma"}) {
        for (const double target : {4.0, 0.0, 5.5, 1.25}) {  // forwards and backwards
            CAPTURE(name);
            CAPTURE(target);
            const auto reader = MediaReader::open(kData / name);
            REQUIRE(reader);
            std::vector<float> buffer(4096);
            reader->read(buffer.data(), 2048);
            REQUIRE(reader->seek(target));
            std::size_t frames = 0;
            while (const auto n = reader->read(buffer.data(), 2048)) frames += n;
            CHECK(std::abs(static_cast<double>(frames) / reader->rate() - (6 - target)) < (name == "six.wma" ? 0.1 : 0.06));  // WMA is less exact
        }
    }
}

namespace {
// Reads the copies with a different library from the one that made them.
struct CopyReader {
    mutable ma_decoder decoder{};
    bool ok;
    explicit CopyReader(const fs::path& file) {
        const auto config = ma_decoder_config_init(ma_format_f32, 2, 0);
#ifdef _WIN32
        ok = ma_decoder_init_file_w(file.c_str(), &config, &decoder) == MA_SUCCESS;
#else
        ok = ma_decoder_init_file(file.c_str(), &config, &decoder) == MA_SUCCESS;
#endif
    }
    ~CopyReader() {
        if (ok) ma_decoder_uninit(&decoder);
    }
    std::size_t read(float* out, std::size_t frames) const {
        ma_uint64 count = 0;
        ma_decoder_read_pcm_frames(&decoder, out, frames, &count);
        return static_cast<std::size_t>(count);
    }
};
}  // namespace

TEST_CASE("makes FLAC copies") {
    const auto copy = fs::temp_directory_path() / u8"lazy copy é 音.flac";
    const std::atomic<bool> go = false, stop = true;
    for (const std::string name : {"six.wma", "six.opus", "six.m4a", "lossless24.m4a", "short.aiff"}) {
        CAPTURE(name);
        REQUIRE(convertToFlac(kData / name, copy, go));
        const auto original = MediaReader::open(kData / name);
        const CopyReader made(copy);
        REQUIRE(original);
        REQUIRE(made.ok);
        CHECK(made.decoder.outputSampleRate == original->rate());
        std::vector<float> a(2048), b(2048);
        std::size_t frames = 0;
        double worst = 0;
        while (true) {
            const auto n = original->read(a.data(), 1024);
            std::size_t m = 0;
            while (m < n) {
                const auto got = made.read(b.data() + m * 2, n - m);
                if (!got) break;
                m += got;
            }
            REQUIRE(m == n);
            if (!n) break;
            for (std::size_t i = 0; i < n * 2; ++i) worst = std::max(worst, std::abs(static_cast<double>(a[i]) - b[i]));
            frames += n;
        }
        CHECK(made.read(b.data(), 1) == 0);
        CHECK(frames > 0);
        // 24-bit files keep their quality. Others may differ by the last bits of 16.
        CHECK(worst < (name == "lossless24.m4a" ? 1.0 / (1 << 22) : 3.0 / 32768));
    }
    CHECK_FALSE(convertToFlac(kData / "six.wma", copy, stop));
    std::error_code ignored;
    fs::remove(copy, ignored);
}

TEST_CASE("damaged and empty files fail without a crash") {
    const auto bad = fs::temp_directory_path() / "lazy bad";
    const std::atomic<bool> go = false;
    for (const char* name : {"six.m4a", "six.ogg", "six.opus", "six.wma", "short.aiff"}) {
        std::ifstream in(kData / name, std::ios::binary);
        const std::string whole{std::istreambuf_iterator<char>(in), {}};
        for (int variant = 0; variant < 12; ++variant) {
            auto text = whole;
            if (variant == 0) text.clear();
            else if (variant < 4) text.resize(whole.size() * static_cast<std::size_t>(variant) / 5);
            else for (std::size_t i = static_cast<std::size_t>(variant) * 7; i < text.size(); i += 211) text[i] = static_cast<char>(text[i] + variant * 31);
            auto path = bad;
            path += fs::path(name).extension();
            { std::ofstream(path, std::ios::binary) << text; }
            if (const auto reader = MediaReader::open(path)) {
                std::vector<float> buffer(4096);
                std::size_t frames = 0;
                while (const auto n = reader->read(buffer.data(), 2048)) {
                    frames += n;
                    REQUIRE(frames < 100'000'000);
                }
                reader->seek(3);
                reader->read(buffer.data(), 2048);
            }
            convertToFlac(path, bad, go);
            std::error_code ignored;
            fs::remove(path, ignored);
        }
    }
    CHECK(mediaCodec("missing.wma").empty());
    CHECK(mediaCodec(kData / "six.wma") == "wmav2");
    std::error_code ignored;
    fs::remove(bad, ignored);
}

TEST_CASE("measures how loud a file is") {
    const std::atomic<bool> go = false, stop = true;
    // A 441 Hz tone at 0.488 of full scale in both channels. K-weighting changes this pitch little.
    for (const char* name : {"gap-a.flac", "gap-a.mp3", "gap-a.m4a"}) {
        CAPTURE(name);
        const auto l = measureLoudness(kData / name, go);
        REQUIRE(l);
        CHECK(l->lufs == doctest::Approx(-6.9).epsilon(0.08));
        CHECK(l->peak == doctest::Approx(0.488).epsilon(0.1));
    }
    CHECK_FALSE(measureLoudness(kData / "gap-a.flac", stop));
    CHECK_FALSE(measureLoudness(kData / "missing.flac", go));
    CHECK(levelFor({-18, 0.9}) == doctest::Approx(1));
    CHECK(levelFor({-8, 1}) == doctest::Approx(0.316).epsilon(0.01));
    CHECK(levelFor({-30, 0.1}) == doctest::Approx(3.98).epsilon(0.01));
    CHECK(levelFor({-30, 0.5}) == doctest::Approx(2));  // more would distort
    CHECK(levelFor({-70, 0.001}) < 4.1f);
}

TEST_CASE("each track is played at its own level, without a click") {
    Player player(Player::NoDevice{44100});
    player.setLevels([](std::int64_t track) { return track == 1 ? 0.5f : 0.25f; });
    player.setQueue(files({"gap-a.flac", "gap-b.flac"}), 0, true);
    const auto sound = renderAll(player);
    REQUIRE(sound.size() == 88200 * 2);
    const auto loudest = [&](std::size_t from, std::size_t to) {
        float out = 0;
        for (std::size_t i = from * 2; i < to * 2; ++i) out = std::max(out, std::abs(sound[i]));
        return out;
    };
    CHECK(loudest(10000, 40000) == doctest::Approx(0.244).epsilon(0.02));
    CHECK(loudest(50000, 80000) == doctest::Approx(0.122).epsilon(0.02));
    CHECK(unevenness(sound, 441, 44100, 1000, 87000) < 0.002);

    player.setQueue(files({"tone.flac"}), 0, true);
    player.render(44100);
    player.setLevels({});
    player.render(2000);  // the change fades in
    const auto after = player.render(4410);
    CHECK(std::ranges::max(after) == doctest::Approx(0.0884).epsilon(0.02));  // as in the file
}

TEST_CASE("a track counts as played after half of it") {
    Player player(Player::NoDevice{48000});
    auto items = files({"gap-a.flac", "gap-b.flac"});
    for (auto& item : items) item.duration = 1;
    player.setQueue(items, 0, true);
    player.render(48000 * 4 / 10);
    CHECK(player.takePlayed().empty());
    player.seek(0);  // listening again to the same part still counts as listening
    player.render(48000 * 2 / 10);
    CHECK(player.takePlayed() == std::vector<std::int64_t>{1});
    player.render(48000 * 1 / 10);
    CHECK(player.takePlayed().empty());  // only once
    renderAll(player);
    CHECK(player.takePlayed() == std::vector<std::int64_t>{2});
    player.play();
    player.render(48000 * 4 / 10);
    player.next();
    player.render(48000 * 4 / 10);
    CHECK(player.takePlayed().empty());  // both skipped too soon
}

TEST_CASE("a paused player lets go of its file, and then plays on from the same place") {
    const auto folder = std::filesystem::temp_directory_path() /
                        ("lazy-release-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(folder);
    const auto one = folder / "one.flac", two = folder / "two.flac";
    std::filesystem::copy_file(std::filesystem::path(TEST_DATA_DIR) / "tone.flac", one);
    {
        Player player(Player::NoDevice{});
        QueueItem item;
        item.track = 1;
        item.path = one;
        item.duration = 10;
        player.setQueue({item}, 0, true);
        CHECK(player.render(48000).size() == 96000);
        player.pause();
        player.render(4800);  // fade out
        const double before = player.state().position;
        player.releaseFiles(true);
        std::filesystem::rename(one, two);
        player.relocate(1, 1, two);
        CHECK(player.state().position == doctest::Approx(before).epsilon(0.01));
        player.releaseFiles(false);
        CHECK(player.play());
        CHECK(player.render(48000).size() == 96000);
        CHECK(player.state().position == doctest::Approx(before + 1).epsilon(0.05));
        CHECK(player.state().failures == 0);
    }
    std::filesystem::remove_all(folder);
}
