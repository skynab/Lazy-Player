#include <gio/gio.h>
#include <unistd.h>

#include <string>
#include <string_view>
#include <utility>

#include "desktop/media_keys.h"

// Linux desktops send media keys to programs that offer MPRIS, a D-Bus interface:
// https://specifications.freedesktop.org/mpris-spec/latest/
namespace lazy {
namespace {

constexpr const char* kPath = "/org/mpris/MediaPlayer2";
constexpr const char* kPlayer = "org.mpris.MediaPlayer2.Player";
constexpr const char* kInterfaces = R"(<node>
  <interface name="org.mpris.MediaPlayer2">
    <method name="Raise"/>
    <method name="Quit"/>
    <property name="CanRaise" type="b" access="read"/>
    <property name="CanQuit" type="b" access="read"/>
    <property name="HasTrackList" type="b" access="read"/>
    <property name="Identity" type="s" access="read"/>
    <property name="DesktopEntry" type="s" access="read"/>
    <property name="SupportedUriSchemes" type="as" access="read"/>
    <property name="SupportedMimeTypes" type="as" access="read"/>
  </interface>
  <interface name="org.mpris.MediaPlayer2.Player">
    <method name="Next"/>
    <method name="Previous"/>
    <method name="Pause"/>
    <method name="PlayPause"/>
    <method name="Stop"/>
    <method name="Play"/>
    <method name="Seek"><arg name="Offset" type="x" direction="in"/></method>
    <method name="SetPosition">
      <arg name="TrackId" type="o" direction="in"/>
      <arg name="Position" type="x" direction="in"/>
    </method>
    <method name="OpenUri"><arg name="Uri" type="s" direction="in"/></method>
    <signal name="Seeked"><arg name="Position" type="x"/></signal>
    <property name="PlaybackStatus" type="s" access="read"/>
    <property name="Rate" type="d" access="read"/>
    <property name="MinimumRate" type="d" access="read"/>
    <property name="MaximumRate" type="d" access="read"/>
    <property name="Metadata" type="a{sv}" access="read"/>
    <property name="Position" type="x" access="read"/>
    <property name="CanGoNext" type="b" access="read"/>
    <property name="CanGoPrevious" type="b" access="read"/>
    <property name="CanPlay" type="b" access="read"/>
    <property name="CanPause" type="b" access="read"/>
    <property name="CanSeek" type="b" access="read"/>
    <property name="CanControl" type="b" access="read"/>
  </interface>
</node>)";

// D-Bus refuses text that is not UTF-8.
GVariant* text(const std::string& value) { return g_variant_new_take_string(g_utf8_make_valid(value.c_str(), -1)); }

GVariant* metadata(const NowPlaying& now) {
    GVariantBuilder fields;
    g_variant_builder_init(&fields, G_VARIANT_TYPE("a{sv}"));
    const auto add = [&](const char* name, GVariant* value) { g_variant_builder_add(&fields, "{sv}", name, value); };
    if (!now.loaded) {
        add("mpris:trackid", g_variant_new_object_path("/org/mpris/MediaPlayer2/TrackList/NoTrack"));
        return g_variant_builder_end(&fields);
    }
    const auto id = "/io/github/skynab/lazyplayer/item/" + std::to_string(now.key);
    add("mpris:trackid", g_variant_new_object_path(id.c_str()));
    add("xesam:title", text(now.title));
    if (!now.album.empty()) add("xesam:album", text(now.album));
    if (!now.artist.empty()) {
        GVariant* artist = text(now.artist);
        add("xesam:artist", g_variant_new_array(G_VARIANT_TYPE_STRING, &artist, 1));
    }
    if (!now.coverUrl.empty()) add("mpris:artUrl", text(now.coverUrl));
    return g_variant_builder_end(&fields);
}

// The properties that change. Returns nullptr for any other.
GVariant* changing(const NowPlaying& now, std::string_view name) {
    if (name == "PlaybackStatus") return g_variant_new_string(!now.loaded ? "Stopped" : now.playing ? "Playing" : "Paused");
    if (name == "Metadata") return metadata(now);
    if (name == "CanGoNext" || name == "CanGoPrevious" || name == "CanPlay" || name == "CanPause")
        return g_variant_new_boolean(now.loaded);
    return nullptr;
}

GVariant* fixed(std::string_view name) {
    if (name == "CanRaise" || name == "CanControl") return g_variant_new_boolean(TRUE);
    if (name == "CanQuit" || name == "HasTrackList" || name == "CanSeek") return g_variant_new_boolean(FALSE);
    if (name == "Identity") return g_variant_new_string("Lazy Player");
    if (name == "DesktopEntry") return g_variant_new_string("lazyplayer");  // names packaging/linux/lazyplayer.desktop
    if (name == "SupportedUriSchemes" || name == "SupportedMimeTypes") return g_variant_new_strv(nullptr, 0);
    if (name == "Rate" || name == "MinimumRate" || name == "MaximumRate") return g_variant_new_double(1);
    if (name == "Position") return g_variant_new_int64(0);  // not offered: CanSeek is false and no length is given
    return nullptr;
}

}  // namespace

