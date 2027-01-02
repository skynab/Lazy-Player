#include <doctest/doctest.h>

#include <fileref.h>
#include <tpropertymap.h>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <set>
#include <string>

#include "core/files.h"
#include "core/guess.h"
#include "core/health.h"
#include "core/text.h"

using namespace lazy;
namespace fs = std::filesystem;

namespace {

const fs::path kData = TEST_DATA_DIR;
using Tags = std::map<std::string, std::string>;
const Cancel kGoOn = false;

// A music folder and its library, deleted after the test.
struct Music {
    fs::path base, root;
    std::unique_ptr<Library> library;

    Music() {
        static int next = 0;
        base = fs::temp_directory_path() /
               ("lazy-health-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(next++));
        root = base / u8"Müsic 音楽";
        fs::create_directories(root);
        library = std::make_unique<Library>(base / "library.db");
    }
    ~Music() {
        library.reset();
        std::error_code ignored;
        fs::remove_all(base, ignored);
    }
    fs::path add(const std::string& name, const Tags& tags = {}) const {
        const auto path = root / fromUtf8(name);
        fs::create_directories(path.parent_path());
        fs::copy_file(kData / ("short" + path.extension().string()), path);
        if (!tags.empty()) {
            TagLib::FileRef file(path.c_str());
            TagLib::PropertyMap properties;
            for (const auto& [key, value] : tags) properties.replace(key, TagLib::String(value, TagLib::String::UTF8));
            file.setProperties(properties);
            REQUIRE(file.save());
        }
        return path;
    }
    void write(const std::string& name, const std::string& text = "x") const {
        fs::create_directories((root / fromUtf8(name)).parent_path());
        writeFile(root / fromUtf8(name), text);
    }
    void scan() const {
        library->addFolder(root);
        library->scan();
    }
    // Every file and its contents, so that two moments can be compared.
    std::map<std::string, std::string> all() const {
        std::map<std::string, std::string> out;
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            auto name = toUtf8(entry.path().lexically_relative(root));
            std::ranges::replace(name, '\\', '/');
            out[name] = entry.is_directory() ? "folder" : readFile(entry.path());
        }
        return out;
    }
    std::set<std::string> names() const {
        std::set<std::string> out;
        for (const auto& [name, contents] : all())
            if (contents != "folder") out.insert(name);
        return out;
    }
    WorkResult apply(const FilePlan& plan) const {
        auto result = applyPlan(*library, plan);
        library->scan();
        return result;
    }
    WorkResult undo() const {
        auto result = undoLast(*library);
        library->scan();
        return result;
    }
};

Tags song(const char* title, const char* artist, const char* album, const char* track, Tags more = {}) {
    more.insert({{"TITLE", title}, {"ARTIST", artist}, {"ALBUM", album}, {"TRACKNUMBER", track}});
    return more;
}
using Names = std::set<std::string>;

}  // namespace

TEST_CASE("names are made safe for every system") {
    CHECK(safeName("AC/DC: Live?") == "AC-DC- Live");
    CHECK(safeName("...And Justice for All.") == "And Justice for All");
    CHECK(safeName("..") == "Untitled");
    CHECK(safeName("../../etc") == "-..-etc");
    CHECK(safeName("Con") == "_Con");
    CHECK(safeName("com1.x") == "_com1.x");
    CHECK(safeName("Jóga  \"x\" <y>") == "Jóga 'x' (y)");
    CHECK(decodeUtf8(safeName(std::string(300, 'a'))).size() == 80);
}

