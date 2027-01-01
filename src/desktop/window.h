#pragma once
#include <string>

namespace lazy {

// Call on the main thread before creating a Player, if a window will be shown.
// On Windows the window needs single-threaded COM. The audio library accepts either
// mode but picks multi-threaded if it starts first, and the window then cannot open.
void prepareWindowThread();

// Shows the interface and returns when the window is closed.
// Throws std::exception if the window cannot be created.
void runWindow(const std::string& url);

}  // namespace lazy
