#pragma once
#include <functional>
#include <memory>

#include "desktop/window.h"

namespace lazy {

// The keyboard's media keys, and what the system shows as playing, on macOS and Linux. Windows
// has these in SystemControls. Needs a running event loop on the thread that creates it.
// Without these the player still works, so failure is not reported.
class MediaKeys {
public:
    // "raise" brings the window forward. Only Linux asks for it.
    MediaKeys(WindowControls controls, std::function<void()> raise);
    ~MediaKeys();
    MediaKeys(const MediaKeys&) = delete;
    MediaKeys& operator=(const MediaKeys&) = delete;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace lazy