TEST_CASE("duplicates are put aside, lists use the copy that stays, and undo brings them back") {
    Music m;
    m.add("A/B/01 - S.mp3", song("S", "A", "B", "1"));
    fs::copy_file(m.root / "A/B/01 - S.mp3", m.root / "A/B/01 - S (1).mp3");
    m.add("A/B/S.flac", song("S", "A", "B", "1"));
    m.add("A/B/02 - T.mp3", song("T", "A", "B", "2"));
    m.scan();
    const auto before = m.all();
    auto& l = *m.library;
    const auto copy = l.trackIds({toUtf8(m.root / "A" / "B" / "01 - S (1).mp3")}).at(0);
    const auto list = l.createPlaylist("P");
    l.addToPlaylist(list, {copy});
    l.setFavourite(copy, true);

    auto plan = planDuplicates(l, kGoOn);
    REQUIRE(plan.items.size() == 2);
    CHECK(m.all() == before);  // looking changes nothing
    CHECK(plan.items[0].sure);
    CHECK(fromUtf8(plan.items[0].from).filename() == "01 - S (1).mp3");
    CHECK(fromUtf8(plan.items[0].to).filename() == "01 - S.mp3");
    CHECK_FALSE(plan.items[1].sure);  // the same song, but another file
    CHECK(fromUtf8(plan.items[1].to).filename() == "S.flac");

    const auto result = m.apply(plan);
    CHECK(result.done == 2);
    CHECK(result.failed.empty());
    CHECK(l.counts().tracks == 2);
    CHECK(l.counts().unavailable == 0);
    REQUIRE(l.playlistItems(list).size() == 1);
    CHECK(fromUtf8(l.playlistItems(list)[0].track.path).filename() == "S.flac");
    REQUIRE(l.favourites().size() == 1);
    CHECK(fs::exists(m.root / kRemovedFolder / "A/B/01 - S (1).mp3"));

    CHECK(m.undo().done == 2);
    CHECK(m.all() == before);
    CHECK(l.counts().tracks == 4);
    CHECK(l.lastBatch().empty());
}

TEST_CASE("exact copies are found without tags, but equal silent tracks are not copies") {
    Music m;
    m.add("A/B/01 - S.mp3");
    m.add("A/B/01 - S (1).mp3");
    m.add("A/B/02 - Silence.mp3");
    m.add("A/B/03 - Silence.mp3");
    m.scan();
    const auto plan = planDuplicates(*m.library, kGoOn);
    REQUIRE(plan.items.size() == 1);
    CHECK(plan.items[0].sure);
    CHECK(fromUtf8(plan.items[0].from).filename() == "01 - S (1).mp3");
}

TEST_CASE("a duplicate is not removed if its other copy has gone or changed") {
    Music m;
    const auto one = m.add("A/B/S.mp3", song("S", "A", "B", "1"));
    const auto two = m.root / "A/B/S copy.mp3";
    fs::copy_file(one, two);
    m.scan();
    const auto plan = planDuplicates(*m.library, kGoOn);
    REQUIRE(plan.items.size() == 1);
    {
        std::fstream file(one, std::ios::in | std::ios::out | std::ios::binary);
        file.seekp(-10, std::ios::end);
        file << "zz";
    }
    CHECK(applyPlan(*m.library, plan).failed.size() == 1);
    fs::remove(one);
    CHECK(applyPlan(*m.library, plan).failed.size() == 1);
    CHECK(fs::exists(two));
    CHECK(m.library->lastBatch().empty());
}

TEST_CASE("only files that were put aside are deleted for good") {
    Music m;
    m.add("A/B/S.mp3", song("S", "A", "B", "1"));
    fs::copy_file(m.root / "A/B/S.mp3", m.root / "A/B/S copy.mp3");
    m.scan();
    m.apply(planDuplicates(*m.library, kGoOn));
    m.write(std::string(kRemovedFolder) + "/mine.txt");
    CHECK(deleteRemoved(*m.library).done == 1);
    CHECK(m.names() == Names{"A/B/S.mp3", std::string(kRemovedFolder) + "/mine.txt"});
    CHECK(m.library->lastBatch().empty());
}

