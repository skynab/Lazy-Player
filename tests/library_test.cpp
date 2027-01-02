#include <SQLiteCpp/SQLiteCpp.h>
#include <doctest/doctest.h>

#include <fileref.h>
#include <tbytevector.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <thread>

#include "core/artwork.h"
#include "core/library.h"
#include "core/lyrics.h"
#include "core/playlist_file.h"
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

TEST_CASE("a song can be read many times at once") {
    Music music;
    const auto path = music.add("a.flac");
    std::atomic<int> failed = 0;
    {
        std::vector<std::thread> readers;
        for (int i = 0; i < 4; ++i)
            readers.emplace_back([&] {
                for (int n = 0; n < 100; ++n) failed += readTags(path).status != FileStatus::Ok;
            });
        for (auto& reader : readers) reader.join();
    }
    CHECK(failed.load() == 0);
}

TEST_CASE("a song that could not be read is tried again by the next scan") {
    Music music;
    const auto path = music.add("A/B/01 - One.mp3");
    const auto time = fs::last_write_time(path);
    std::string song;
    { std::ifstream in(path, std::ios::binary); song.assign(std::istreambuf_iterator<char>(in), {}); }
    // The size and the time stay the same, as when another program was keeping the song to itself.
    const auto write = [&](const std::string& bytes) {
        std::ofstream(path, std::ios::binary) << bytes;
        fs::last_write_time(path, time);
    };
    write(std::string(song.size(), 'x'));
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    CHECK(reasons(library) == std::vector<std::string>{"unreadable"});

    auto result = library.scan();
    CHECK(result.unchanged == 1);  // still no good
    CHECK(result.updated == 0);
    CHECK(reasons(library) == std::vector<std::string>{"unreadable"});

    write(song);
    result = library.scan();
    CHECK(result.updated == 1);
    CHECK(result.unchanged == 0);
    const auto left = reasons(library);
    CHECK(std::ranges::find(left, "unreadable") == left.end());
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

namespace {
std::string titles(const std::vector<PlaylistItem>& items) {
    std::string out;
    for (const auto& item : items) out += item.track.title;
    return out;
}
}  // namespace

TEST_CASE("playlists and favourites can be edited, and outlast their folder") {
    Music music;
    for (const char* name : {"a", "b", "c"}) music.add(std::string(name) + ".mp3", {{"TITLE", name}, {"ARTIST", "X"}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    std::vector<std::int64_t> ids;
    for (const auto& t : library.tracks(0, 10)) ids.push_back(t.id);
    REQUIRE(ids.size() == 3);

    const auto list = library.createPlaylist("Road trip");
    CHECK(library.addToPlaylist(list, {ids[0], ids[1], ids[2], ids[0], 999}));
    CHECK_FALSE(library.addToPlaylist(77, {ids[0]}));
    auto items = library.playlistItems(list);
    REQUIRE(titles(items) == "abca");
    CHECK(library.moveInPlaylist(list, items[3].id, items[0].id));
    CHECK(titles(library.playlistItems(list)) == "aabc");
    CHECK(library.moveInPlaylist(list, items[0].id, 0));
    CHECK(titles(library.playlistItems(list)) == "abca");
    CHECK_FALSE(library.moveInPlaylist(list, 999, 0));
    CHECK_FALSE(library.moveInPlaylist(list, items[0].id, 999));
    CHECK(library.removeFromPlaylist(list, items[1].id));
    CHECK_FALSE(library.removeFromPlaylist(list, items[1].id));
    CHECK(library.renamePlaylist(list, "Holiday"));
    CHECK(library.playlist(list)->name == "Holiday");
    CHECK(library.playlist(list)->tracks == 3);

    CHECK(library.setFavourite(ids[1], true));
    CHECK(library.setFavourite(ids[1], true));
    CHECK(library.setFavourite(ids[2], true));
    CHECK_FALSE(library.setFavourite(999, true));
    REQUIRE(library.favourites().size() == 2);
    CHECK(library.favourites()[0].title == "c");
    CHECK(library.setFavourite(ids[2], false));

    library.removeFolder(library.folders()[0]);
    CHECK(library.playlistItems(list).empty());
    CHECK(library.favourites().empty());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    CHECK(library.playlistItems(list).size() == 3);
    REQUIRE(library.favourites().size() == 1);
    CHECK(library.favourites()[0].title == "b");

    CHECK(library.deletePlaylist(list));
    CHECK_FALSE(library.deletePlaylist(list));
    CHECK(library.playlists().empty());
}

TEST_CASE("a library from an earlier version gains playlists and keeps its music") {
    Music music;
    music.add("a.mp3", {{"TITLE", "a"}});
    {
        Library library(music.database());
        REQUIRE(library.addFolder(music.root));
        library.scan();
    }
    {
        SQLite::Database db(toUtf8(music.database()), SQLite::OPEN_READWRITE);
        db.exec("DROP TABLE playlist_items; DROP TABLE playlists; DROP TABLE favourites; DROP TABLE loudness;"
                " DROP TABLE plays; DROP TABLE settings; DROP TABLE found_covers; DROP TABLE file_changes; PRAGMA user_version = 1;");
    }
    Library library(music.database());
    CHECK(library.counts().tracks == 1);
    CHECK(library.createPlaylist("New") > 0);
}

TEST_CASE("reads M3U files from any system and matches them to the library") {
    const auto entries = readM3u("\xEF\xBB\xBF#EXTM3U\r\n#EXTINF:12,x\r\n  C:\\Old PC\\Music\\Ann\\One\\01 - a.mp3 \r\n\r\n"
                                 "../Ann/Two/01 - a.mp3\nfile:///home/me/Bj%C3%B6rk/Hunter.flac\nhttp://radio.example/live\nmissing.mp3");
    REQUIRE(entries.size() == 4);
    CHECK(entries[0] == "C:\\Old PC\\Music\\Ann\\One\\01 - a.mp3");
    const std::vector<std::string> library{"D:/M/Ann/Two/01 - a.mp3", "D:/M/Ann/One/01 - A.MP3", toUtf8(fs::path(u8"/m/björk/Hunter.flac"))};
    CHECK(matchPaths(entries, library) == std::vector<int>{1, 0, 2, -1});
    CHECK(readM3u("Bj\xF6rk.mp3").at(0) == toUtf8(fs::path(u8"Björk.mp3")));  // an old Windows file
    CHECK(readM3u("").empty());
    CHECK(matchPaths({"", "..", "/"}, library) == std::vector<int>{-1, -1, -1});

    TrackSummary track;
    track.title = "Line\nbreak";
    track.artist = "X";
    track.path = library[0];
    track.durationMs = 1600;
    CHECK(writeM3u({track}) == "#EXTM3U\n#EXTINF:2,X - Line break\nD:/M/Ann/Two/01 - a.mp3\n");
    CHECK(readM3u(writeM3u({track})) == std::vector<std::string>{library[0]});
}

TEST_CASE("the library can be browsed by folder") {
    Music music;
    for (const char* name : {"loose.mp3", "Ann/b.mp3", "Ann/A.mp3", "Ann/One/01.mp3", "Ann/One/CD2/01.mp3", "ann b/x.mp3", "100%_/x.mp3"})
        music.add(name, {{"TITLE", name}});
    music.add(fs::path(u8"Björk 音楽") / "x.mp3");
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    const auto roots = library.musicFolders();
    REQUIRE(roots.size() == 1);
    CHECK(roots[0].name == toUtf8(music.root.filename()));
    CHECK(roots[0].tracks == 8);
    const auto names = [](const FolderContents& f) {
        std::string out;
        for (const auto& item : f.folders) out += item.name + ":" + std::to_string(item.tracks) + " ";
        for (const auto& t : f.tracks) out += toUtf8(fromUtf8(t.path).filename()) + " ";
        return out;
    };
    const auto id = roots[0].root;
    CHECK(names(library.folder(id, "")) == toUtf8(fs::path(u8"100%_:1 Ann:4 ann b:1 Björk 音楽:1 loose.mp3 ")));
    CHECK(names(library.folder(id, "Ann")) == "One:2 A.mp3 b.mp3 ");
    CHECK(library.folder(id, "Ann").folders[0].path == "Ann/One");
    CHECK(names(library.folder(id, "Ann/One/CD2")) == "01.mp3 ");
    CHECK(library.folder(id, "Ann", true).tracks.size() == 4);
    CHECK(library.folder(id, "Ann", true).folders.empty());
    CHECK(names(library.folder(id, "100%_")) == "x.mp3 ");
    for (const char* wrong : {"An", "Ann/", "..", "../..", "Ann/../Ann", "%", "/"}) CHECK(names(library.folder(id, wrong)).empty());
    CHECK(names(library.folder(99, "")).empty());
}

TEST_CASE("lyrics are read in every usual form") {
    const auto text = [](const std::vector<LyricLine>& lines) {
        std::string out;
        for (const auto& l : lines) out += std::to_string(std::lround(l.time * 100)) + "=" + l.text + "|";
        return out;
    };
    CHECK(text(parseLyrics("[ar:X]\r\n[00:12.50]Two\r\n[00:01]One\r\n[01:00.5][00:20:25] Chorus \r\nno time\r\n")) ==
          "100=One|1250=Two|2025=Chorus|6050=Chorus|");
    CHECK(text(parseLyrics("[offset:+500]\n[00:02.00]<00:02.00>By <00:02.50>word")) == "150=By word|");
    CHECK(text(parseLyrics("[offset:-500]\n[00:02.00]a < b")) == "250=a < b|");
    CHECK(text(parseLyrics("\n[Chorus]\nHello\n\nBye\n\n")) == "-100=[Chorus]|-100=Hello|-100=|-100=Bye|");
    CHECK(text(parseLyrics("caf\xE9")) == "-100=" + toUtf8(fs::path(u8"café")) + "|");
    for (const char* odd : {"", "[", "[]", "[:]", "[99:99]x", "[1:2", "[00:01.x]y", "<>", "[offset:]"}) CHECK_NOTHROW(parseLyrics(odd));

    Music music;
    const auto song = music.add("a.mp3", {{"TITLE", "a"}, {"LYRICS", "From the tag"}});
    CHECK(text(lyricsFor(song)) == "-100=From the tag|");
    { std::ofstream(music.root / "a.lrc") << "[00:01.00]From the file"; }
    CHECK(text(lyricsFor(song)) == "100=From the file|");
    CHECK(lyricsFor(music.add("b.flac")).empty());
    CHECK(lyricsFor(music.root / "missing.mp3").empty());
}

TEST_CASE("loudness is kept until the file changes") {
    Music music;
    for (const char* name : {"1", "2", "3"}) music.add(std::string("X/Y/") + name + ".mp3", {{"TITLE", name}, {"ARTIST", "X"}, {"ALBUM", "Y"}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    std::vector<std::int64_t> ids;
    for (const auto& t : library.tracks(0, 10)) ids.push_back(t.id);
    CHECK(library.unmeasured() == 3);
    const auto third = library.nextUnmeasured({ids[2], ids[0]});
    REQUIRE(third);
    CHECK(third->track == ids[2]);
    library.saveLoudness(*third, StoredLoudness{-10, 0.5});
    library.saveLoudness(*library.nextUnmeasured({ids[2], ids[0]}), StoredLoudness{-20, 0.9});
    library.saveLoudness(*library.nextUnmeasured({}), std::nullopt);  // silent
    CHECK_FALSE(library.nextUnmeasured({}));
    CHECK(library.unmeasured() == 0);
    CHECK(library.trackLoudness(ids[2])->lufs == -10);
    CHECK_FALSE(library.trackLoudness(ids[1]));
    const auto album = library.albumLoudness(ids[1]);
    REQUIRE(album);
    CHECK(album->lufs == doctest::Approx(-12.6).epsilon(0.01));
    CHECK(album->peak == 0.9);
    std::ofstream(music.root / "X/Y/3.mp3", std::ios::binary | std::ios::app) << "changed";
    library.scan();
    CHECK(library.unmeasured() == 1);
    CHECK_FALSE(library.trackLoudness(ids[2]));
}

TEST_CASE("the history lists the latest and the most played") {
    Music music;
    for (const char* name : {"a", "b"}) music.add(std::string(name) + ".mp3", {{"TITLE", name}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    std::vector<std::int64_t> ids;
    for (const auto& t : library.tracks(0, 10)) ids.push_back(t.id);
    library.recordPlay(ids[0], 100);
    library.recordPlay(ids[0], 200);
    library.recordPlay(ids[1], 300);
    library.recordPlay(-1, 400);
    REQUIRE(library.recentlyPlayed(10).size() == 2);
    CHECK(library.recentlyPlayed(10)[0].track.title == "b");
    CHECK(library.recentlyPlayed(1).size() == 1);
    CHECK(library.mostPlayed(10)[0].track.title == "a");
    CHECK(library.mostPlayed(10)[0].times == 2);
    CHECK(library.mostPlayed(10)[0].last == 200);
    library.clearHistory();
    CHECK(library.recentlyPlayed(10).empty());
    CHECK(library.setting("x").empty());
    library.saveSetting("x", "1");
    library.saveSetting("x", "2");
    CHECK(library.setting("x") == "2");
}

TEST_CASE("a found cover is used until the album has its own") {
    Music music;
    const auto song = music.add("X/Y/1.mp3", {{"TITLE", "1"}, {"ARTIST", "X"}, {"ALBUM", "Y"}});
    Library library(music.database());
    REQUIRE(library.addFolder(music.root));
    library.scan();
    REQUIRE(library.albumsWithoutCover().size() == 1);
    const auto id = library.albums()[0].id;
    CHECK_FALSE(library.setFoundCover(id, "not a picture"));
    CHECK_FALSE(library.setFoundCover(999, picture(50, 10)));
    REQUIRE(library.setFoundCover(id, picture(50, 10)));
    const auto found = library.albums()[0].artwork;
    CHECK_FALSE(library.artwork(found).empty());
    CHECK(library.albumsWithoutCover().empty());
    CHECK(library.albumsWithFoundCover().size() == 1);
    library.scan();
    CHECK(library.albums()[0].artwork == found);
    REQUIRE(library.setFoundCover(id, picture(60, 200)));  // a better one
    const auto better = library.albums()[0].artwork;
    CHECK(better != found);

    // It comes back with the folder, and when the file changes.
    library.removeFolder(library.folders()[0]);
    REQUIRE(library.addFolder(music.root));
    library.scan();
    CHECK(library.artwork(library.albums()[0].artwork).size() > 0);
    Music::tag(song, {{"TITLE", "changed"}, {"ARTIST", "X"}, {"ALBUM", "Y"}});
    library.scan();
    CHECK(library.albumsWithFoundCover().size() == 1);

    CHECK(library.removeFoundCover(library.albums()[0].id));
    CHECK(library.albums()[0].artwork.empty());
    REQUIRE(library.setFoundCover(library.albums()[0].id, picture(50, 10)));
    std::ofstream(music.root / "X/Y/folder.png", std::ios::binary) << picture(40, 99);
    library.scan();
    CHECK(library.albumsWithFoundCover().empty());
    CHECK_FALSE(library.albums()[0].artwork.empty());
    CHECK_FALSE(library.setFoundCover(999, picture(50, 10)));
}
