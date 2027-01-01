#include "server/network.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace lazy {

std::string localAddress() {
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return {};
    using Socket = SOCKET;
    const Socket invalid = INVALID_SOCKET;
    const auto closeSocket = [](Socket s) { closesocket(s); WSACleanup(); };
#else
    using Socket = int;
    const Socket invalid = -1;
    const auto closeSocket = [](Socket s) { close(s); };
#endif
    std::string result;
    const Socket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s != invalid) {
        // "Connecting" a UDP socket sends nothing. It only makes the system choose
        // the network interface it would use. 192.0.2.1 is reserved for documentation.
        sockaddr_in remote{};
        remote.sin_family = AF_INET;
        remote.sin_port = htons(9);
        inet_pton(AF_INET, "192.0.2.1", &remote.sin_addr);
        sockaddr_in local{};
        socklen_t size = sizeof(local);
        char text[INET_ADDRSTRLEN] = {};
        if (connect(s, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) == 0 &&
            getsockname(s, reinterpret_cast<sockaddr*>(&local), &size) == 0 &&
            inet_ntop(AF_INET, &local.sin_addr, text, sizeof(text)))
            result = text;
    }
    closeSocket(s);
    return result;
}

}  // namespace lazy
