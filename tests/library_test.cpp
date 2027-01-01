#include <doctest/doctest.h>

#include <fileref.h>
#include <tbytevector.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

#include "core/artwork.h"
#include "core/library.h"
#include "core/tags.h"
#include "core/text.h"

using namespace lazy;
namespace fs = std::filesystem;

namespace {

const fs::path kData = TEST_DATA_DIR;
using Tags = std::map<std::string, std::string>;

// An uncompressed BMP picture of one colour.
std::string picture(int size, unsigned char shade) {
    const auto u32 = [](std::uint32_t v) {
        std::string s;
        for (int i = 0; i < 4; ++i) s += static_cast<char>(v >> (8 * i));
        return s;
    };
    const auto row = static_cast<std::size_t>((size * 3 + 3) / 4 * 4);
    const auto bytes = static_cast<std::uint32_t>(row * static_cast<std::size_t>(size));
    const auto side = static_cast<std::uint32_t>(size);
    return "BM" + u32(54 + bytes) + u32(0) + u32(54) + u32(40) + u32(side) + u32(side) +
           std::string("\x01\x00\x18\x00", 4) + u32(0) + u32(bytes) + u32(0) + u32(0) + u32(0) + u32(0) +
           std::string(bytes, static_cast<char>(shade));
}

// A music folder that is deleted after the test.
struct Music {
    fs::path base, root;

    Music() {
        static int next = 0;
        base = fs::temp_directory_path() /
               ("lazy-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
                "-" + std::to_string(next++));
        root = base / u8"Müsic 音楽";
        fs::create_directories(root);
    }
    ~Music() {
        std::error_code ignored;
        fs::remove_all(base, ignored);
    }
    fs::path add(const fs::path& name, const Tags& tags = {}) const {
        const auto path = root / name;
        fs::create_directories(path.parent_path());
        fs::copy_file(kData / ("short" + name.extension().string()), path, fs::copy_options::overwrite_existing);
        tag(path, tags);
        return path;
    }
    static void tag(const fs::path& path, const Tags& tags) {
        if (tags.empty()) return;
        TagLib::FileRef file(path.c_str());
        TagLib::PropertyMap properties;
        for (const auto& [key, value] : tags)
            properties.replace(key, TagLib::String(value, TagLib::String::UTF8));
        file.setProperties(properties);
        REQUIRE(file.save());
    }
    fs::path database() const { return base / "library.db"; }
};

std::vector<std::string> reasons(const Library& library) {
    std::vector<std::string> out;
    for (const auto& item : library.needsAttention()) out.push_back(item.reason);
    return out;
}

}  // namespace

TEST_CASE("reads tags from every supported format") {
    Music music;
    Library library(music.database());
    int number = 0;
    for (const char* ext : {".mp3", ".flac", ".wav", ".ogg", ".opus", ".m4a", ".wma"}) {
        CAPTURE(std::string(ext));
        ++number;
        const auto path = music.add("x" + std::string(ext),
                                    {{"TITLE", "Jóga"}, {"ARTIST", "Björk"}, {"ALBUM", "Homogenic"},
                                     {"ALBUMARTIST", "Björk"}, {"DATE", "1997"},
                                     {"TRACKNUMBER", std::to_string(number)}, {"DISCNUMBER", "1"}});
        const auto tags = readTags(path);
        CHECK(tags.status == FileStatus::Ok);
        CHECK(tags.title == "Jóga");
        CHECK(tags.artists == std::vector<std::string>{"Björk"});
        CHECK(tags.albumArtist == "Björk");
        CHECK(tags.year == 1997);
        CHECK(tags.track == number);
        CHECK(tags.durationMs == doctest::Approx(1000).epsilon(0.1));
    }
    REQUIRE(library.addFolder(music.root));
    library.scan();
    const auto albums = library.albums();
    REQUIRE(albums.size() == 1);
    CHECK(albums[0].tracks == 7);
    CHECK(library.needsAttention().empty());
}

