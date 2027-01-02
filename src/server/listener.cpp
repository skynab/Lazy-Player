#include "server/listener.h"

namespace lazy {
namespace {

// Two programs must not share a port, or the second copy would appear to start and
// then receive only some of the requests. The library's own default allows it.
void ownPort(socket_t s) {
#ifdef _WIN32
    const int option = SO_EXCLUSIVEADDRUSE;
#else
    const int option = SO_REUSEADDR;  // here this only means restarting without a wait
#endif
    const int on = 1;
    setsockopt(s, SOL_SOCKET, option, reinterpret_cast<const char*>(&on), sizeof(on));
}

}  // namespace

bool Listener::listen(const std::string& address, int wanted) {
    http.set_socket_options(ownPort);
    if (wanted == 0) {
        port = http.bind_to_any_port(address);
        if (port <= 0) return false;
    } else {
        if (!http.bind_to_port(address, wanted)) return false;
        port = wanted;
    }
    thread = std::thread([this] { http.listen_after_bind(); });
    http.wait_until_ready();
    return true;
}

}  // namespace lazy
