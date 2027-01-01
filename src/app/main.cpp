#include <atomic>
#include <condition_variable>
#include <charconv>
#include <chrono>
#include <csignal>
#include <exception>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "app/scan_command.h"
#include "app/session.h"
#include "audio/player.h"
#include "core/files.h"
#include "desktop/window.h"
#include "server/catalog.h"
#include "server/server.h"

namespace {

std::atomic<bool> quit = false;
static_assert(std::atomic<bool>::is_always_lock_free);

constexpr const char* kHelp =
    "Usage: lazyplayer [options] [music file]\n"
    "       lazyplayer scan --help\n"
    "  --share      let paired devices on the home network connect, for this run\n"
    "  --headless   run without a window (Ctrl+C to stop)\n"
    "  --port N     use port N, and the next one for other devices (default 7780)\n"
    "  --data FOLDER  keep the library in FOLDER\n"
    "  --version    show the version\n"
    "  --help       show this help\n";

// Saves the session every few seconds and at the end, when it has changed.
class SessionSaver {
public:
    SessionSaver(const lazy::Player& player, std::filesystem::path file, std::string saved, bool enabled)
        : player_(player), file_(std::move(file)), saved_(std::move(saved)) {
        if (enabled) thread_ = std::thread([this] { run(); });
    }
    ~SessionSaver() {
        {
            std::scoped_lock lock(mutex_);
            done_ = true;
        }
        wake_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

private:
    void run() {
        std::unique_lock lock(mutex_);
        bool done = false;
        while (!done) {
            done = wake_.wait_for(lock, std::chrono::seconds(10), [this] { return done_; });
            auto text = lazy::saveSession(player_);
            if (text == saved_) continue;
            lazy::writeFile(file_, text);
            saved_ = std::move(text);
        }
    }

    const lazy::Player& player_;
    std::filesystem::path file_;
    std::string saved_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool done_ = false;
    std::thread thread_;
};

int run(const std::vector<std::filesystem::path>& args) {
    if (!args.empty() && args[0] == "scan")
        return lazy::scanCommand({args.begin() + 1, args.end()});

    lazy::ServerOptions options;
    std::filesystem::path track, data;
    bool headless = false;

    for (std::size_t i = 0; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == "--help") {
            std::cout << kHelp;
            return 0;
        } else if (arg == "--version") {
            std::cout << "Lazy Player " LAZY_VERSION "\n";
            return 0;
        } else if (arg == "--share") {
            options.share = true;
        } else if (arg == "--headless") {
            headless = true;
        } else if (arg == "--data" && i + 1 < args.size()) {
            data = args[++i];
        } else if (arg == "--port" && i + 1 < args.size()) {
            const auto text = args[++i].string();
            const auto [end, error] =
                std::from_chars(text.data(), text.data() + text.size(), options.port);
            if (error != std::errc{} || end != text.data() + text.size() || options.port < 1 ||
                options.port > 65534) {
                std::cerr << "The port must be a number from 1 to 65534.\n";
                return 2;
            }
        } else if (track.empty() && !arg.u8string().starts_with(u8"--")) {
            track = std::filesystem::absolute(arg);
        } else {
            std::cerr << kHelp;
            return 2;
        }
    }

    const auto complain = [&](const std::string& message) {
        if (headless) std::cerr << message << "\n";
        else lazy::showError(message);
        return 1;
    };
    if (!headless) {
        lazy::hideOwnConsole();
        lazy::prepareWindowThread();
    }
    if (data.empty()) data = lazy::defaultDataFolder();
    lazy::Catalog catalog(data);
    lazy::Player player;
    if (!player.state().available)
        std::cerr << "No audio output was found. Other devices can still play.\n";

    std::optional<std::int64_t> opened;
    if (!track.empty()) {
        opened = catalog.openFile(track);
        if (!opened)
            return complain("The file could not be opened. MP3, FLAC and WAV are supported so far.");
    }

    options.sharingFile = data / "sharing.json";
    lazy::Server server(player, catalog, options);
    if (!server.start())
        return complain("Port " + std::to_string(options.port) +
                        " is in use. Lazy Player may already be running; if not, choose another with --port.");

    const auto sessionFile = data / "session.json";
    auto saved = lazy::readFile(sessionFile);
    lazy::restoreSession(saved, player, catalog, !opened);
    if (opened) player.setQueue(lazy::queueItems(catalog.tracks({*opened})), 0, false);
    catalog.startScan();  // notice music added since last time
    SessionSaver saver(player, sessionFile, std::move(saved), !opened);

    const auto url = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    std::cout << "This computer: " << url << "\n";
    auto code = server.pairingCode();
    if (server.sharePort())
        std::cout << "Other devices: " << server.shareUrl() << "\nPairing code:  " << code << "\n";
    std::cout << std::flush;
    if (options.share && !server.sharePort())
        std::cerr << "Port " << options.port + 1 << " is in use, so other devices cannot connect.\n";

    if (headless) {
        std::signal(SIGINT, [](int) { quit = true; });
        std::signal(SIGTERM, [](int) { quit = true; });
        while (!quit) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
            if (!server.sharePort() || server.pairingCode() == code) continue;
            code = server.pairingCode();  // it changes when a device is removed
            std::cout << "Pairing code:  " << code << std::endl;
        }
    } else {
        try {
            lazy::runWindow(url);
        } catch (const std::exception& e) {
            return complain(std::string("The window could not open: ") + e.what());
        }
    }
    return 0;
}

int guardedRun(const std::vector<std::filesystem::path>& args) {
    try {
        return run(args);
    } catch (const std::exception& e) {
        std::cerr << "Lazy Player stopped: " << e.what() << "\n";
        return 1;
    }
}

}  // namespace

#ifdef _WIN32
// Declared here because windows.h is large and defines many macros.
extern "C" __declspec(dllimport) int __stdcall SetConsoleOutputCP(unsigned int);

int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(65001);  // UTF-8
    return guardedRun({argv + 1, argv + argc});
}
#else
int main(int argc, char** argv) { return guardedRun({argv + 1, argv + argc}); }
#endif
