#pragma once
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

namespace lazy {

// Copies of Lazy Player find each other on the home network with multicast DNS.
// Nothing leaves the local network.

// Answers other copies that are looking, until it is destroyed.
class Announcer {
public:
    // "id" lets a copy recognise itself. With no addresses, it uses localAddresses()
    // and follows changes, such as joining another Wi-Fi network.
    Announcer(std::string name, std::string id, int port, std::vector<std::string> addresses = {});
    ~Announcer();
    Announcer(const Announcer&) = delete;
    Announcer& operator=(const Announcer&) = delete;

private:
    void run();

    std::string name_, id_;
    int port_;
    std::vector<std::string> addresses_;
    std::atomic<bool> stopping_ = false;
    std::thread thread_;
};

struct FoundHost {
    std::string id, name, url;
};

// Looks for copies that are sharing. Takes as long as "wait".
std::vector<FoundHost> findHosts(std::chrono::milliseconds wait, std::vector<std::string> addresses = {});

}  // namespace lazy
