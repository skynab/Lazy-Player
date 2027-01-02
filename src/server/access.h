#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lazy {

struct Device {
    std::string id;     // public: names the device when removing it
    std::string name;   // such as "iPhone"
    std::string token;  // secret: only the device itself should know it
    std::int64_t seen = 0;  // last use, in seconds since 1970, updated every few minutes
};

// Decides which devices may use the server. Devices swap a short code, shown on
// the host, for a long random token, which works until the host removes the device.
// With a password, they have to give that instead, and the code does not work.
class Access {
public:
    using Clock = std::chrono::steady_clock;

    // Called with what to save after every change, while the object is locked.
    using Changed = std::function<void(const std::vector<Device>&, const std::string& passwordHash)>;
    explicit Access(std::vector<Device> devices = {}, Changed changed = {}, std::string passwordHash = {});

    std::string code() const;  // "" if a password is needed instead
    bool hasPassword() const;
    // "" for none. Setting one also removes every device, so that all of them have to give it.
    void setPassword(const std::string& password);

    // Returns a new token if the code, or the password if there is one, is right. Five wrong
    // ones block pairing for a minute.
    std::optional<std::string> pair(std::string_view secret, std::string name = {},
                                    Clock::time_point now = Clock::now());
    bool isPaired(const std::string& token);

    std::vector<Device> devices() const;
    // Also changes the code, so the device cannot come back with the one it knows.
    bool remove(const std::string& id);
    void save() const;  // calls "changed" now

private:
    mutable std::mutex mutex_;
    std::string code_;
    std::vector<Device> devices_;
    Changed changed_;
    std::string passwordHash_;  // "" for none
    int failures_ = 0;
    Clock::time_point blockedUntil_{};
};

// A short name for the device a browser runs on, such as "iPhone" or "Windows PC (Firefox)".
std::string deviceName(std::string_view userAgent);

std::string randomId();

// Blocks DNS rebinding: a website's own domain name pointed at this computer.
// Only "localhost" and plain IPv4 addresses are accepted, and only loopback when not sharing.
bool isAllowedHost(std::string_view hostHeader, bool sharing);

// True when the request did not come from a page on another website.
bool isSameOrigin(std::string_view origin, std::string_view hostHeader);

std::string cookieValue(std::string_view cookieHeader, std::string_view name);

}  // namespace lazy