TEST_CASE("a second scan opens only new and changed files, and keeps ids") {
    Music music;
    const auto one = music.add("A/B/01 - One.mp3");
    const auto two = music.add("A/B/02 - Two.mp3");
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    auto result = library.scan();
    CHECK(result.added == 2);
    const auto album = library.albums().at(0).id;
    const auto first = library.albumTracks(album).at(0).id;

    result = library.scan();
    CHECK(result.unchanged == 2);
    CHECK(result.added + result.updated + result.missing == 0);

    Music::tag(one, {{"TITLE", "Changed"}, {"ARTIST", "A"}, {"ALBUM", "B"}, {"TRACKNUMBER", "1"}});
    fs::last_write_time(one, fs::last_write_time(one) + std::chrono::seconds(5));
    music.add("A/B/03 - Three.mp3");
    result = library.scan();
    CHECK(result.updated == 1);
    CHECK(result.added == 1);
    CHECK(result.unchanged == 1);
    REQUIRE(library.albums().size() == 1);
    CHECK(library.albums()[0].id == album);
    const auto tracks = library.albumTracks(album);
    REQUIRE(tracks.size() == 3);
    CHECK(tracks[0].id == first);
    CHECK(tracks[0].title == "Changed");
}

TEST_CASE("missing files and drives are kept as unavailable, then return") {
    Music music;
    music.add("A/B/01 - One.mp3");
    const auto two = music.add("A/B/02 - Two.mp3");
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    fs::remove(two);
    CHECK(library.scan().missing == 1);
    CHECK(library.counts().tracks == 2);
    CHECK(library.counts().unavailable == 1);

    const auto away = music.base / "unplugged";
    fs::rename(music.root, away);
    CHECK(library.scan().offlineFolders.size() == 1);
    CHECK(library.counts().unavailable == 2);
    CHECK(library.albums().size() == 1);
    fs::rename(away, music.root);
    library.scan();
    CHECK(library.counts().unavailable == 1);
}

