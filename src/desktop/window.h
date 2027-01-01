#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace lazy {

// What the system shows beside its own media controls.
struct NowPlaying {
    bool loaded = false;
    bool playing = false;
    std::string title, artist, album;
    std::string coverUrl;  // "" if there is none
    std::uint64_t key = 0;  // the queue item, which tells the same song played twice apart
    bool operator==(const NowPlaying&) const = default;
};

// How the keyboard's media keys and the tray icon control the player. Called from any thread.
struct WindowControls {
    std::function<NowPlaying()> now;
    std::function<void()> play, pause, next, previous;
    std::function<bool()> keepRunning;  // true if closing the window should leave the program in the tray
    std::function<std::string(const std::string&)> word;  // translates a word of the tray menu
    bool startHidden = false;  // open in the tray, without a window; Windows only
    int port = 0;  // tells copies of the program apart
};

// Call on the main thread before creating a Player, if a window will be shown.
// On Windows the window needs single-threaded COM. The audio library accepts either
// mode but picks multi-threaded if it starts first, and the window then cannot open.
void prepareWindowThread();

// On Windows, hides the console that opens when the program is started from Explorer.
// A console the program was started from is left alone.
void hideOwnConsole();

// Shows a message in a dialog where possible, and always on the error output.
void showError(const std::string& message);

// Brings forward the window of a copy that is already running. Returns false if there is none.
bool showRunningWindow(int port);

bool isRunning(int port);

// Asks such a copy to end, and waits for it. Returns false if it is still running after ten
// seconds. The Windows installer uses this.
bool quitRunningWindow(int port);

// Shows the interface and returns when the program should end.
// Throws std::exception if the window cannot be created.
void runWindow(const std::string& url, WindowControls controls);

}  // namespace lazy
