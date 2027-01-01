#include "app/scan_command.h"

#include <chrono>
#include <cstdlib>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

#include "core/library.h"
#include "core/text.h"

namespace lazy {
namespace {

namespace fs = std::filesystem;

constexpr const char* kHelp =
    "Usage: lazyplayer scan [options] [music folder...]\n"
    "Adds the folders to the library and scans it. With no folder, scans the folders added before.\n"
    "Music files are only read, never changed.\n"
    "  --list         list every album and its tracks\n"
    "  --attention    list every file that may need a look\n"
    "  --data FOLDER  keep the library in FOLDER\n";

fs::path environmentFolder(const char* name) {
#ifdef _WIN32
    wchar_t* value = nullptr;
    std::size_t size = 0;
    if (_wdupenv_s(&value, &size, fs::path(name).c_str()) != 0 || !value) return {};
    fs::path result(value);
    std::free(value);
    return result;
#else
    const char* value = std::getenv(name);
    return value ? fs::path(value) : fs::path();
#endif
}

std::string duration(std::int64_t ms) {
    const auto seconds = std::to_string(ms / 1000 % 60);
    return std::to_string(ms / 60000) + ":" + (seconds.size() < 2 ? "0" : "") + seconds;
}

}  // namespace

fs::path defaultDataFolder() {
#if defined(_WIN32)
    const auto base = environmentFolder("LOCALAPPDATA");
#elif defined(__APPLE__)
    const auto home = environmentFolder("HOME");
    const auto base = home.empty() ? home : home / "Library" / "Application Support";
#else
    auto base = environmentFolder("XDG_DATA_HOME");
    if (const auto home = environmentFolder("HOME"); base.empty() && !home.empty())
        base = home / ".local" / "share";
#endif
    if (base.empty()) throw std::runtime_error("no data folder was found; choose one with --data");
    return base / "Lazy Player";
}

int scanCommand(const std::vector<fs::path>& args) {
    std::vector<fs::path> folders;
    fs::path data;
    bool list = false, attention = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "--help") {
            std::cout << kHelp;
            return 0;
        } else if (args[i] == "--list") {
            list = true;
        } else if (args[i] == "--attention") {
            attention = true;
        } else if (args[i] == "--data" && i + 1 < args.size()) {
            data = args[++i];
        } else if (toUtf8(args[i]).starts_with("--")) {
            std::cerr << kHelp;
            return 2;
        } else {
            folders.push_back(args[i]);
        }
    }
    if (data.empty()) data = defaultDataFolder();
    fs::create_directories(data);
    Library library(data / "library.db");
    for (const auto& folder : folders)
        if (!library.addFolder(folder)) {
            std::cerr << "Folder not found: " << toUtf8(folder) << "\n";
            return 1;
        }
    if (library.folders().empty()) {
        std::cerr << "No music folders yet. Try: lazyplayer scan \"path/to/music\"\n";
        return 1;
    }

    const auto start = std::chrono::steady_clock::now();
    const auto result = library.scan([](int done, int total) {
        if (total) std::cerr << "\rReading " << done << " of " << total << std::flush;
        if (total && done == total) std::cerr << "\n";
        return true;
    });
    const std::chrono::duration<double> took = std::chrono::steady_clock::now() - start;

    const auto counts = library.counts();
    const auto items = library.needsAttention();
    std::cout << "Scanned " << result.found << " files in " << duration(static_cast<std::int64_t>(took.count() * 1000))
              << " (" << result.added << " new, " << result.updated << " changed, " << result.unchanged
              << " unchanged, " << result.missing << " newly missing)\n"
              << "Library: " << counts.tracks << " tracks, " << counts.albums << " albums, " << counts.artists
              << " artists";
    if (counts.unavailable) std::cout << ", " << counts.unavailable << " tracks unavailable";
    std::cout << "\n";
    for (const auto& folder : result.offlineFolders) std::cout << "Not connected: " << folder << "\n";
    for (const auto& folder : result.unreadableFolders) std::cout << "Could not read: " << folder << "\n";

    if (list)
        for (const auto& album : library.albums()) {
            std::cout << "\n" << album.artist << " - " << album.title;
            if (album.year) std::cout << " (" << album.year << ")";
            std::cout << (album.artwork.empty() ? " [no cover]" : "") << "\n";
            for (const auto& t : library.albumTracks(album.id)) {
                std::cout << "  ";
                if (album.discs > 1) std::cout << std::max(t.disc, 1) << "-";
                std::cout << t.track << ". " << t.title;
                if (t.artist != album.artist) std::cout << " - " << t.artist;
                std::cout << " [" << duration(t.durationMs) << "]\n";
            }
        }

    std::map<std::string, int> reasons;
    for (const auto& item : items) ++reasons[item.reason];
    if (!items.empty()) {
        std::cout << "\nMay need a look:\n";
        for (const auto& [reason, count] : reasons) std::cout << "  " << reason << ": " << count << "\n";
        if (attention)
            for (const auto& item : items) std::cout << "  [" << item.reason << "] " << item.path << "\n";
        else
            std::cout << "  Use --attention to list the files.\n";
    }
    return 0;
}

}  // namespace lazy