TEST_CASE("organising moves songs with their covers and lyrics, and undo restores everything") {
    Music m;
    m.add("in/x/a.mp3", song("One/Two", "Ann", "First", "1", {{"DISCNUMBER", "1"}}));
    m.add("in/x/b.mp3", song("Three", "Ann", "First", "2", {{"DISCNUMBER", "2"}}));
    m.write("in/x/a.lrc", "words");
    m.write("in/x/folder.jpg", "not really");
    m.add("Ann/Second/old name.flac", song("Four", "Ann", "Second", "3"));
    m.write("Ann/Second/letter.doc");
    m.add("loose/no tags.mp3");
    m.scan();
    const auto before = m.all();
    auto& l = *m.library;
    const auto id = l.trackIds({toUtf8(m.root / "in" / "x" / "a.mp3")}).at(0);
    const auto list = l.createPlaylist("P");
    l.addToPlaylist(list, {id});

    const auto plan = planLayout(l, Layout::ArtistAlbum, true, kGoOn);
    CHECK(plan.items.size() == 3);
    CHECK(plan.leftOut == 1);
    CHECK(m.all() == before);
    std::map<std::int64_t, std::string> relocated;
    const auto result = applyPlan(l, plan, {}, [&](auto track, auto now, const auto& path) {
        CHECK(track == now);
        relocated[track] = path;
    });
    l.scan();
    CHECK(result.failed.empty());
    CHECK(m.names() == Names{"Ann/First/1-01 - One-Two.mp3", "Ann/First/1-01 - One-Two.lrc", "Ann/First/2-02 - Three.mp3",
                             "Ann/First/folder.jpg", "Ann/Second/03 - Four.flac", "Ann/Second/letter.doc", "loose/no tags.mp3"});
    CHECK_FALSE(fs::exists(m.root / "in"));
    CHECK(relocated.size() == 3);
    CHECK(l.counts().tracks == 4);
    CHECK(l.counts().unavailable == 0);
    REQUIRE(l.playlistItems(list).size() == 1);
    CHECK(l.playlistItems(list)[0].track.id == id);

    CHECK(planLayout(l, Layout::ArtistAlbum, true, kGoOn).items.empty());  // nothing left to do
    CHECK(m.undo().failed.empty());
    CHECK(m.all() == before);
    CHECK(l.playlistItems(list)[0].track.id == id);
}

TEST_CASE("organising never overwrites, and uses folders that are there in other capitals") {
    Music m;
    m.add("x/1.mp3", song("Same", "Ann", "First", "1"));
    m.add("y/2.mp3", song("Same", "Ann", "First", "1"));
    m.write("ann/FIRST/01 - Same.mp3.txt");
    m.scan();
    m.write("ann/FIRST/01 - Same.mp3", "someone else's");  // after the scan
    CHECK(m.apply(planLayout(*m.library, Layout::ArtistAlbum, true, kGoOn)).failed.empty());
    CHECK(m.names() == Names{"ann/FIRST/01 - Same.mp3.txt", "ann/FIRST/01 - Same.mp3", "ann/FIRST/01 - Same (2).mp3",
                             "ann/FIRST/01 - Same (3).mp3"});
    CHECK(readFile(m.root / "ann/FIRST/01 - Same.mp3") == "someone else's");

    // And when it appears between looking and doing.
    Music n;
    n.add("x/1.mp3", song("Same", "Ann", "First", "1"));
    n.scan();
    const auto plan = planLayout(*n.library, Layout::ArtistAlbum, true, kGoOn);
    n.write("Ann/First/01 - Same.mp3", "new");
    const auto result = applyPlan(*n.library, plan);
    CHECK(result.done == 0);
    CHECK(result.failed.size() == 1);
    CHECK(readFile(n.root / "Ann/First/01 - Same.mp3") == "new");
    CHECK(fs::exists(n.root / "x/1.mp3"));
}

