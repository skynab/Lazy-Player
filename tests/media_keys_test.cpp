// Linux only. Talks to the media keys over a D-Bus of its own, as a desktop would.
#include <doctest/doctest.h>
#include <gio/gio.h>
#include <unistd.h>

#include <string>

#include "desktop/media_keys.h"

using namespace lazy;

namespace {

constexpr const char* kPlayer = "org.mpris.MediaPlayer2.Player";

// The media keys answer on this thread, so waiting has to keep its event loop going.
template <typename Done>
bool waitFor(Done done) {
    const auto end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!done()) {
        if (g_get_monotonic_time() > end) return false;
        if (!g_main_context_iteration(nullptr, FALSE)) g_usleep(1000);
    }
    return true;
}

struct Desktop {
    GDBusConnection* bus;
    std::string player = "org.mpris.MediaPlayer2.lazyplayer.instance" + std::to_string(getpid());

    // The answer, or nullptr if it was an error. The caller frees it.
    GVariant* call(const std::string& name, const char* path, const char* interface, const char* method, GVariant* arguments) {
        struct Reply {
            bool done = false;
            GVariant* value = nullptr;
        } reply;
        g_dbus_connection_call(bus, name.c_str(), path, interface, method, arguments, nullptr, G_DBUS_CALL_FLAGS_NONE, 4000, nullptr,
                               [](GObject* source, GAsyncResult* result, gpointer data) {
                                   auto& r = *static_cast<Reply*>(data);
                                   r.value = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, nullptr);
                                   r.done = true;
                               }, &reply);
        while (!reply.done) g_main_context_iteration(nullptr, TRUE);  // ends after 4 seconds at most
        return reply.value;
    }

    bool running() {
        GVariant* answer = call("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner",
                                g_variant_new("(s)", player.c_str()));
        gboolean owned = FALSE;
        if (answer) {
            g_variant_get(answer, "(b)", &owned);
            g_variant_unref(answer);
        }
        return owned;
    }

    bool press(const char* method, const char* interface = kPlayer) {
        GVariant* answer = call(player, "/org/mpris/MediaPlayer2", interface, method, nullptr);
        if (answer) g_variant_unref(answer);
        return answer != nullptr;
    }

    // As text, such as "'Playing'". "" if there is no such property.
    std::string read(const char* property, const char* interface = kPlayer) {
        GVariant* answer = call(player, "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "Get",
                                g_variant_new("(ss)", interface, property));
        if (!answer) return {};
        GVariant* value = nullptr;
        g_variant_get(answer, "(v)", &value);
        gchar* printed = g_variant_print(value, FALSE);
        std::string out = printed;
        g_free(printed);
        g_variant_unref(value);
        g_variant_unref(answer);
        return out;
    }
};

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

}  // namespace

TEST_CASE("media keys control the player on Linux") {
    GTestDBus* daemon = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(daemon);
    Desktop desktop{g_dbus_connection_new_for_address_sync(
        g_test_dbus_get_bus_address(daemon),
        static_cast<GDBusConnectionFlags>(G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT |
                                          G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION),
        nullptr, nullptr, nullptr)};
    REQUIRE(desktop.bus);
    {
        NowPlaying now;
        int next = 0, previous = 0, raised = 0, signals = 0;
        WindowControls controls;
        controls.now = [&] { return now; };
        controls.play = [&] { now.playing = true; };
        controls.pause = [&] { now.playing = false; };
        controls.next = [&] { ++next; };
        controls.previous = [&] { ++previous; };
        const MediaKeys keys(controls, [&] { ++raised; });
        REQUIRE(waitFor([&] { return desktop.running(); }));
        CHECK(desktop.read("Identity", "org.mpris.MediaPlayer2") == "'Lazy Player'");

        // Nothing to play yet.
        CHECK(desktop.read("PlaybackStatus") == "'Stopped'");
        CHECK(desktop.read("CanPlay") == "false");
        CHECK(desktop.press("PlayPause"));
        CHECK(desktop.press("Next"));
        CHECK_FALSE(now.playing);
        CHECK(next == 0);

        // A new track is announced without being asked for.
        const auto listener = g_dbus_connection_signal_subscribe(
            desktop.bus, desktop.player.c_str(), "org.freedesktop.DBus.Properties", "PropertiesChanged", "/org/mpris/MediaPlayer2",
            kPlayer, G_DBUS_SIGNAL_FLAGS_NONE,
            [](GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar*, GVariant*, gpointer count) {
                ++*static_cast<int*>(count);
            }, &signals, nullptr);
        now.loaded = true;
        now.key = 7;
        now.title = "Caf\xC3\xA9";
        now.artist = "Someone";
        now.album = "Bad \xFF text";  // must not break the connection
        now.coverUrl = "http://127.0.0.1:7780/api/artwork/abc";
        CHECK(waitFor([&] { return signals > 0; }));
        CHECK(desktop.read("PlaybackStatus") == "'Paused'");
        CHECK(desktop.read("CanPlay") == "true");
        const auto metadata = desktop.read("Metadata");
        CHECK(contains(metadata, "/item/7"));
        CHECK(contains(metadata, "Caf\xC3\xA9"));
        CHECK(contains(metadata, "['Someone']"));
        CHECK(contains(metadata, now.coverUrl));

        CHECK(desktop.press("PlayPause"));
        CHECK(now.playing);
        CHECK(desktop.read("PlaybackStatus") == "'Playing'");
        CHECK(desktop.press("PlayPause"));
        CHECK_FALSE(now.playing);
        CHECK(desktop.press("Play"));
        CHECK(now.playing);
        CHECK(desktop.press("Pause"));
        CHECK_FALSE(now.playing);
        CHECK(desktop.press("Next"));
        CHECK(next == 1);
        CHECK(desktop.press("Previous"));
        CHECK(previous == 1);
        CHECK(desktop.press("Raise", "org.mpris.MediaPlayer2"));
        CHECK(raised == 1);
        CHECK(desktop.read("Nonsense").empty());
        g_dbus_connection_signal_unsubscribe(desktop.bus, listener);
    }
    CHECK(waitFor([&] { return !desktop.running(); }));
    g_object_unref(desktop.bus);
    g_test_dbus_down(daemon);
    g_object_unref(daemon);
}
