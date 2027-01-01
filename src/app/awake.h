#pragma once

namespace lazy {

// Keeps the computer from going to sleep by itself, while "on". The screen may still turn
// off. Works on Windows and macOS; does nothing elsewhere.
class KeepAwake {
public:
    ~KeepAwake() { set(false); }
    void set(bool on);

private:
    bool on_ = false;
    void* request_ = nullptr;
};

}  // namespace lazy
