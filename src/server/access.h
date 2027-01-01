#pragma once
#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>

namespace lazy {

// Decides which devices may use the server. Devices swap a short code, shown on
// the host, for a long random token. Tokens last until the program closes.
class Access {
public:
    using Clock = std::chrono::steady_clock;

    Access();
    const std::string& code() const { return code_; }

    // Returns a new token if the code is right. Five wrong codes block pairing for a minute.
    std::optional<std::string> pair(std::string_view code, Clock::time_point now = Clock::now());
    bool isPaired(const std::string& token) const;

private:
    mutable std::mutex mutex_;
    std::string code_;
    std::unordered_set<std::string> tokens_;
    int failures_ = 0;
    Clock::time_point blockedUntil_{};
};

// Blocks DNS rebinding: a website's own domain name pointed at this computer.
// Only "localhost" and plain IPv4 addresses are accepted, and only loopback when not sharing.
bool isAllowedHost(std::string_view hostHeader, bool sharing);

// True when the request did not come from a page on another website.
bool isSameOrigin(std::string_view origin, std::string_view hostHeader);

std::string cookieValue(std::string_view cookieHeader, std::string_view name);

}  // namespace lazy
