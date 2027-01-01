#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>

#include "audio/player.h"

using lazy::Player;
namespace fs = std::filesystem;

static const fs::path kData = TEST_DATA_DIR;

static float loudest(const std::vector<float>& samples) {
    float peak = 0;
    for (float s : samples) peak = std::max(peak, std::abs(s));
    return peak;
}

// Streaming decodes on another thread, so allow it time to deliver sound.
static bool producesSound(Player& player) {
    for (int i = 0; i < 100; ++i) {
        if (loudest(player.render(480)) > 0.01f) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

TEST_CASE("plays, pauses and seeks FLAC and MP3") {
    for (const char* name : {"tone.flac", "tone.mp3"}) {
        CAPTURE(std::string(name));
        Player player(Player::Output::None);
        REQUIRE(player.load(kData / name));
        CHECK(player.state().duration == doctest::Approx(10).epsilon(0.02));
        CHECK_FALSE(player.state().playing);

        REQUIRE(player.play());
        CHECK(player.state().playing);
        CHECK(producesSound(player));
        CHECK(player.state().position > 0);

        player.pause();
        player.render(4800);  // let the engine finish any fade
        CHECK_FALSE(player.state().playing);
        CHECK(loudest(player.render(480)) == 0);

        REQUIRE(player.seek(5));
        CHECK(player.state().position == doctest::Approx(5).epsilon(0.05));
        REQUIRE(player.play());
        CHECK(producesSound(player));
        CHECK(player.state().position >= 4.9);
    }
}

TEST_CASE("volume is applied and clamped") {
    Player player(Player::Output::None);
    REQUIRE(player.load(kData / "tone.flac"));
    player.setVolume(7);
    CHECK(player.state().volume == doctest::Approx(1));
    player.setVolume(0);
    player.play();
    player.render(4800);
    CHECK(loudest(player.render(4800)) == 0);
}

TEST_CASE("bad input is refused") {
    Player player(Player::Output::None);
    CHECK_FALSE(player.play());
    CHECK_FALSE(player.seek(1));
    CHECK_FALSE(player.load(kData / "missing.flac"));
    CHECK_FALSE(player.load(fs::path(TEST_DATA_DIR) / ".." / "main.cpp"));
    REQUIRE(player.load(kData / "tone.flac"));
    CHECK_FALSE(player.seek(std::numeric_limits<double>::quiet_NaN()));
    CHECK(player.seek(-5));
    CHECK(player.seek(1e300));
}

TEST_CASE("opens file names in any language") {
    const auto copy = fs::temp_directory_path() / u8"lazy Björk 坂本龍一.flac";
    fs::copy_file(kData / "tone.flac", copy, fs::copy_options::overwrite_existing);
    {
        Player player(Player::Output::None);
        CHECK(player.load(copy));
    }
    fs::remove(copy);
}
