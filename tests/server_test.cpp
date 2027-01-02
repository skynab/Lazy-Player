#include <httplib.h>

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <nlohmann/json.hpp>
#include <string>
#include <thread>

#include "audio/player.h"
#include "app/session.h"
#include "core/files.h"
#include "core/tags.h"
#include "core/text.h"
#include "server/access.h"
#include "server/catalog.h"
#include "server/converted.h"
#include "server/discovery.h"
#include "server/password.h"
#include "server/server.h"

using namespace lazy;
using nlohmann::json;
namespace fs = std::filesystem;

static const fs::path kTrack = fs::path(TEST_DATA_DIR) / "tone.flac";

namespace {
// Waits until "check" is true, and returns false if it never is. Long, because a busy computer
// can be many times slower than usual; when all is well, it ends as soon as the work does.
template <typename Check>
bool waitUntil(const Check& check) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::minutes(1);
    while (!check()) {
        if (std::chrono::steady_clock::now() > end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return true;
}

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

    // "client" is the host's own window, or another device.
    explicit Fixture(bool isHost)
        : server(player, catalog, options(!isHost)), client("127.0.0.1", start(isHost)) {}

    ServerOptions options(bool share) const {
        return {.port = 0, .share = share, .sharingFile = folder.path / "sharing.json",
                .convertedFolder = folder.path / "converted",
                .shareAddress = "127.0.0.1", .announce = false};
    }
    int start(bool isHost) {
        REQUIRE(server.start());
        return isHost ? server.port() : server.sharePort();
    }
    std::string host() const { return "127.0.0.1:" + std::to_string(server.port()); }
    // Pairs a new device, and returns what it sends with every request.
    httplib::Headers pair(const char* agent = "Mozilla/5.0 (iPhone; CPU iPhone OS 18_0)") {
        httplib::Client device("127.0.0.1", server.sharePort());
        const auto paired = device.Post("/api/pair", httplib::Headers{{"User-Agent", agent}},
                                        json{{"code", server.pairingCode()}}.dump(), "application/json");
        REQUIRE(paired);
        REQUIRE(paired->status == 204);
        const auto cookie = paired->get_header_value("Set-Cookie");
        return {{"Cookie", cookie.substr(0, cookie.find(';'))}};
    }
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
    // Makes two albums by one artist, with no tags and one damaged file, and scans them.
    void addMusic() {
        for (const char* name : {"Ann/One/01 - a.flac", "Ann/One/02 - b.mp3", "Ann/Two/01 - c.mp3", "Ann/Two/02 - d.wma"}) {
            const auto path = folder.path / "music" / name;
            fs::create_directories(path.parent_path());
            fs::copy_file(fs::path(TEST_DATA_DIR) / ("short" + path.extension().string()), path);
        }
        { std::ofstream(folder.path / "music/Ann/Two/02 - d.wma", std::ios::trunc) << "damaged"; }
        REQUIRE(post("/api/library/add", {{"path", toUtf8(folder.path / "music")}}) == 200);
        waitForScan();
    }
    // Also waits for the file changes that a scan follows.
    void waitForScan() {
        REQUIRE(waitUntil([&] { return !catalog.status().running; }));
    }
};
}  // namespace

