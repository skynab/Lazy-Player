#include <httplib.h>

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>

#include "audio/player.h"
#include "server/access.h"
#include "server/server.h"

using namespace lazy;
using nlohmann::json;
namespace fs = std::filesystem;

static const fs::path kTrack = fs::path(TEST_DATA_DIR) / "tone.flac";

namespace {
struct Fixture {
    Player player{Player::Output::None};
    Server server;
    httplib::Client client;

    explicit Fixture(bool trusted, const fs::path& track = kTrack, bool share = false)
        : server(player, track, {.port = 0, .share = share, .trustThisComputer = trusted}),
          client("127.0.0.1", start(track)) {}

    int start(const fs::path& track) {
        REQUIRE(player.load(track));
        REQUIRE(server.start());
        return server.port();
    }
    std::string host() const { return "127.0.0.1:" + std::to_string(server.port()); }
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

    auto state = json::parse(f.client.Get("/api/state")->body);
    CHECK(state["isHost"] == true);
    CHECK(state["track"]["title"] == "tone");
    CHECK_FALSE(state.contains("sharing"));

    auto played = f.client.Post("/api/player/play");
    CHECK(json::parse(played->body)["player"]["playing"] == true);
    CHECK(f.client.Post("/api/player/seek", R"({"value":4})", "application/json")->status == 200);
    CHECK(f.player.state().position == doctest::Approx(4).epsilon(0.05));
    CHECK(f.client.Post("/api/player/seek", "nonsense", "application/json")->status == 400);
    CHECK(f.client.Post("/api/player/seek", R"({"value":"x"})", "application/json")->status == 400);
}

TEST_CASE("the original file is streamed, with ranges for seeking") {
    Fixture f(true);
    const auto original = contents(kTrack);
    auto whole = f.client.Get("/api/stream");
    CHECK(whole->status == 200);
    CHECK(whole->get_header_value("Content-Type") == "audio/flac");
    CHECK(whole->body == original);

    auto part = f.client.Get("/api/stream", httplib::Headers{httplib::make_range_header({{1000, 1999}})});
    CHECK(part->status == 206);
    CHECK(part->body == original.substr(1000, 1000));
}

TEST_CASE("streams file names in any language") {
    const auto copy = fs::temp_directory_path() / u8"lazy 音楽 é.flac";
    fs::copy_file(kTrack, copy, fs::copy_options::overwrite_existing);
    {
        Fixture f(true, copy);
        CHECK(f.client.Get("/api/stream")->body.size() == fs::file_size(kTrack));
    }
    fs::remove(copy);
}

TEST_CASE("an unpaired device is refused until it gives the code") {
    Fixture f(false);
    CHECK(f.client.Get("/")->status == 200);  // the page that asks for the code
    CHECK(f.client.Get("/api/state")->status == 401);
    CHECK(f.client.Get("/api/stream")->status == 401);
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
