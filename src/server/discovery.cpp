#include "server/discovery.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/select.h>
#endif

#include <mdns.h>

#include <algorithm>
#include <array>
#include <string_view>

#include "server/network.h"

namespace lazy {
namespace {

using Clock = std::chrono::steady_clock;
constexpr std::string_view kService = "_lazyplayer._tcp.local.";
constexpr std::size_t kPacket = 2048;

// Larger than the packets that are accepted, because the library may look a few
// bytes past the end of a damaged one.
struct alignas(8) Buffer {
    std::array<char, kPacket + 256> bytes{};
};

// One socket for each of this computer's networks. Port 0 picks any free port.
class Sockets {
public:
    Sockets(const std::vector<std::string>& addresses, int port) {
        for (const auto& text : addresses) {
            sockaddr_in address{};
            address.sin_family = AF_INET;
            address.sin_port = htons(static_cast<std::uint16_t>(port));
#ifdef __APPLE__
            address.sin_len = sizeof(address);
#endif
            if (inet_pton(AF_INET, text.c_str(), &address.sin_addr) != 1) continue;
            if (const int s = mdns_socket_open_ipv4(&address); s >= 0) sockets_.push_back({s, address});
        }
    }
    ~Sockets() {
        for (const auto& s : sockets_) mdns_socket_close(s.handle);
    }
    Sockets(const Sockets&) = delete;
    Sockets& operator=(const Sockets&) = delete;

    struct Item {
        int handle;
        sockaddr_in address;
    };
    const std::vector<Item>& all() const { return sockets_; }

    // Waits for packets, then calls "use" for each socket that has some.
    template <typename Use>
    void wait(std::chrono::milliseconds time, const Use& use) const {
        if (sockets_.empty()) return std::this_thread::sleep_for(time);
        fd_set set;
        FD_ZERO(&set);
        int highest = 0;
        for (const auto& s : sockets_) {
#ifdef _WIN32
            FD_SET(static_cast<SOCKET>(s.handle), &set);
#else
            FD_SET(s.handle, &set);
#endif
            highest = std::max(highest, s.handle);
        }
        timeval timeout{};
        timeout.tv_sec = static_cast<decltype(timeout.tv_sec)>(time.count() / 1000);
        timeout.tv_usec = static_cast<decltype(timeout.tv_usec)>(time.count() % 1000 * 1000);
        if (select(highest + 1, &set, nullptr, nullptr, &timeout) <= 0) return;
        for (const auto& s : sockets_)
#ifdef _WIN32
            if (FD_ISSET(static_cast<SOCKET>(s.handle), &set)) use(s);
#else
            if (FD_ISSET(s.handle, &set)) use(s);
#endif
    }

private:
    std::vector<Item> sockets_;
};

mdns_string_t view(std::string_view text) { return {text.data(), text.size()}; }

bool sameName(std::string_view a, std::string_view b) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    return std::ranges::equal(a, b, {}, lower, lower);
}

// A DNS name part: at most 63 bytes, without dots or control characters.
std::string label(std::string text) {
    for (char& c : text)
        if (c == '.' || static_cast<unsigned char>(c) < 32) c = '-';
    std::size_t length = std::min<std::size_t>(text.size(), 63);
    // Do not cut a UTF-8 character in half.
    while (length < text.size() && length > 0 && (static_cast<unsigned char>(text[length]) & 0xC0) == 0x80) --length;
    text.resize(length);
    return text.empty() ? "Lazy Player" : text;
}

struct Answer {
    std::string instance, host, id;
    int port;
    const sockaddr_in* address;
};

int answerQuestion(int sock, const sockaddr* from, std::size_t fromSize, mdns_entry_type_t entry,
                   std::uint16_t queryId, std::uint16_t type, std::uint16_t cls, std::uint32_t, const void* data,
                   std::size_t size, std::size_t nameOffset, std::size_t, std::size_t, std::size_t, void* user) {
    if (entry != MDNS_ENTRYTYPE_QUESTION || (type != MDNS_RECORDTYPE_PTR && type != MDNS_RECORDTYPE_ANY)) return 0;
    char text[256];
    const auto name = mdns_string_extract(data, size, &nameOffset, text, sizeof(text));
    if (!sameName({name.str, name.length}, kService)) return 0;

    const auto& a = *static_cast<const Answer*>(user);
    const auto record = [](std::string_view owner, mdns_record_type_t recordType) {
        mdns_record_t r{};
        r.name = view(owner);
        r.type = recordType;
        return r;
    };
    auto service = record(kService, MDNS_RECORDTYPE_PTR);
    service.data.ptr.name = view(a.instance);
    std::array extra{record(a.instance, MDNS_RECORDTYPE_SRV), record(a.instance, MDNS_RECORDTYPE_TXT),
                     record(a.host, MDNS_RECORDTYPE_A)};
    extra[0].data.srv.name = view(a.host);
    extra[0].data.srv.port = static_cast<std::uint16_t>(a.port);
    extra[1].data.txt.key = view("id");
    extra[1].data.txt.value = view(a.id);
    extra[2].data.a.addr = *a.address;

    Buffer out;
    if (cls & MDNS_UNICAST_RESPONSE)
        mdns_query_answer_unicast(sock, from, fromSize, out.bytes.data(), kPacket, queryId,
                                  static_cast<mdns_record_type_t>(type), kService.data(), kService.size(), service,
                                  nullptr, 0, extra.data(), extra.size());
    else
        mdns_query_answer_multicast(sock, out.bytes.data(), kPacket, service, nullptr, 0, extra.data(), extra.size());
    return 0;
}

// What one reply says.
struct Reply {
    std::string name, id, address;
    int port = 0;
};

int readRecord(int, const sockaddr* from, std::size_t, mdns_entry_type_t, std::uint16_t, std::uint16_t type,
               std::uint16_t, std::uint32_t, const void* data, std::size_t size, std::size_t nameOffset, std::size_t,
               std::size_t offset, std::size_t length, void* user) {
    auto& reply = *static_cast<Reply*>(user);
    if (type != MDNS_RECORDTYPE_SRV && type != MDNS_RECORDTYPE_TXT) return 0;
    char text[256];
    const auto name = mdns_string_extract(data, size, &nameOffset, text, sizeof(text));
    const std::string_view owner(name.str, name.length);
    if (owner.size() <= kService.size() + 1 || !sameName(owner.substr(owner.size() - kService.size()), kService))
        return 0;  // some other kind of service
    if (type == MDNS_RECORDTYPE_SRV) {
        reply.name = owner.substr(0, owner.size() - kService.size() - 1);
        char target[256];
        reply.port = mdns_record_parse_srv(data, size, offset, length, target, sizeof(target)).port;
        // The sender's own address can certainly be reached; one named in the reply may not be.
        char address[INET_ADDRSTRLEN] = {};
        if (from->sa_family == AF_INET &&
            inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(from)->sin_addr, address, sizeof(address)))
            reply.address = address;
    } else {
        std::array<mdns_record_txt_t, 8> items;
        const auto n = mdns_record_parse_txt(data, size, offset, length, items.data(), items.size());
        for (std::size_t i = 0; i < n; ++i)
            if (std::string_view(items[i].key.str, items[i].key.length) == "id")
                reply.id.assign(items[i].value.str, items[i].value.length);
    }
    return 0;
}

}  // namespace