TEST_CASE("multi-disc sets are joined in order") {
    Music music;
    music.add("Pink Floyd/The Wall/CD2/01 - Hey You.mp3");
    music.add("Pink Floyd/The Wall/CD1/02 - The Thin Ice.mp3");
    music.add("Pink Floyd/The Wall/CD1/01 - In the Flesh.mp3");
    music.add("other/a.mp3", {{"TITLE", "Vera"}, {"ARTIST", "Pink Floyd"}, {"ALBUM", "The Wall (Disc 2)"},
                              {"TRACKNUMBER", "2/13"}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    REQUIRE(library.albums().size() == 1);
    CHECK(library.albums()[0].discs == 2);
    std::string order;
    for (const auto& t : library.albumTracks(library.albums()[0].id)) order += t.title + ";";
    CHECK(order == "In the Flesh;The Thin Ice;Hey You;Vera;");
}

TEST_CASE("problem files are reported and do not stop a scan") {
    Music music;
    std::ofstream(music.root / "broken.mp3") << "not music";
    std::ofstream(music.root / "empty.flac");
    std::ofstream(music.root / "bought.m4p") << "x";
    std::ofstream(music.root / "._hidden.mp3") << "x";
    std::ofstream(music.root / "notes.txt") << "x";
    music.add("g.mp3", {{"TITLE", "Êèíî"}, {"ARTIST", "A"}, {"ALBUM", "B"}});
    const Tags same{{"TITLE", "S"}, {"ARTIST", "A"}, {"ALBUM", "C"}, {"TRACKNUMBER", "1"}};
    music.add("d1.mp3", same);
    music.add("d2.mp3", same);
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    CHECK(library.scan().found == 6);
    CHECK(reasons(library) ==
          std::vector<std::string>{"duplicate", "garbled", "protected", "unreadable", "unreadable"});
}

TEST_CASE("covers come from tags first, then from image files") {
    Music music;
    const auto tagged = music.add("A/Inside/01 - a.mp3");
    {
        TagLib::FileRef file(tagged.c_str());
        const auto image = picture(900, 200);
        TagLib::VariantMap cover;
        cover["data"] = TagLib::ByteVector(image.data(), static_cast<unsigned int>(image.size()));
        cover["pictureType"] = TagLib::String("Front Cover");
        cover["mimeType"] = TagLib::String("image/bmp");
        file.setComplexProperties("PICTURE", {cover});
        REQUIRE(file.save());
    }
    music.add("A/Beside/CD1/01 - b.mp3");
    music.add("A/None/01 - c.mp3");
    std::ofstream(music.root / "A/Beside/folder.jpg", std::ios::binary) << *makeThumbnail(picture(50, 90));
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    std::map<std::string, AlbumSummary> albums;
    for (const auto& album : library.albums()) albums[album.title] = album;
    CHECK_FALSE(albums["Inside"].artwork.empty());
    CHECK_FALSE(albums["Beside"].artwork.empty());
    CHECK(albums["None"].artwork.empty());
    CHECK(library.artwork(albums["Inside"].artwork).starts_with("\xFF\xD8"));

    // A cover added later is noticed even though no music changed.
    std::ofstream(music.root / "A/None/cover.jpg", std::ios::binary) << *makeThumbnail(picture(50, 30));
    library.scan();
    CHECK(library.artwork(library.album(albums["None"].id)->artwork).starts_with("\xFF\xD8"));
    CHECK_FALSE(makeThumbnail("not an image"));
}

TEST_CASE("search ignores accents and accepts any characters") {
    Music music;
    music.add("a.mp3", {{"TITLE", "Jóga"}, {"ARTIST", "Björk"}, {"ALBUM", "Homogenic"}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    CHECK(library.search("bjork jog").size() == 1);
    CHECK(library.search("homo").size() == 1);
    CHECK(library.search("nothing").empty());
    for (const char* odd : {"", "\"", "a\" OR \"b", "*", "AND", "title:x", "'; DROP TABLE tracks; --"})
        CHECK_NOTHROW(library.search(odd));
    CHECK(library.counts().tracks == 1);
}

TEST_CASE("overlapping folders do not repeat tracks") {
    Music music;
    music.add("A/B/01 - One.mp3");
    music.add("C/D/01 - Two.mp3");
    Library library(music.database());
    CHECK_FALSE(library.addFolder(music.root / "missing"));
    REQUIRE(library.addFolder(music.root / "A"));
    library.scan();
    REQUIRE(library.addFolder(music.root));
    REQUIRE(library.addFolder(music.root / "C"));
    CHECK(library.folders().size() == 1);
    const auto result = library.scan();
    CHECK(result.unchanged == 1);
    CHECK(result.added == 1);
    CHECK(library.counts().tracks == 2);
}

TEST_CASE("scanning never changes the music files") {
    Music music;
    const auto path = music.add("A/B/01 - One.mp3", {{"TITLE", "BjÃ¶rk"}});
    const auto read = [&] {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    const auto before = read();
    const auto time = fs::last_write_time(path);
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    CHECK(read() == before);
    CHECK(fs::last_write_time(path) == time);
}

TEST_CASE("browses by artist and genre, and looks up tracks in order") {
    Music music;
    music.add("1.mp3", {{"TITLE", "b"}, {"ARTIST", "Solo"}, {"ALBUM", "X"}, {"GENRE", "Rock"}});
    music.add("2.mp3", {{"TITLE", "A"}, {"ARTIST", "Guest"}, {"ALBUMARTIST", "Solo"}, {"ALBUM", "X"}});
    music.add("3.mp3", {{"TITLE", "c"}, {"ARTIST", "Other"}, {"ALBUM", "Y"}, {"GENRE", "Jazz"}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    std::map<std::string, ArtistSummary> artists;
    for (const auto& artist : library.artists()) artists[artist.name] = artist;
    REQUIRE(artists.size() == 3);
    CHECK(artists["Solo"].albums == 1);
    CHECK(artists["Guest"].albums == 0);
    REQUIRE(library.artistAlbums(artists["Guest"].id).size() == 1);
    CHECK(library.artistAlbums(artists["Guest"].id)[0].title == "X");
    CHECK(library.artistTracks(artists["Guest"].id).size() == 1);
    REQUIRE(library.genres().size() == 2);
    CHECK(library.genreAlbums(library.genres()[0].id).at(0).title == "Y");

    const auto all = library.tracks(0, 10);
    REQUIRE(all.size() == 3);
    CHECK(all[0].title == "A");
    CHECK(all[1].title == "b");
    CHECK(library.tracks(2, 10).size() == 1);
    const auto chosen = library.tracksById({all[2].id, 9999, all[0].id, all[2].id});
    REQUIRE(chosen.size() == 3);
    CHECK(chosen[0].title == "c");
    CHECK(chosen[1].title == "A");
    CHECK_FALSE(library.album(9999));
}

TEST_CASE("a folder can be removed, and a stopped scan continues later") {
    Music music;
    music.add("A/B/01 - One.mp3");
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    CHECK(library.scan([](int, int) { return false; }).stopped);
    CHECK(library.scan().unchanged == 1);
    CHECK(library.albums().size() == 1);
    library.removeFolder(library.folders().at(0));
    CHECK(library.folders().empty());
    CHECK(library.counts().tracks == 0);
    CHECK(library.counts().albums == 0);
    CHECK(fs::exists(music.root / "A/B/01 - One.mp3"));
}
