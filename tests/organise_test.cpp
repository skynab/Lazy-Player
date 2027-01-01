#include <doctest/doctest.h>

#include <algorithm>

#include "core/grouping.h"
#include "core/guess.h"
#include "core/text.h"

using namespace lazy;

static PathGuess guess(const char8_t* path) { return guessFromPath(std::filesystem::path(path)); }

TEST_CASE("names match despite case, spacing and quote style") {
    CHECK(matchKey("  The  BEATLES ") == "the beatles");
    CHECK(matchKey("Don\u2019t") == matchKey("DON'T"));
    CHECK(matchKey("BJÖRK") == "björk");
    CHECK(matchKey("КИНО") == "кино");
    CHECK(matchKey("ΆΣΜΑ") == "άσμα");
    CHECK(matchKey("DVOŘÁK ŽŁ") == "dvořák žł");
    CHECK(sortKey("The Beatles") == "beatles");
    CHECK(sortKey("The") == "the");
}

TEST_CASE("text in old encodings is repaired or reported") {
    CHECK(repairText("BjÃ¶rk") == "Björk");
    CHECK(repairText("Björk") == "Björk");
    CHECK(repairText("Don\u0092t") == "Don\u2019t");
    CHECK(repairText("坂本龍一") == "坂本龍一");
    CHECK(looksGarbled("Êèíî"));
    CHECK_FALSE(looksGarbled("Mötley Crüe"));
    CHECK_FALSE(looksGarbled("Кино"));
    CHECK(decodeUtf8("a\xFFz") == U"a\uFFFDz");
    CHECK(decodeUtf8("\xC0\x80") == U"\uFFFD\uFFFD");
    CHECK(decodeUtf8("\xE5\x9D") == U"\uFFFD\uFFFD");
}

TEST_CASE("names are guessed from folders and file names") {
    auto g = guess(u8"Pink Floyd/The Wall/CD2/03 - Hey You.mp3");
    CHECK(g.artist == "Pink Floyd");
    CHECK(g.album == "The Wall");
    CHECK(g.title == "Hey You");
    CHECK(g.disc == 2);
    CHECK(g.track == 3);

    g = guess(u8"Blur - Parklife/01_girls_and_boys.mp3");
    CHECK(g.artist == "Blur");
    CHECK(g.album == "Parklife");
    CHECK(g.title == "girls and boys");

    g = guess(u8"Queen/Queen - Jazz/1-07 Queen - Bicycle Race.flac");
    CHECK(g.album == "Jazz");
    CHECK(g.title == "Bicycle Race");
    CHECK(g.disc == 1);
    CHECK(g.track == 7);

    g = guess(u8"Nena - 99 Luftballons.mp3");
    CHECK(g.artist == "Nena");
    CHECK(g.title == "99 Luftballons");
    CHECK(g.album.empty());

    CHECK(guess(u8"A/B/99 Luftballons.mp3").title == "99 Luftballons");
    CHECK(guess(u8"A/B/7 Rings.mp3").title == "7 Rings");
    CHECK(guess(u8"坂本龍一/千のナイフ/01 千のナイフ.mp3").artist == "坂本龍一");
}

TEST_CASE("disc numbers are taken from album titles") {
    const auto take = [](std::string album) {
        const int disc = takeDiscSuffix(album);
        return album + "|" + std::to_string(disc);
    };
    CHECK(take("The Wall (Disc 2)") == "The Wall|2");
    CHECK(take("The Wall [CD1]") == "The Wall|1");
    CHECK(take("The Wall, Disc 1") == "The Wall|1");
    CHECK(take("The Wall") == "The Wall|0");
    CHECK(take("Disc 1") == "Disc 1|0");
}

static TrackTags track(int id, const char* folder, const char* album, const char* albumArtist,
                       const char* artist, int year = 0) {
    return {id, folder, album, albumArtist, artist, year, false};
}

TEST_CASE("one artist makes one album, whatever the spelling") {
    const auto albums = groupAlbums({track(1, "a", "Jazz", "", "Queen", 1978),
                                     track(2, "a", "JAZZ ", "", "queen", 1978),
                                     track(3, "b", "Jazz", "Queen", "Queen", 1991)});
    REQUIRE(albums.size() == 1);
    CHECK(albums[0].title == "Jazz");
    CHECK(albums[0].artist == "Queen");
    CHECK(albums[0].year == 1978);
    CHECK_FALSE(albums[0].compilation);
}

TEST_CASE("guest singers do not split an album") {
    const auto albums = groupAlbums({track(1, "a", "Demon Days", "", "Gorillaz"),
                                     track(2, "a", "Demon Days", "", "Gorillaz feat. De La Soul"),
                                     track(3, "a", "Demon Days", "", "Shaun Ryder")});
    REQUIRE(albums.size() == 1);
    CHECK(albums[0].artist == "Gorillaz");
    CHECK(albums[0].tracks.size() == 3);
}

TEST_CASE("an album artist on some tracks applies to the whole album") {
    const auto albums = groupAlbums({track(1, "a", "Duets", "Sinatra", "Sinatra & Bono"),
                                     track(2, "a", "Duets", "", "Sinatra & Streisand")});
    REQUIRE(albums.size() == 1);
    CHECK(albums[0].artist == "Sinatra");
}

TEST_CASE("compilations stay whole, and apart from each other") {
    const auto albums = groupAlbums({track(1, "a", "Hits", "", "One"), track(2, "a", "Hits", "", "Two"),
                                     track(3, "a", "Hits", "", "Three"), track(4, "b", "Hits", "", "Four"),
                                     track(5, "b", "Hits", "", "Five")});
    REQUIRE(albums.size() == 2);
    for (const auto& album : albums) {
        CHECK(album.artist == kVariousArtists);
        CHECK(album.compilation);
    }
}

TEST_CASE("different artists can share an album title, and untitled tracks have no album") {
    const auto albums = groupAlbums({track(1, "a", "Greatest Hits", "", "Queen"),
                                     track(2, "b", "Greatest Hits", "", "ABBA"), track(3, "c", "", "", "X")});
    CHECK(albums.size() == 2);
}