static std::string contents(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

TEST_CASE("the host gets the page, the state and the controls") {
    Fixture f(true);
    CHECK(f.client.Get("/apple-touch-icon.png")->get_header_value("Content-Type") == "image/png");
    CHECK(f.client.Get("/app.webmanifest")->get_header_value("Content-Type") == "application/manifest+json");
    auto page = f.client.Get("/");
    REQUIRE(page);
    CHECK(page->status == 200);
    CHECK(page->body.find("Lazy Player") != std::string::npos);

    auto state = f.get("/api/state");
    CHECK(state["isHost"] == true);
    CHECK(state["player"]["track"].is_null());
    CHECK(state["sharing"]["on"] == false);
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
    const auto roots = f.get("/api/folders");
    REQUIRE(roots.size() == 1);
    const auto inside = f.get("/api/folders/" + std::to_string(roots[0]["root"].get<int>()) + "?path=Ann%2FOne");
    CHECK(inside["tracks"].size() == 2);
    const auto text = roots.dump() + inside.dump();
    CHECK(text.find(toUtf8(f.folder.path.filename())) == std::string::npos);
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

    // "d" is damaged, so it is left out.
    REQUIRE(f.post("/api/queue/play", {{"tracks", sorted}, {"start", 1}}) == 200);
    CHECK(titles() == "abc");
    CHECK(f.get("/api/state")["player"]["track"]["title"] == "b");
    CHECK(f.post("/api/queue/play", {{"tracks", {999999}}}) == 409);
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

TEST_CASE("only the host can see or change music folders and sharing") {
    Fixture f(false);
    const auto headers = f.pair();
    CHECK(f.client.Get("/api/albums", headers)->status == 200);
    for (const char* path : {"/api/library", "/api/sharing/qr", "/api/hosts", "/api/covers", "/api/startup"})
        CHECK(f.client.Get(path, headers)->status == 404);
    for (const char* path : {"startup", "words", "covers/1", "covers/1/remove", "history/clear", "playlist-file", "library/add", "library/remove", "library/scan", "sharing/on", "sharing/off", "sharing/remove", "sharing/password"})
        CHECK(f.client.Post("/api/" + std::string(path), headers, R"({"path":"/"})", "application/json")->status == 404);
}

TEST_CASE("sharing can be turned on and off, and is remembered") {
    Fixture f(true);
    CHECK(f.server.sharePort() == 0);
    CHECK(f.client.Get("/api/sharing/qr")->status == 404);
    REQUIRE(f.post("/api/sharing/on") == 200);
    const int port = f.server.sharePort();
    REQUIRE(port > 0);
    CHECK(port != f.server.port());
    CHECK(f.get("/api/state")["sharing"]["on"] == true);
    CHECK(f.post("/api/sharing/on") == 200);  // already on
    CHECK(f.server.sharePort() == port);

    const auto device = f.pair();
    httplib::Client phone("127.0.0.1", port);
    CHECK(phone.Get("/api/state", device)->status == 200);

    {  // the next run
        Server later(f.player, f.catalog, f.options(false));
        REQUIRE(later.start());
        REQUIRE(later.sharePort() > 0);
        httplib::Client again("127.0.0.1", later.sharePort());
        CHECK(again.Get("/api/state", device)->status == 200);
        CHECK(again.Get("/api/state")->status == 401);
    }

    REQUIRE(f.post("/api/sharing/off") == 200);
    CHECK(f.server.sharePort() == 0);
    CHECK_FALSE(httplib::Client("127.0.0.1", port).Get("/"));
    CHECK(f.client.Get("/api/state")->status == 200);
    Server later(f.player, f.catalog, f.options(false));
    REQUIRE(later.start());
    CHECK(later.sharePort() == 0);

    REQUIRE(f.post("/api/sharing/on") == 200);  // devices do not have to pair again
    CHECK(httplib::Client("127.0.0.1", f.server.sharePort()).Get("/api/state", device)->status == 200);
}

TEST_CASE("a removed device is refused, and its old code no longer works") {
    Fixture f(true);
    REQUIRE(f.post("/api/sharing/on") == 200);
    const auto code = f.server.pairingCode();
    const auto phone = f.pair(), laptop = f.pair("Mozilla/5.0 (Windows NT 10.0) Firefox/130.0");
    const auto devices = f.get("/api/state")["sharing"]["devices"];
    REQUIRE(devices.size() == 2);
    CHECK(devices[0]["name"] == "iPhone");
    CHECK(devices[1]["name"] == "Windows PC (Firefox)");
    CHECK_FALSE(devices[0].contains("token"));

    REQUIRE(f.post("/api/sharing/remove", {{"id", devices[0]["id"]}}) == 200);
    httplib::Client other("127.0.0.1", f.server.sharePort());
    CHECK(other.Get("/api/state", phone)->status == 401);
    CHECK(other.Get("/api/state", laptop)->status == 200);
    CHECK(f.server.pairingCode() != code);
    CHECK(other.Post("/api/pair", json{{"code", code}}.dump(), "application/json")->status == 403);
}

TEST_CASE("with a password, devices have to give it before they can connect") {
    Fixture f(true);
    REQUIRE(f.post("/api/sharing/on") == 200);
    const auto code = f.server.pairingCode();
    const auto before = f.pair();
    httplib::Client phone("127.0.0.1", f.server.sharePort());
    const auto give = [](httplib::Client& client, const std::string& secret) {
        return client.Post("/api/pair", json{{"code", secret}}.dump(), "application/json");
    };
    CHECK(phone.Get("/api/pair")->body == R"({"password":false})");
    CHECK(f.post("/api/sharing/password") == 400);
    CHECK(f.post("/api/sharing/password", {{"password", "short"}}) == 400);
    CHECK(f.post("/api/sharing/password", {{"password", std::string(101, 'x')}}) == 400);
    CHECK(phone.Get("/api/state", before)->status == 200);

    const std::string password = "Blue \xC3\xA9t\xC3\xA9-7";
    REQUIRE(f.post("/api/sharing/password", {{"password", password}}) == 200);
    CHECK(phone.Get("/api/state", before)->status == 401);  // it has to give the password too
    const auto sharing = f.get("/api/state")["sharing"];
    CHECK(sharing["password"] == true);
    CHECK(sharing["code"] == "");
    CHECK(sharing["devices"].empty());
    CHECK(phone.Get("/api/pair")->body == R"({"password":true})");
    CHECK(phone.Get("/api/albums")->status == 401);

    CHECK(give(phone, code)->status == 403);
    CHECK(give(phone, "")->status == 403);
    CHECK(give(phone, "blue \xC3\xA9t\xC3\xA9-7")->status == 403);  // capitals count
    const auto paired = give(phone, password);
    REQUIRE(paired->status == 204);
    const auto cookie = paired->get_header_value("Set-Cookie");
    const httplib::Headers device{{"Cookie", cookie.substr(0, cookie.find(';'))}};
    CHECK(phone.Get("/api/state", device)->status == 200);
    CHECK(contents(f.folder.path / "sharing.json").find("Blue") == std::string::npos);

    {  // the next run
        Server later(f.player, f.catalog, f.options(false));
        REQUIRE(later.start());
        CHECK(later.pairingCode().empty());
        httplib::Client again("127.0.0.1", later.sharePort());
        CHECK(again.Get("/api/state", device)->status == 200);
        CHECK(give(again, "wrong one")->status == 403);
        CHECK(give(again, password)->status == 204);
    }

    REQUIRE(f.post("/api/sharing/password", {{"password", ""}}) == 200);  // none again
    CHECK(phone.Get("/api/state", device)->status == 200);
    CHECK(f.server.pairingCode().size() == 6);
    CHECK(f.server.pairingCode() != code);
    CHECK(give(phone, password)->status == 403);
    f.pair();
}

TEST_CASE("two devices can stream different songs at once") {
    Fixture f(false);
    const auto a = f.open(), b = f.open(fs::path(TEST_DATA_DIR) / "short.mp3");
    const auto phone = f.pair(), laptop = f.pair();
    std::string first, second;
    const auto stream = [&](const std::string& id, const httplib::Headers& who, std::string& out) {
        httplib::Client client("127.0.0.1", f.server.sharePort());
        if (auto r = client.Get("/api/tracks/" + id + "/stream", who)) out = r->body;
    };
    std::thread one([&] { stream(a, phone, first); });
    stream(b, laptop, second);
    one.join();
    CHECK(first == contents(kTrack));
    CHECK(second == contents(fs::path(TEST_DATA_DIR) / "short.mp3"));
}

namespace {
// Listens to live updates, as an open page does.
struct Listener {
    httplib::Client client;
    std::mutex mutex;
    std::vector<json> states;
    std::atomic<bool> leave = false, ended = false;
    std::thread thread;
    Listener(int port, httplib::Headers headers) : client("127.0.0.1", port) {
        thread = std::thread([this, headers = std::move(headers)] {
            std::string text;
            client.Get("/api/events", headers, [&](const char* data, std::size_t size) {
                text.append(data, size);
                for (auto end = text.find("\n\n"); end != std::string::npos; end = text.find("\n\n")) {
                    std::scoped_lock lock(mutex);
                    states.push_back(json::parse(text.substr(6, end - 6)));
                    text.erase(0, end + 2);
                }
                return !leave;
            });
            ended = true;
        });
    }
    ~Listener() {
        leave = true;
        client.stop();
        thread.join();
    }
    template <typename Check>
    bool sees(const Check& check) {
        for (int i = 0; i < 300; ++i, std::this_thread::sleep_for(std::chrono::milliseconds(10))) {
            std::scoped_lock lock(mutex);
            for (const auto& s : states)
                if (check(s)) return true;
        }
        return false;
    }
    bool ends() const {
        for (int i = 0; i < 300 && !ended; ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return ended;
    }
};
}  // namespace

TEST_CASE("open pages hear about changes at once") {
    Fixture f(true);
    REQUIRE(f.post("/api/sharing/on") == 200);
    CHECK(httplib::Client("127.0.0.1", f.server.sharePort()).Get("/api/events")->status == 401);
    const auto device = f.pair();
    Listener host(f.server.port(), {}), phone(f.server.sharePort(), device);
    REQUIRE(phone.sees([](const json& s) { return s["isHost"] == false && !s.contains("sharing"); }));
    REQUIRE(host.sees([](const json& s) { return s["sharing"]["devices"].size() == 1; }));

    REQUIRE(f.post("/api/player/volume", {{"value", 0.25}}) == 200);
    CHECK(phone.sees([](const json& s) { return s["player"]["volume"] == 0.25; }));
    CHECK(host.sees([](const json& s) { return s["player"]["volume"] == 0.25; }));
    f.player.setQueue(queueItems(f.catalog.tracks({std::stoll(f.open())})), 0, false);
    REQUIRE(f.post("/api/player/seek", {{"value", 3}}) == 200);
    CHECK(phone.sees([](const json& s) { return s["player"]["position"].get<double>() > 2.9; }));
    {
        std::scoped_lock lock(phone.mutex);
        for (std::size_t i = 1; i < phone.states.size(); ++i)
            CHECK(phone.states[i]["number"].get<std::int64_t>() > phone.states[i - 1]["number"].get<std::int64_t>());
        CHECK(phone.states.size() < 10);  // nothing is sent while nothing changes
    }

    f.post("/api/sharing/remove", {{"id", f.get("/api/state")["sharing"]["devices"][0]["id"]}});
    CHECK(phone.ends());
    CHECK_FALSE(host.ended);
    f.server.stop();
    CHECK(host.ends());
}

TEST_CASE("other formats are sent as they are, or converted, as the browser asks") {
    Fixture f(true);
    const auto data = fs::path(TEST_DATA_DIR);
    const auto get = [&](const char* name, const std::string& can) {
        return f.client.Get("/api/tracks/" + f.open(data / name) + "/stream?can=" + can);
    };
    auto r = get("six.m4a", "vorbis,aac");
    CHECK(r->get_header_value("Content-Type") == "audio/mp4");
    CHECK(r->body == contents(data / "six.m4a"));
    for (const auto& [name, can] : {std::pair{"six.m4a", "vorbis,aacx"}, {"lossless24.m4a", "aac"}, {"six.wma", "aac,wmav2"}, {"six.opus", ""}}) {
        CAPTURE(name);
        r = get(name, can);
        CHECK(r->status == 200);
        CHECK(r->get_header_value("Content-Type") == "audio/flac");
        CHECK(r->body.starts_with("fLaC"));
    }
    const auto path = "/api/tracks/" + f.open(data / "six.wma") + "/stream";
    const auto whole = f.client.Get(path)->body;
    CHECK(f.client.Get(path, httplib::Headers{httplib::make_range_header({{500, 599}})})->body == whole.substr(500, 100));
    CHECK(f.server.streaming());
}

TEST_CASE("old converted copies make room for new ones") {
    TempFolder folder;
    const auto data = fs::path(TEST_DATA_DIR);
    fs::create_directories(folder.path / "c");
    { std::ofstream(folder.path / "c" / "left.part") << "x"; }
    ConvertedFiles files(folder.path / "c", 1);
    CHECK_FALSE(fs::exists(folder.path / "c" / "left.part"));
    const auto first = files.get(data / "six.wma");
    REQUIRE(fs::exists(first));
    CHECK(files.get(data / "six.wma") == first);
    const auto second = files.get(data / "six.opus");
    CHECK(fs::exists(second));
    CHECK_FALSE(fs::exists(first));
    { std::ofstream(folder.path / "bad.wma") << "not music"; }
    CHECK(files.get(folder.path / "bad.wma").empty());
    files.stop();
    CHECK(files.get(data / "six.wma").empty());
}

TEST_CASE("playlists and favourites work over the API") {
    Fixture f(true);
    f.addMusic();
    std::vector<std::int64_t> ids;
    const auto listed = f.get("/api/tracks");
    for (const auto& t : listed["tracks"]) ids.push_back(t["id"].get<std::int64_t>());
    const auto before = f.get("/api/state")["library"]["lists"].get<int>();
    auto made = f.client.Post("/api/playlists/create", json{{"name", "  Mix "}, {"tracks", ids}}.dump(), "application/json");
    REQUIRE(made->status == 200);
    const auto id = json::parse(made->body)["id"].get<int>();
    const auto url = "/api/playlists/" + std::to_string(id);
    CHECK(f.get("/api/state")["library"]["lists"].get<int>() > before);
    CHECK(f.get("/api/playlists")[0]["name"] == "Mix");
    const auto detail = f.get(url);
    REQUIRE(detail["items"].size() == 4);
    CHECK_FALSE(detail["items"][0]["track"].contains("path"));
    CHECK(f.post("/api/playlists/move", {{"id", id}, {"item", detail["items"][3]["item"]}, {"before", detail["items"][0]["item"]}}) == 200);
    CHECK(f.get(url)["items"][0]["item"] == detail["items"][3]["item"]);
    CHECK(f.post("/api/playlists/remove", {{"id", id}, {"item", detail["items"][0]["item"]}}) == 200);
    CHECK(f.post("/api/playlists/remove", {{"id", id}, {"item", detail["items"][0]["item"]}}) == 409);
    CHECK(f.post("/api/playlists/create", {{"name", "  "}}) == 400);
    CHECK(f.post("/api/playlists/rename", {{"id", id}}) == 400);
    CHECK(f.post("/api/playlists/add") == 409);

    const auto exported = f.client.Get("/api/playlist-file/" + std::to_string(id));
    CHECK(exported->body.starts_with("#EXTM3U\n"));
    auto imported = f.client.Post("/api/playlist-file?name=Copy%20two", exported->body + "gone.mp3\n", "text/plain");
    REQUIRE(imported->status == 200);
    CHECK(json::parse(imported->body)["found"] == 3);
    CHECK(json::parse(imported->body)["missing"] == 1);
    CHECK(f.client.Post("/api/playlist-file", "gone.mp3", "text/plain")->status == 404);
    CHECK(f.client.Post("/api/playlist-file", "", "text/plain")->status == 400);
    CHECK(f.get("/api/playlists").size() == 2);

    CHECK(f.post("/api/favourites", {{"track", ids[0]}, {"on", true}}) == 200);
    CHECK(f.get("/api/favourites")[0]["id"] == ids[0]);
    CHECK(f.post("/api/favourites", {{"track", -1}, {"on", true}}) == 404);
    CHECK(f.post("/api/favourites", {{"track", ids[0]}}) == 400);
    CHECK(f.post("/api/playlists/delete", {{"id", id}}) == 200);
    CHECK(f.client.Get(url)->status == 404);
}

TEST_CASE("even volume, lyrics and history work over the API") {
    Fixture f(true);
    f.addMusic();
    const auto listed = f.get("/api/tracks")["tracks"];
    std::int64_t good = 0;
    for (const auto& t : listed)
        if (t["title"] == "a") good = t["id"];
    const auto url = "/api/tracks/" + std::to_string(good);
    CHECK(f.get("/api/state")["levelling"]["mode"] == "off");
    CHECK(f.get(url + "/level")["level"] == 1);
    CHECK(f.post("/api/levelling", {{"value", "loud"}}) == 400);
    REQUIRE(f.post("/api/levelling", {{"value", "songs"}}) == 200);
    CHECK(waitUntil([&] { return f.catalog.read([](const Library& l) { return l.unmeasured(); }) == 0; }));
    CHECK(f.get(url + "/level")["level"].get<double>() != 1);
    CHECK(f.get("/api/state")["levelling"]["mode"] == "songs");
    {
        Server later(f.player, f.catalog, f.options(false));  // the next run
        REQUIRE(later.start());
        CHECK(json::parse(httplib::Client("127.0.0.1", later.port()).Get("/api/state")->body)["levelling"]["mode"] == "songs");
    }
    CHECK(f.post("/api/levelling", {{"value", "off"}}) == 200);
    CHECK(f.get(url + "/level")["level"] == 1);

    { std::ofstream(f.folder.path / "music/Ann/One/01 - a.lrc") << "[00:01.00]Hello"; }
    CHECK(f.get(url + "/lyrics")[0]["text"] == "Hello");
    CHECK(f.get("/api/tracks/999/lyrics").empty());

    CHECK(f.post("/api/history", {{"track", good}}) == 200);
    CHECK(f.post("/api/history", {{"track", 999}}) == 200);
    CHECK(f.get("/api/history")["recent"].size() == 1);
    CHECK(f.get("/api/history")["most"][0]["track"]["title"] == "a");
    CHECK(f.post("/api/history/clear") == 200);
    CHECK(f.get("/api/history")["recent"].empty());
}

TEST_CASE("new music is noticed without asking") {
    Fixture f(true);
    f.addMusic();
    const auto wait = [&](int tracks) {
        return waitUntil([&] {
            return f.catalog.read([](const Library& l) { return l.counts().tracks - l.counts().unavailable; }) == tracks;
        });
    };
    REQUIRE(wait(4));
    fs::create_directories(f.folder.path / "music/Bob/Vol. 2");
    fs::copy_file(fs::path(TEST_DATA_DIR) / "short.mp3", f.folder.path / "music/Bob/Vol. 2/01 - new.mp3");
    CHECK(wait(5));
    fs::remove_all(f.folder.path / "music/Ann/One");
    CHECK(wait(3));
    f.waitForScan();  // the songs are gone before the scan ends
    const auto version = f.catalog.status().version;
    { std::ofstream(f.folder.path / "music/notes.txt") << "not music"; }
    std::this_thread::sleep_for(std::chrono::milliseconds(4000));
    CHECK(f.catalog.status().version == version);  // and a scan does not set off another
}

TEST_CASE("starting with the system is off until the host asks for it") {
    Fixture f(true);
    CHECK(f.get("/api/startup") == json{{"possible", false}, {"on", false}});
    CHECK(f.post("/api/startup", {{"on", true}}) == 400);

    bool on = false, allowed = true;
    auto options = f.options(false);
    options.startsWithSystem = [&] { return on; };
    options.setStartWithSystem = [&](bool value) { return allowed && (on = value, true); };
    Server server(f.player, f.catalog, options);
    REQUIRE(server.start());
    httplib::Client client("127.0.0.1", server.port());
    const auto post = [&](const char* body) { return client.Post("/api/startup", body, "application/json"); };
    CHECK(json::parse(client.Get("/api/startup")->body) == json{{"possible", true}, {"on", false}});
    CHECK(json::parse(post(R"({"on":true})")->body)["on"] == true);
    CHECK(on);
    CHECK(post("{}")->status == 400);
    CHECK(json::parse(post(R"({"on":false})")->body)["on"] == false);
    allowed = false;
    CHECK(post(R"({"on":true})")->status == 500);
    CHECK_FALSE(on);
}

TEST_CASE("the tray menu uses the language of the window") {
    Fixture f(true);
    CHECK(f.server.word("Quit") == "Quit");
    REQUIRE(f.post("/api/words", {{"Quit", "終了"}}) == 200);
    CHECK(f.server.word("Quit") == "終了");
    CHECK(f.server.word("Play") == "Play");  // not translated
    CHECK(f.post("/api/words", {{"Quit", 1}}) == 400);
    CHECK(f.post("/api/words", json::array()) == 400);
    CHECK(f.server.word("Quit") == "終了");

    Server later(f.player, f.catalog, f.options(false));  // the next run
    CHECK(later.word("Quit") == "終了");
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
    CHECK(cookie.find("Max-Age=") != std::string::npos);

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

TEST_CASE("a second copy cannot take the same port") {
    Fixture f(true);
    auto options = f.options(false);
    options.port = f.server.port();
    Server second(f.player, f.catalog, options);
    CHECK_FALSE(second.start());
}

TEST_CASE("a damaged sharing file leaves sharing off") {
    for (const char* text : {"", "{", "[]", R"({"on":true})", R"({"on":true,"devices":[{"id":1}]})"}) {
        Fixture f(true);
        writeFile(f.folder.path / "sharing.json", text);
        Server server(f.player, f.catalog, f.options(false));
        REQUIRE(server.start());
        CHECK(server.sharePort() == 0);
    }
}

TEST_CASE("devices get names people recognise") {
    CHECK(deviceName("Mozilla/5.0 (Linux; Android 15; Pixel 9) AppleWebKit/537.36 Chrome/130.0 Mobile Safari/537.36") == "Android phone");
    CHECK(deviceName("Mozilla/5.0 (Windows NT 10.0; Win64) AppleWebKit/537.36 Chrome/130.0 Safari/537.36 Edg/130.0") == "Windows PC (Edge)");
    CHECK(deviceName("Mozilla/5.0 (X11; Linux x86_64) Gecko/20100101 Firefox/130.0") == "Linux PC (Firefox)");
    CHECK(deviceName("curl/8.0") == "Other device");
}

#ifdef _WIN32  // other systems do not all allow multicast on the loopback network
TEST_CASE("copies of the program find each other") {
    const std::vector<std::string> here{"127.0.0.1"};
    std::vector<FoundHost> found;
    {
        const Announcer announcer("Living.Room", "abc123", 7781, here);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        found = findHosts(std::chrono::milliseconds(800), here);
    }
    const auto it = std::ranges::find(found, "abc123", &FoundHost::id);
    REQUIRE(it != found.end());
    CHECK(it->name == "Living-Room");
    CHECK(it->url == "http://127.0.0.1:7781");
    found = findHosts(std::chrono::milliseconds(300), here);
    CHECK(std::ranges::find(found, "abc123", &FoundHost::id) == found.end());
}
#endif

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

TEST_CASE("passwords are hashed as the standard says, and never the same way twice") {
    // Known answers for PBKDF2 with HMAC-SHA-256.
    CHECK(checkPassword("password", "1:salt:120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"));
    CHECK(checkPassword("password", "4096:salt:c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a"));
    CHECK_FALSE(checkPassword("Password", "1:salt:120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"));
    const auto one = hashPassword("secret words"), two = hashPassword("secret words");
    CHECK(one != two);
    CHECK(checkPassword("secret words", one));
    for (const char* broken : {"", ":", "::", "1:salt:", "x:salt:120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b",
                               "0:salt:120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b"})
        CHECK_FALSE(checkPassword("password", broken));
}

TEST_CASE("wrong passwords are blocked after five tries too") {
    Access access;
    access.setPassword("open sesame");
    const auto now = Access::Clock::now();
    for (int i = 0; i < 5; ++i) CHECK_FALSE(access.pair("WRONG", "", now));
    CHECK_FALSE(access.pair("open sesame", "", now + std::chrono::seconds(59)));
    CHECK(access.pair("open sesame", "", now + std::chrono::seconds(61)));
}

TEST_CASE("pairing blocks repeated guesses, then recovers") {
    Access access;
    const auto now = Access::Clock::now();
    for (int i = 0; i < 5; ++i) CHECK_FALSE(access.pair("WRONG", "", now));
    CHECK_FALSE(access.pair(access.code(), "", now + std::chrono::seconds(59)));
    const auto token = access.pair(access.code(), "", now + std::chrono::seconds(61));
    REQUIRE(token);
    CHECK(token->size() == 64);
    CHECK(access.isPaired(*token));
    CHECK_FALSE(access.isPaired(""));
}

TEST_CASE("file health works on the host, moves what is in the queue, and can be undone") {
    Fixture f(true);
    f.addMusic();
    const auto plan = [&](const json& body) {
        const auto response = f.client.Post("/api/health/plan", body.dump(), "application/json");
        REQUIRE(response);
        REQUIRE(response->status == 200);
        return json::parse(response->body);
    };
    CHECK(f.post("/api/health/plan", {{"tool", "nonsense"}}) == 400);
    CHECK(f.post("/api/health/plan", {{"tool", "organise"}, {"option", "nonsense"}}) == 400);
    CHECK(f.post("/api/health/apply", {{"id", ""}, {"items", {0}}}) == 409);

    auto list = plan({{"tool", "tags"}});
    REQUIRE(list["items"].size() == 3);
    CHECK(f.post("/api/health/apply", {{"id", list["id"]}, {"items", json::array()}}) == 400);
    REQUIRE(f.post("/api/health/apply", {{"id", list["id"]}, {"items", {0, 1, 2, 99}}}) == 200);
    CHECK(f.post("/api/health/apply", {{"id", list["id"]}, {"items", {0}}}) == 409);  // only once
    f.waitForScan();
    CHECK(f.get("/api/health")["result"]["done"] == 3);

    const auto album = f.get("/api/albums")[0]["id"].get<int>();
    const auto track = f.get("/api/albums/" + std::to_string(album))["tracks"][0]["id"].get<std::int64_t>();
    REQUIRE(f.post("/api/queue/play", {{"tracks", {track}}}) == 200);
    f.post("/api/player/pause");  // the song stays loaded
    const auto old = f.player.queue().at(0).path;

    list = plan({{"tool", "organise"}, {"option", "songs"}, {"rename", true}});
    CHECK(list["leftOut"] == 1);  // the damaged one
    REQUIRE(list["items"].size() == 3);
    REQUIRE(f.post("/api/health/apply", {{"id", list["id"]}, {"items", {0, 1, 2}}}) == 200);
    f.waitForScan();
    auto health = f.get("/api/health");
    CAPTURE(health.dump());
    CHECK(health["undo"]["tool"] == "organise");
    const auto moved = f.player.queue().at(0);
    CHECK(moved.track == track);
    CHECK(moved.path != old);
    CHECK(health["result"]["done"] == 3);

    REQUIRE(f.post("/api/health/undo") == 200);
    f.waitForScan();
    CHECK(f.player.queue().at(0).path == old);
    CHECK(fs::exists(old));
}

TEST_CASE("a song with both another artist and another album spelling is one file to the person") {
    Fixture f(true);
    f.addMusic();
    const auto tag = [&](const char* name, const char* artist, const char* album) {
        REQUIRE(writeTags(f.folder.path / "music" / name,
                          {{"TITLE", {}, {name}}, {"ARTIST", {}, {artist}}, {"ALBUM", {}, {album}}}));
    };
    tag("Ann/One/01 - a.flac", "Ann", "One");
    tag("Ann/One/02 - b.mp3", "ANN", "ONE");
    tag("Ann/Two/01 - c.mp3", "Ann", "One");
    REQUIRE(f.post("/api/library/scan") == 200);
    f.waitForScan();

    const auto response = f.client.Post("/api/health/plan", R"({"tool":"names"})", "application/json");
    REQUIRE(response);
    REQUIRE(response->status == 200);
    const auto items = json::parse(response->body)["items"];
    CAPTURE(items.dump());
    REQUIRE(items.size() == 2);
    CHECK(items[0]["tracks"].size() == 1);
    CHECK(items[0]["tracks"] == items[1]["tracks"]);
}

TEST_CASE("other devices cannot reach file health, even when paired by sharing") {
    Fixture f(false);
    const auto device = f.pair();
    CHECK(f.client.Get("/api/health", device)->status == 404);
    for (const char* path : {"plan", "apply", "undo", "delete", "stop"})
        CHECK(f.client.Post(std::string("/api/health/") + path, device, "{}", "application/json")->status == 404);
}
