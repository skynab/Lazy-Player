#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <numbers>
#include <string>
#include <thread>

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
    CHECK_FALSE(Player::canPlay("song.wma"));
}
