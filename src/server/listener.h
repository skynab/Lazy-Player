#pragma once
#include <httplib.h>  // first: it must come before windows.h

#include <string>
#include <thread>

namespace lazy {

// One port. "shared" is the one for other devices.
struct Listener {
    explicit Listener(bool isShared) : shared(isShared) {}
    bool listen(const std::string& address, int wanted);  // 0 picks a free port; false if it is taken

    httplib::Server http;
    std::thread thread;
    const bool shared;
    int port = 0;
};

}  // namespace lazy
