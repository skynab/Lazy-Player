#include "server/access.h"

#include <algorithm>
#include <cctype>
#include <random>

namespace lazy {
namespace {

// No 0/O or 1/I, which are easy to confuse. 32 characters, so "% 32" is unbiased.
constexpr std::string_view kCodeAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
constexpr std::string_view kHex = "0123456789abcdef";

std::string randomString(std::string_view alphabet, std::size_t length) {
    std::random_device random;  // the operating system's secure source on supported platforms
    std::string out;
    for (std::size_t i = 0; i < length; ++i) out += alphabet[random() % alphabet.size()];
    return out;
}

bool isIpv4(std::string_view s) {
    int parts = 0;
    while (true) {
        const auto dot = s.find('.');
        const auto part = s.substr(0, dot);
        if (part.empty() || part.size() > 3) return false;
        int value = 0;
        for (char c : part) {
            if (c < '0' || c > '9') return false;
            value = value * 10 + (c - '0');
        }
        if (value > 255) return false;
        ++parts;
        if (dot == std::string_view::npos) return parts == 4;
        s.remove_prefix(dot + 1);
    }
}

}  // namespace

Access::Access() : code_(randomString(kCodeAlphabet, 6)) {}

std::optional<std::string> Access::pair(std::string_view code, Clock::time_point now) {
    std::string cleaned;
    for (char c : code)
        if (c != ' ' && c != '-')
            cleaned += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    std::scoped_lock lock(mutex_);
    if (now < blockedUntil_) return std::nullopt;
    if (cleaned != code_) {
        if (++failures_ >= 5) {
            failures_ = 0;
            blockedUntil_ = now + std::chrono::minutes(1);
        }
        return std::nullopt;
    }
    failures_ = 0;
    return *tokens_.insert(randomString(kHex, 64)).first;
}

bool Access::isPaired(const std::string& token) const {
    std::scoped_lock lock(mutex_);
    return tokens_.contains(token);
}

bool isAllowedHost(std::string_view host, bool sharing) {
    host = host.substr(0, host.rfind(':'));
    if (host == "localhost" || host == "127.0.0.1") return true;
    return sharing && isIpv4(host);
}

bool isSameOrigin(std::string_view origin, std::string_view hostHeader) {
    if (origin.empty()) return true;  // not sent by a browser page
    constexpr std::string_view scheme = "http://";
    return origin.starts_with(scheme) && origin.substr(scheme.size()) == hostHeader;
}

std::string cookieValue(std::string_view header, std::string_view name) {
    while (!header.empty()) {
        const auto end = header.find(';');
        auto part = header.substr(0, end);
        while (part.starts_with(' ')) part.remove_prefix(1);
        if (part.size() > name.size() && part.starts_with(name) && part[name.size()] == '=')
            return std::string(part.substr(name.size() + 1));
        if (end == std::string_view::npos) break;
        header.remove_prefix(end + 1);
    }
    return {};
}

}  // namespace lazy