TEST_CASE("albums that would be mixed together stay where they are") {
    Music m;
    for (const char* hits : {"h1", "h2"})
        for (const char* n : {"1", "2", "3"})
            m.add(std::string(hits) + "/" + n + ".mp3", song(n, (std::string(hits) + n).c_str(), "Greatest Hits", n));
    m.add("z/a.mp3", song("A", "Ann", "First", "1"));
    m.scan();
    REQUIRE(m.library->albums().size() == 3);
    for (const auto layout : {Layout::ArtistAlbum, Layout::Artist, Layout::Songs}) {
        const auto plan = planLayout(*m.library, layout, true, kGoOn);
        CHECK(plan.items.size() == 1);
        CHECK(plan.leftOut == 6);
    }
    m.apply(planLayout(*m.library, Layout::Songs, true, kGoOn));
    CHECK(fs::exists(m.root / "Ann - A.mp3"));
    CHECK(m.library->albums().size() == 3);
}

TEST_CASE("without new names, discs keep folders of their own") {
    Music m;
    m.add("w/CD1/a.mp3", song("A", "Ann", "Set", "1"));
    m.add("w/CD2/a.mp3", song("B", "Ann", "Set", "1"));
    m.write("w/cover.jpg");
    m.scan();
    m.apply(planLayout(*m.library, Layout::ArtistAlbum, false, kGoOn));
    CHECK(m.names().contains("Ann/Set/CD1/a.mp3"));
    CHECK(m.names().contains("Ann/Set/CD2/a.mp3"));
}

TEST_CASE("files can be renamed where they are, also only in capitals") {
    Music m;
    m.add("x/01 - song.mp3", song("Song", "Ann", "First", "1"));
    m.scan();
    CHECK(m.apply(planLayout(*m.library, Layout::Keep, true, kGoOn)).done == 1);
    CHECK(m.names() == Names{"x/01 - Song.mp3"});
    CHECK(m.library->counts().unavailable == 0);
    CHECK(m.undo().done == 1);
    CHECK(m.names() == Names{"x/01 - song.mp3"});
}

TEST_CASE("names are made the same in every format, and undo gives back the exact file information") {
    Music m;
    int n = 0;
    for (const char* ending : {".mp3", ".flac", ".ogg", ".opus", ".m4a", ".wma", ".wav"}) {
        CAPTURE(std::string(ending));
        const auto number = std::to_string(++n);
        m.add("good/" + number + ending, song("S", "The Beatles", "Help!", number.c_str(), {{"ALBUMARTIST", "The Beatles"}}));
        m.add("bad/" + number + ending, song("S", "beatles", "HELP", number.c_str(), {{"COMMENT", "keep me"}}));
    }
    m.add("good/extra.mp3", song("X", "The Beatles", "Help!", "20"));
    m.add("other/x.mp3", song("X", "Beat", "Help", "1"));
    m.scan();
    const auto plan = planNames(*m.library, kGoOn);
    REQUIRE(plan.items.size() == 2);
    CHECK(plan.items[0].from == "beatles");
    CHECK(plan.items[0].to == "The Beatles");
    CHECK_FALSE(plan.items[0].sure);
    CHECK(plan.items[0].files == 7);
    CHECK(plan.items[1].from == "HELP");
    CHECK(plan.items[1].to == "Help!");

    const auto result = m.apply(plan);
    CHECK(result.failed.empty());
    CHECK(result.done == 7);
    CHECK(m.library->artists().size() == 2);
    for (const auto& entry : fs::directory_iterator(m.root / "bad")) {
        CAPTURE(toUtf8(entry.path()));
        CHECK(readTagValues(entry.path(), "ARTIST") == std::vector<std::string>{"The Beatles"});
        CHECK(readTagValues(entry.path(), "COMMENT") == std::vector<std::string>{"keep me"});
    }
    CHECK(planNames(*m.library, kGoOn).items.empty());
    CHECK(m.undo().done == 7);
    for (const auto& entry : fs::directory_iterator(m.root / "bad")) {
        CHECK(readTagValues(entry.path(), "ARTIST") == std::vector<std::string>{"beatles"});
        CHECK(readTagValues(entry.path(), "ALBUM") == std::vector<std::string>{"HELP"});
    }
}