struct MediaKeys::Impl {
    WindowControls controls;
    std::function<void()> raise;
    GDBusConnection* bus = nullptr;
    GDBusNodeInfo* description = nullptr;
    guint objects[2] = {};
    guint name = 0, timer = 0;
    NowPlaying shown;

    Impl(WindowControls c, std::function<void()> r) : controls(std::move(c)), raise(std::move(r)) {
        bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
        if (!bus) return;
        g_dbus_connection_set_exit_on_close(bus, FALSE);  // otherwise losing the bus ends the program
        description = g_dbus_node_info_new_for_xml(kInterfaces, nullptr);
        if (!description) return;
        shown = controls.now();
        static const GDBusInterfaceVTable functions{call, get, nullptr, {}};
        for (int i = 0; i < 2; ++i) {
            objects[i] = g_dbus_connection_register_object(bus, kPath, description->interfaces[i], &functions, this, nullptr, nullptr);
            if (!objects[i]) return;
        }
        // The process id keeps two copies of the program apart.
        const auto wanted = "org.mpris.MediaPlayer2.lazyplayer.instance" + std::to_string(getpid());
        name = g_bus_own_name_on_connection(bus, wanted.c_str(), G_BUS_NAME_OWNER_FLAGS_NONE, nullptr, nullptr, nullptr, nullptr);
        timer = g_timeout_add(500, [](gpointer self) -> gboolean {
            static_cast<Impl*>(self)->update();
            return G_SOURCE_CONTINUE;
        }, this);
    }

    ~Impl() {
        if (timer) g_source_remove(timer);
        if (name) g_bus_unown_name(name);
        for (const auto object : objects)
            if (object) g_dbus_connection_unregister_object(bus, object);
        if (description) g_dbus_node_info_unref(description);
        if (bus) g_object_unref(bus);
    }

    void update() {
        auto now = controls.now();
        if (now == shown) return;
        shown = std::move(now);
        GVariantBuilder changed;
        g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
        for (const char* property : {"PlaybackStatus", "Metadata", "CanGoNext", "CanGoPrevious", "CanPlay", "CanPause"})
            g_variant_builder_add(&changed, "{sv}", property, changing(shown, property));
        g_dbus_connection_emit_signal(bus, nullptr, kPath, "org.freedesktop.DBus.Properties", "PropertiesChanged",
                                      g_variant_new("(sa{sv}as)", kPlayer, &changed, nullptr), nullptr);
    }

    // Methods that are not offered do nothing, as the specification asks.
    void run(std::string_view method) {
        if (method == "Raise") return raise();
        const auto now = controls.now();
        if (!now.loaded) return;
        if (method == "Play" || (method == "PlayPause" && !now.playing)) controls.play();
        else if (method == "Pause" || method == "PlayPause" || method == "Stop") controls.pause();
        else if (method == "Next") controls.next();
        else if (method == "Previous") controls.previous();
        update();
    }

    static void call(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* method, GVariant*,
                     GDBusMethodInvocation* invocation, gpointer self) {
        static_cast<Impl*>(self)->run(method);
        g_dbus_method_invocation_return_value(invocation, nullptr);
    }

    static GVariant* get(GDBusConnection*, const gchar*, const gchar*, const gchar*, const gchar* property, GError** error,
                         gpointer self) {
        GVariant* value = changing(static_cast<Impl*>(self)->shown, property);
        if (!value) value = fixed(property);
        if (!value) g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property %s", property);
        return value;
    }
};

MediaKeys::MediaKeys(WindowControls controls, std::function<void()> raise)
    : impl_(std::make_unique<Impl>(std::move(controls), std::move(raise))) {}
MediaKeys::~MediaKeys() = default;

}  // namespace lazy
