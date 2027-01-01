#pragma once
#include <string>

namespace lazy {

// Call on the main thread before creating a Player, if a window will be shown.
// On Windows the window needs single-threaded COM. The audio library accepts either
// mode but picks multi-threaded if it starts first, and the window then cannot open.
void prepareWindowThread();

// On Windows, hides the console that opens when the program is started from Explorer.
// A console the program was started from is left alone.
void hideOwnConsole();

// Shows a message in a dialog where possible, and always on the error output.
void showError(const std::string& message);

// Shows the interface and returns when the window is closed.
// Throws std::exception if the window cannot be created.
void runWindow(const std::string& url);

}  // namespace lazy