TEST_CASE("guessed names can be written into the files, so that these can be organised") {
    Music m;
    const auto path = m.add("Ann/First/07 - Song.mp3");
    m.scan();
    CHECK(planLayout(*m.library, Layout::Songs, true, kGoOn).leftOut == 1);
    CHECK(m.apply(planMissingTags(*m.library, kGoOn)).done == 1);
    const auto tags = readTags(path);
    CHECK(tags.title == "Song");
    CHECK(tags.artists == std::vector<std::string>{"Ann"});
    CHECK(tags.album == "First");
    CHECK(tags.track == 7);
    CHECK(m.library->needsAttention().empty());
    CHECK(planLayout(*m.library, Layout::Songs, true, kGoOn).items.size() == 1);
    CHECK(m.undo().done == 1);
    CHECK(readTags(path).title.empty());
}

TEST_CASE("covers are saved in folders or songs only where there is none") {
    // A white picture of one pixel, as a BMP.
    const std::string picture("BM\x3A\0\0\0\0\0\0\0\x36\0\0\0\x28\0\0\0\x01\0\0\0\x01\0\0\0\x01\0\x18\0\0\0\0\0\x04\0\0\0"
                              "\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\xFF\xFF\xFF\0", 58);
    Music m;
    int n = 0;
    for (const char* ending : {".mp3", ".flac", ".ogg", ".opus", ".m4a", ".wma"})
        m.add("x/" + std::to_string(++n) + ending, song("S", "Ann", "First", std::to_string(n).c_str()));
    m.add("mixed/1.mp3", song("S", "Bob", "Second", "1"));
    m.add("mixed/2.mp3", song("S", "Cat", "Third", "1", {{"ALBUMARTIST", "Cat"}}));
    m.scan();
    auto& l = *m.library;
    CHECK(planCovers(l, false, kGoOn).items.empty());
    for (const auto& album : l.albums()) REQUIRE(l.setFoundCover(album.id, picture));
    const auto before = m.names();

    const auto inFolders = planCovers(l, false, kGoOn);
    REQUIRE(inFolders.items.size() == 1);
    CHECK(inFolders.leftOut == 2);  // one picture cannot be right for both albums
    CHECK(m.apply(inFolders).done == 1);
    CHECK(fs::exists(m.root / "x/cover.jpg"));
    CHECK(planCovers(l, false, kGoOn).items.empty());
    CHECK(m.undo().done == 1);
    CHECK(m.names() == before);

    const auto inSongs = planCovers(l, true, kGoOn);
    CHECK(inSongs.items.size() == 3);
    const auto result = m.apply(inSongs);
    CHECK(result.failed.empty());
    CHECK(result.done == 8);
    for (const auto& entry : fs::directory_iterator(m.root / "x")) {
        CAPTURE(toUtf8(entry.path()));
        CHECK(readPicture(entry.path()));
        CHECK(readTags(entry.path()).title == "S");
    }
    CHECK(m.undo().done == 8);
    for (const auto& entry : fs::directory_iterator(m.root / "x")) CHECK_FALSE(readPicture(entry.path()));
}

TEST_CASE("songs that are gone can be forgotten, but not those on a drive that is away") {
    Music m;
    m.add("A/B/1.mp3");
    const auto gone = m.add("A/B/2.mp3");
    m.scan();
    fs::remove(gone);
    m.scan();
    const auto away = m.base / "away";
    fs::rename(m.root, away);
    m.library->scan();
    CHECK(planForget(*m.library).items.empty());
    fs::rename(away, m.root);
    m.library->scan();
    CHECK(m.apply(planForget(*m.library)).done == 1);
    CHECK(m.library->counts().tracks == 1);
}

TEST_CASE("a stopped job can still be undone") {
    Music m;
    for (const char* n : {"1", "2", "3"}) m.add(std::string("x/") + n + ".mp3", song(n, "Ann", "First", n));
    m.scan();
    const auto before = m.all();
    int calls = 0;
    const auto result = applyPlan(*m.library, planLayout(*m.library, Layout::ArtistAlbum, true, kGoOn),
                                  [&](int, int) { return ++calls < 3; });
    CHECK(result.stopped);
    CHECK(result.done == 2);
    CHECK(m.undo().done == 2);
    CHECK(m.all() == before);
}

