#pragma once

namespace lazy {

// Starting by itself when the person signs in, hidden in the tray. Windows only for now.
bool canStartWithSystem();
// False too if it was turned off in Windows' own list of startup apps.
bool startsWithSystem();
bool setStartWithSystem(bool on);  // returns false if Windows refused

}  // namespace lazy
