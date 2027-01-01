#include <httplib.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

#include "audio/player.h"
#include "app/session.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"
#include "server/server.h"

using namespace lazy;
using nlohmann::json;
namespace fs = std::filesystem;

static const fs::path kTrack = fs::path(TEST_DATA_DIR) / "tone.flac";

namespace {
// A data folder that is deleted after the test.
struct TempFolder {
    fs::path path = fs::temp_directory_path() /
                    ("lazy-server-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    TempFolder() { fs::create_directories(path); }
    ~TempFolder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
};

struct Fixture {
    TempFolder folder;
    Catalog catalog{folder.path / "data"};
    Player player{Player::NoDevice{}};
    Server server;
    httplib::Client client;

    explicit Fixture(bool trusted)
        : server(player, catalog, {.port = 0, .share = false, .trustThisComputer = trusted}),
          client("127.0.0.1", start()) {}

    int start() {
        REQUIRE(server.start());
        return server.port();
    }
    std::string host() const { return "127.0.0.1:" + std::to_string(server.port()); }
    std::string open(const fs::path& file = kTrack) { return std::to_string(catalog.openFile(file).value()); }

    json get(const std::string& path) {
        auto response = client.Get(path);
        REQUIRE(response);
        CAPTURE(response->body);
        REQUIRE(response->status == 200);
        return json::parse(response->body);
    }
    int post(const std::string& path, const json& body = json::object()) {
        auto response = client.Post(path, body.dump(), "application/json");
        REQUIRE(response);
        return response->status;
    }
    // Makes two albums by one artist, with the real tags missing, and scans them.
    void addMusic() {
        for (const char* name : {"Ann/One/01 - a.flac", "Ann/One/02 - b.mp3", "Ann/Two/01 - c.mp3", "Ann/Two/02 - d.wma"}) {
            const auto path = folder.path / "music" / name;
            fs::create_directories(path.parent_path());
            fs::copy_file(fs::path(TEST_DATA_DIR) / ("short" + path.extension().string()), path);
        }
        REQUIRE(post("/api/library/add", {{"path", toUtf8(folder.path / "music")}}) == 200);
        for (int i = 0; i < 500 && catalog.status().running; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        REQUIRE_FALSE(catalog.status().running);
    }
};
}  // namespace

static std::string contents(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

TEST_CASE("the host gets the page, the state and the controls") {
    Fixture f(true);
    auto page = f.client.Get("/");
    REQUIRE(page);
    CHECK(page->status == 200);
    CHECK(page->body.find("Lazy Player") != std::string::npos);

    auto state = f.get("/api/state");
    CHECK(state["isHost"] == true);
    CHECK(state["player"]["track"].is_null());
    CHECK_FALSE(state.contains("sharing"));
    CHECK(f.post("/api/player/play") == 409);

    REQUIRE(f.post("/api/queue/play", {{"tracks", {std::stoll(f.open())}}}) == 200);
    state = f.get("/api/state");
    CHECK(state["player"]["playing"] == true);
    CHECK(state["player"]["track"]["title"] == "tone");
    CHECK(f.post("/api/player/pause") == 200);
    CHECK(f.post("/api/player/seek", {{"value", 4}}) == 200);
    CHECK(f.player.state().position == doctest::Approx(4).epsilon(0.05));
    CHECK(f.post("/api/player/seek", {{"value", "x"}}) == 400);
    CHECK(f.client.Post("/api/player/seek", "nonsense", "application/json")->status == 400);
    CHECK(f.post("/api/player/repeat", {{"value", "one"}}) == 200);
    CHECK(f.get("/api/state")["player"]["repeat"] == "one");
    CHECK(f.post("/api/player/repeat", {{"value", "never"}}) == 400);
    CHECK(f.post("/api/player/shuffle", {{"value", true}}) == 200);
    CHECK(f.player.state().shuffle);
}

TEST_CASE("the original file is streamed, with ranges for seeking") {
    Fixture f(true);
    const auto path = "/api/tracks/" + f.open() + "/stream";
    const auto original = contents(kTrack);
    auto whole = f.client.Get(path);
    CHECK(whole->status == 200);
    CHECK(whole->get_header_value("Content-Type") == "audio/flac");
    CHECK(whole->body == original);

    auto part = f.client.Get(path, httplib::Headers{httplib::make_range_header({{1000, 1999}})});
    CHECK(part->status == 206);
    CHECK(part->body == original.substr(1000, 1000));
    for (const char* missing : {"/api/tracks/-9/stream", "/api/tracks/5/stream", "/api/tracks/0/stream",
                                "/api/tracks/99999999999999999999999/stream", "/api/tracks/../stream"})
        CHECK(f.client.Get(missing)->status == 404);
}

TEST_CASE("streams file names in any language") {
    Fixture f(true);
    const auto copy = f.folder.path / u8"lazy 音楽 é.flac";
    fs::copy_file(kTrack, copy);
    CHECK(f.client.Get("/api/tracks/" + f.open(copy) + "/stream")->body.size() == fs::file_size(kTrack));
}

TEST_CASE("the library can be browsed and searched, without revealing paths") {
    Fixture f(true);
    f.addMusic();
    const auto albums = f.get("/api/albums");
    REQUIRE(albums.size() == 2);
    const auto album = f.get("/api/albums/" + std::to_string(albums[0]["id"].get<int>()));
    CHECK(album["album"]["title"] == "One");
    REQUIRE(album["tracks"].size() == 2);
    CHECK_FALSE(album["tracks"][0].contains("path"));
    CHECK(f.client.Get("/api/albums/999")->status == 404);
    const auto artists = f.get("/api/artists");
    REQUIRE(artists.size() == 1);
    CHECK(f.get("/api/artists/" + std::to_string(artists[0]["id"].get<int>()))["albums"].size() == 2);
    CHECK(f.get("/api/tracks?limit=3")["tracks"].size() == 3);
    CHECK(f.get("/api/tracks?limit=3")["total"] == 4);
    CHECK(f.get("/api/tracks?offset=-5&limit=junk")["tracks"].size() == 4);
    CHECK(f.get("/api/search?q=ann%20two").size() == 2);
    CHECK(f.get("/api/genres").empty());
    CHECK(f.client.Get("/api/artwork/1-1")->status == 404);
    CHECK(f.get("/api/library")["tracks"] == 4);
}

TEST_CASE("the queue can be played, edited and read") {
    Fixture f(true);
    f.addMusic();
    std::vector<std::int64_t> ids;
    for (const auto& t : f.get("/api/search?q=ann")) ids.push_back(t["id"].get<std::int64_t>());
    std::ranges::sort(ids);
    const auto titles = [&] {
        std::string out;
        const auto queue = f.get("/api/queue");
        for (const auto& item : queue["items"]) out += item["track"]["title"].get<std::string>();
        return out;
    };
    const auto tracks = f.catalog.tracks(ids);
    std::vector<std::int64_t> sorted(4);
    for (const auto& t : tracks) sorted[static_cast<std::size_t>(t.title[0] - 'a')] = t.id;

    // "d" is WMA, which cannot be played yet, so it is left out.
    REQUIRE(f.post("/api/queue/play", {{"tracks", sorted}, {"start", 1}}) == 200);
    CHECK(titles() == "abc");
    CHECK(f.get("/api/state")["player"]["track"]["title"] == "b");
    CHECK(f.post("/api/queue/play", {{"tracks", {sorted[3]}}}) == 409);
    CHECK(f.post("/api/queue/play", {{"tracks", "junk"}}) == 409);
    CHECK(f.post("/api/queue/play") == 409);
    CHECK(titles() == "abc");

    REQUIRE(f.post("/api/queue/add", {{"tracks", {sorted[0]}}, {"next", true}}) == 200);
    CHECK(titles() == "abac");
    const auto items = f.get("/api/queue")["items"];
    CHECK(f.post("/api/queue/remove", {{"key", items[0]["key"]}}) == 200);
    CHECK(f.post("/api/queue/remove", {{"key", items[0]["key"]}}) == 409);
    CHECK(f.post("/api/queue/move", {{"key", items[3]["key"]}, {"to", 0}}) == 200);
    CHECK(f.post("/api/queue/move", {{"key", items[3]["key"]}, {"to", 50}}) == 409);
    CHECK(titles() == "cba");
    CHECK(f.post("/api/queue/jump", {{"key", items[2]["key"]}}) == 200);
    CHECK(f.get("/api/state")["player"]["track"]["title"] == "a");
    CHECK(f.post("/api/queue/clear") == 200);
    CHECK(titles().empty());
}

TEST_CASE("the queue survives a restart, even if tracks have gone") {
    Fixture f(true);
    f.addMusic();
    std::vector<std::int64_t> ids;
    const auto listed = f.get("/api/tracks");
    for (const auto& t : listed["tracks"])
        if (t["playable"] == true) ids.push_back(t["id"].get<std::int64_t>());
    REQUIRE(ids.size() == 3);
    f.player.setQueue(queueItems(f.catalog.tracks(ids)), 1, false, 0.5);
    f.player.setVolume(0.25f);
    f.player.setRepeat(Repeat::All);
    const auto saved = saveSession(f.player);

    Player later(Player::NoDevice{});
    restoreSession(saved, later, f.catalog, true);
    CHECK(later.queue().size() == 3);
    CHECK(later.state().track == ids[1]);
    CHECK(later.state().position == doctest::Approx(0.5).epsilon(0.05));
    CHECK(later.state().volume == doctest::Approx(0.25));
    CHECK(later.state().repeat == Repeat::All);
    CHECK_FALSE(later.state().playing);

    auto damaged = json::parse(saved);
    damaged["tracks"][0] = 99999;
    Player fewer(Player::NoDevice{});
    restoreSession(damaged.dump(), fewer, f.catalog, true);
    CHECK(fewer.queue().size() == 2);
    CHECK(fewer.state().track == ids[1]);
    for (const char* junk : {"", "{", "[]", R"({"volume":"loud"})"})
        CHECK_NOTHROW(restoreSession(junk, fewer, f.catalog, true));
}

TEST_CASE("only the host can see or change music folders") {
    Fixture f(false);
    const auto paired = f.client.Post("/api/pair", json{{"code", f.server.pairingCode()}}.dump(), "application/json");
    const auto cookie = paired->get_header_value("Set-Cookie");
    const httplib::Headers headers{{"Cookie", cookie.substr(0, cookie.find(';'))}};
    CHECK(f.client.Get("/api/albums", headers)->status == 200);
    CHECK(f.client.Get("/api/library", headers)->status == 403);
    for (const char* action : {"add", "remove", "scan"})
        CHECK(f.client.Post("/api/library/" + std::string(action), headers, R"({"path":"/"})", "application/json")->status == 403);
}

TEST_CASE("bad folders are refused") {
    Fixture f(true);
    CHECK(f.post("/api/library/add") == 400);
    CHECK(f.post("/api/library/add", {{"path", "relative"}}) == 400);
    CHECK(f.post("/api/library/add", {{"path", toUtf8(f.folder.path / "missing")}}) == 404);
}

TEST_CASE("an unpaired device is refused until it gives the code") {
    Fixture f(false);
    CHECK(f.client.Get("/")->status == 200);  // the page that asks for the code
    CHECK(f.client.Get("/api/state")->status == 401);
    CHECK(f.client.Get("/api/tracks/" + f.open() + "/stream")->status == 401);
    CHECK(f.client.Get("/api/albums")->status == 401);
    CHECK(f.client.Get("/api/artwork/1-1")->status == 401);
    CHECK(f.client.Post("/api/player/play")->status == 401);
    CHECK_FALSE(f.player.state().playing);
    CHECK(f.client.Get("/api/state", httplib::Headers{{"Cookie", "lazyplayer=guess"}})->status == 401);
    CHECK(f.client.Post("/api/pair", R"({"code":"WRONG"})", "application/json")->status == 403);

    auto paired = f.client.Post("/api/pair", json{{"code", f.server.pairingCode()}}.dump(),
                                "application/json");
    REQUIRE(paired->status == 204);
    const auto cookie = paired->get_header_value("Set-Cookie");
    CHECK(cookie.find("HttpOnly") != std::string::npos);
    CHECK(cookie.find("SameSite=Strict") != std::string::npos);

    auto state = f.client.Get("/api/state", httplib::Headers{{"Cookie", cookie.substr(0, cookie.find(';'))}});
    REQUIRE(state->status == 200);
    CHECK(json::parse(state->body)["isHost"] == false);
    CHECK_FALSE(json::parse(state->body).contains("sharing"));
}

TEST_CASE("other websites cannot control the player") {
    Fixture f(true);
    f.player.setQueue(queueItems(f.catalog.tracks({std::stoll(f.open())})), 0, false);
    CHECK(f.client.Post("/api/player/play", httplib::Headers{{"Origin", "http://evil.example"}})->status == 403);
    CHECK(f.client.Get("/api/state", httplib::Headers{{"Host", "evil.example"}})->status == 403);
    CHECK_FALSE(f.player.state().playing);
    CHECK(f.client.Post("/api/player/play", httplib::Headers{{"Origin", "http://" + f.host()}})->status == 200);
}

TEST_CASE("host and origin rules") {
    CHECK(isAllowedHost("localhost:7780", false));
    CHECK_FALSE(isAllowedHost("192.168.1.5:7780", false));
    CHECK(isAllowedHost("192.168.1.5:7780", true));
    CHECK_FALSE(isAllowedHost("192.168.1.5.evil.example", true));
    CHECK_FALSE(isAllowedHost("999.1.1.1", true));
    CHECK_FALSE(isAllowedHost("", true));
    CHECK_FALSE(isSameOrigin("null", "127.0.0.1:7780"));
    CHECK_FALSE(isSameOrigin("http://127.0.0.1:9999", "127.0.0.1:7780"));
    CHECK(cookieValue("a=1; lazyplayer=xyz", "lazyplayer") == "xyz");
    CHECK(cookieValue("notlazyplayer=xyz", "lazyplayer").empty());
}

TEST_CASE("pairing blocks repeated guesses, then recovers") {
    Access access;
    const auto now = Access::Clock::now();
    for (int i = 0; i < 5; ++i) CHECK_FALSE(access.pair("WRONG", now));
    CHECK_FALSE(access.pair(access.code(), now + std::chrono::seconds(59)));
    const auto token = access.pair(access.code(), now + std::chrono::seconds(61));
    REQUIRE(token);
    CHECK(token->size() == 64);
    CHECK(access.isPaired(*token));
    CHECK_FALSE(access.isPaired(""));
}