// The records are in people's libraries, so later versions must go on understanding these.
TEST_CASE("changes that an earlier version wrote down can be undone") {
    Music m;
    auto& l = *m.library;
    const auto at = [&](const std::string& name) { return toUtf8((m.root / fromUtf8(name)).make_preferred()); };
    const auto aside = std::string(kRemovedFolder) + "/old/b.mp3";
    m.add("new/a.mp3", song("S", "New", "Al", "1", {{"COMPOSER", "Added"}}));
    m.add(aside, song("T", "Ann", "Al", "2"));
    m.add("old/still.mp3", song("U", "Ann", "Al", "3"));
    m.write("new/cover.jpg", "12345");
    m.write("new/other.jpg", "changed since");
    m.scan();

    const auto write = [&](const char* kind, const std::string& source, const std::string& target, const std::string& data) {
        l.addChange({0, 1, 1700000000, "organise", kind, source, target, data});
    };
    write("tags", at("old/a.mp3"), "",
          "ARTIST\x1e\x1f" "Ann\x1e\x1f" "New\x1d" "COMPOSER\x1e\x1e\x1f" "Added\x1d");
    write("move", at("old/a.mp3"), at("new/a.mp3"), "");
    write("remove", at("old/b.mp3"), at(aside), "");
    write("cover", "", at("new/cover.jpg"), "5");
    write("cover", "", at("new/other.jpg"), "5");             // no longer the picture that was put there
    write("move", at("old/still.mp3"), at("new/still.mp3"), "");  // written down, but not made before a crash
    CHECK(l.removedFiles().size() == 1);

    const auto result = undoLast(l);
    CHECK(result.undone);
    CHECK(result.tool == "organise");
    CHECK(result.done == 5);
    REQUIRE(result.failed.size() == 1);
    CHECK(result.failed[0].path == at("new/other.jpg"));
    CHECK(m.names() == Names{"new/other.jpg", "old/a.mp3", "old/b.mp3", "old/still.mp3"});
    CHECK(readTagValues(m.root / "old/a.mp3", "ARTIST") == std::vector<std::string>{"Ann"});
    CHECK(readTagValues(m.root / "old/a.mp3", "COMPOSER").empty());
    CHECK(l.lastBatch().empty());

    // A picture inside a song.
    const auto song = m.root / "old/a.mp3";
    REQUIRE(writePicture(song, "\xFF\xD8\xFF\xE0 not really a picture"));
    REQUIRE(readPicture(song));
    write("embed", at("old/a.mp3"), "", "");
    CHECK(undoLast(l).done == 1);
    CHECK_FALSE(readPicture(song));
}

TEST_CASE("changes are written down in the same way as by earlier versions") {
    Music m;
    m.add("good/1.mp3", song("S", "The Beatles", "Help", "1"));
    m.add("good/2.mp3", song("T", "The Beatles", "Help", "2"));
    const auto path = toUtf8(m.add("good/3.mp3", song("U", "beatles", "Help", "3")).make_preferred());
    m.scan();
    REQUIRE(applyPlan(*m.library, planNames(*m.library, kGoOn)).done == 1);
    auto changes = m.library->lastBatch();
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].tool == "names");
    CHECK(changes[0].kind == "tags");
    CHECK(changes[0].source == path);
    CHECK(changes[0].data == "ARTIST\x1e\x1f" "beatles\x1e\x1f" "The Beatles\x1d");

    m.library->scan();
    REQUIRE(applyPlan(*m.library, planLayout(*m.library, Layout::Keep, true, kGoOn)).done == 3);
    changes = m.library->lastBatch();
    REQUIRE(changes.size() == 3);
    CHECK(changes[0].kind == "move");
    CHECK(changes[0].source == path);
    CHECK(changes[0].target == toUtf8(m.root / "good" / "03 - U.mp3"));
}
