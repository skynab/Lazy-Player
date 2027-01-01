#include <atomic>
#include <charconv>
#include <chrono>
#include <csignal>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

#include "app/scan_command.h"
#include "audio/player.h"
#include "desktop/window.h"
#include "server/server.h"

namespace {

std::atomic<bool> quit = false;
static_assert(std::atomic<bool>::is_always_lock_free);

constexpr const char* kHelp =
    "Usage: lazyplayer [options] [music file]\n"
    "       lazyplayer scan --help\n"
    "  --share      let paired devices on the home network connect\n"
    "  --headless   run without a window (Ctrl+C to stop)\n"
    "  --port N     use port N (default 7780)\n"
    "  --version    show the version\n"
    "  --help       show this help\n";

int run(const std::vector<std::filesystem::path>& args) {
    if (!args.empty() && args[0] == "scan")
        return lazy::scanCommand({args.begin() + 1, args.end()});

    lazy::ServerOptions options;
    std::filesystem::path track;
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
        } else if (arg == "--port" && i + 1 < args.size()) {
            const auto text = args[++i].string();
            const auto [end, error] =
                std::from_chars(text.data(), text.data() + text.size(), options.port);
            if (error != std::errc{} || end != text.data() + text.size() || options.port < 1 ||
                options.port > 65535) {
                std::cerr << "The port must be a number from 1 to 65535.\n";
                return 2;
            }
        } else if (track.empty() && !arg.u8string().starts_with(u8"--")) {
            track = std::filesystem::absolute(arg);
        } else {
            std::cerr << kHelp;
            return 2;
        }
    }

    if (!headless) lazy::prepareWindowThread();
    lazy::Player player;
    if (!track.empty()) {
        std::error_code error;
        if (!std::filesystem::is_regular_file(track, error)) {
            std::cerr << "The music file was not found.\n";
            return 1;
        }
        if (!player.state().available)
            std::cerr << "No audio output was found. Other devices can still play.\n";
        else if (!player.load(track)) {
            std::cerr << "The file could not be opened. MP3, FLAC and WAV are supported so far.\n";
            return 1;
        }
    }

    lazy::Server server(player, track, options);
    if (!server.start()) {
        std::cerr << "Port " << options.port << " is in use. Choose another with --port.\n";
        return 1;
    }
    const auto url = "http://127.0.0.1:" + std::to_string(server.port()) + "/";
    std::cout << "This computer: " << url << "\n";
    if (options.share)
        std::cout << "Other devices: " << server.shareUrl()
                  << "\nPairing code:  " << server.pairingCode() << "\n";
    std::cout << std::flush;

    if (headless) {
        std::signal(SIGINT, [](int) { quit = true; });
        std::signal(SIGTERM, [](int) { quit = true; });
        while (!quit) std::this_thread::sleep_for(std::chrono::milliseconds(200));
    } else {
        lazy::runWindow(url);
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