Announcer::Announcer(std::string name, std::string id, int port, std::vector<std::string> addresses)
    : name_(label(std::move(name))), id_(std::move(id)), port_(port), addresses_(std::move(addresses)) {
    thread_ = std::thread([this] { run(); });
}

Announcer::~Announcer() {
    stopping_ = true;
    thread_.join();
}

void Announcer::run() {
    Buffer buffer;
    const bool follow = addresses_.empty();
    while (!stopping_) {
        if (follow) addresses_ = localAddresses();
        const Sockets sockets(addresses_, MDNS_PORT);
        Answer answer{name_ + "." + std::string(kService), name_ + ".local.", id_, port_, nullptr};
        auto check = Clock::now() + std::chrono::seconds(10);
        while (!stopping_) {
            sockets.wait(std::chrono::milliseconds(250), [&](const auto& s) {
                answer.address = &s.address;
                mdns_socket_listen(s.handle, buffer.bytes.data(), kPacket, answerQuestion, &answer);
            });
            if (!follow || Clock::now() < check) continue;
            if (localAddresses() != addresses_) break;  // open new sockets
            check = Clock::now() + std::chrono::seconds(10);
        }
    }
}

std::vector<FoundHost> findHosts(std::chrono::milliseconds wait, std::vector<std::string> addresses) {
    if (addresses.empty()) addresses = localAddresses();
    const Sockets sockets(addresses, 0);
    std::vector<FoundHost> found;
    Buffer buffer;
    const auto ask = [&] {
        for (const auto& s : sockets.all())
            mdns_query_send(s.handle, MDNS_RECORDTYPE_PTR, kService.data(), kService.size(), buffer.bytes.data(),
                            kPacket, 0);
    };
    const auto start = Clock::now();
    bool askedAgain = false;
    ask();
    while (Clock::now() - start < wait) {
        if (!askedAgain && Clock::now() - start > wait / 2) {
            askedAgain = true;  // packets can get lost on Wi-Fi
            ask();
        }
        sockets.wait(std::chrono::milliseconds(50), [&](const auto& s) {
            Reply r;
            mdns_query_recv(s.handle, buffer.bytes.data(), kPacket, readRecord, &r, 0);
            if (r.port == 0 || r.id.empty() || r.address.empty() || found.size() >= 50 ||
                std::ranges::find(found, r.id, &FoundHost::id) != found.end())
                return;
            found.push_back({r.id, r.name, "http://" + r.address + ":" + std::to_string(r.port)});
        });
    }
    return found;
}

}  // namespace lazy
