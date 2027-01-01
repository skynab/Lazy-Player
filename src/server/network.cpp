#include "server/network.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdint>

namespace lazy {
namespace {

#ifdef _WIN32
[[maybe_unused]] const bool started = [] {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;  // lasts for the life of the program
}();
using Socket = SOCKET;
const Socket kInvalid = INVALID_SOCKET;
void closeSocket(Socket s) { closesocket(s); }
#else
using Socket = int;
const Socket kInvalid = -1;
void closeSocket(Socket s) { close(s); }
#endif

std::string toText(const in_addr& address) {
    char text[INET_ADDRSTRLEN] = {};
    return inet_ntop(AF_INET, &address, text, sizeof(text)) ? text : "";
}

// The ranges that home routers hand out. Leaves out most VPNs, and the
// addresses that computers give themselves when there is no network.
bool isHomeAddress(const in_addr& address) {
    const std::uint32_t ip = ntohl(address.s_addr);
    return (ip >> 24) == 10 || (ip >> 20) == (172u << 4 | 1) || (ip >> 16) == (192u << 8 | 168);
}

// The address the system would use to reach other networks, or 0.
in_addr defaultAddress() {
    sockaddr_in local{};
    const Socket s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kInvalid) return local.sin_addr;
    // "Connecting" a UDP socket sends nothing. It only makes the system choose
    // the network interface it would use. 192.0.2.1 is reserved for documentation.
    sockaddr_in remote{};
    remote.sin_family = AF_INET;
    remote.sin_port = htons(9);
    inet_pton(AF_INET, "192.0.2.1", &remote.sin_addr);
    socklen_t size = sizeof(local);
    if (connect(s, reinterpret_cast<sockaddr*>(&remote), sizeof(remote)) != 0 ||
        getsockname(s, reinterpret_cast<sockaddr*>(&local), &size) != 0)
        local = {};
    closeSocket(s);
    return local.sin_addr;
}

std::vector<in_addr> allAddresses() {
    std::vector<in_addr> out;
#ifdef _WIN32
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG size = 32 * 1024;
    std::vector<std::uint64_t> buffer;  // 64-bit items, for alignment
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 3 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        buffer.resize(size / 8 + 1);
        result = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR) return out;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
            out.push_back(reinterpret_cast<sockaddr_in*>(u->Address.lpSockaddr)->sin_addr);
    }
#else
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0) return out;
    for (auto* a = list; a; a = a->ifa_next)
        if (a->ifa_addr && a->ifa_addr->sa_family == AF_INET && (a->ifa_flags & IFF_UP))
            out.push_back(reinterpret_cast<sockaddr_in*>(a->ifa_addr)->sin_addr);
    freeifaddrs(list);
#endif
    return out;
}

}  // namespace

std::vector<std::string> localAddresses() {
    std::vector<std::string> out;
    const auto preferred = defaultAddress();
    if (isHomeAddress(preferred)) out.push_back(toText(preferred));
    for (const auto& address : allAddresses())
        if (isHomeAddress(address) && std::ranges::find(out, toText(address)) == out.end())
            out.push_back(toText(address));
    // An unusual network is better than none.
    if (out.empty() && preferred.s_addr != 0 && (ntohl(preferred.s_addr) >> 24) != 127)
        out.push_back(toText(preferred));
    return out;
}

std::string computerName() {
    char name[256] = {};
    if (gethostname(name, sizeof(name) - 1) != 0 || !name[0]) return "Lazy Player";
    const std::string text = name;
    return text.substr(0, text.find('.'));
}

}  // namespace lazy
