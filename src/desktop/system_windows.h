#pragma once
#include <windows.h>

#include <memory>

#include "desktop/window.h"

namespace lazy {

// While this exists, a window that the webview library creates on this thread stays hidden.
// The library itself always shows its window.
class KeepHidden {
public:
    KeepHidden();
    ~KeepHidden();
    KeepHidden(const KeepHidden&) = delete;
    KeepHidden& operator=(const KeepHidden&) = delete;

private:
    HHOOK hook_;
};

// The tray icon, media keys and system media controls for a window. Windows only.
class SystemControls {
public:
    SystemControls(HWND window, WindowControls controls);
    ~SystemControls();
    SystemControls(const SystemControls&) = delete;
    SystemControls& operator=(const SystemControls&) = delete;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
