#include "server/access.h"

#include <algorithm>
#include <cctype>
#include <random>

#include "server/password.h"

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

std::int64_t unixTime() {
    using namespace std::chrono;
    return duration_cast<seconds>(system_clock::now().time_since_epoch()).count();
}

std::string newCode() { return randomString(kCodeAlphabet, 6); }

}  // namespace

Access::Access(std::vector<Device> devices, Changed changed, std::string passwordHash)
    : code_(newCode()), devices_(std::move(devices)), changed_(std::move(changed)), passwordHash_(std::move(passwordHash)) {}

std::string Access::code() const {
    std::scoped_lock lock(mutex_);
    return passwordHash_.empty() ? code_ : "";
}

bool Access::hasPassword() const {
    std::scoped_lock lock(mutex_);
    return !passwordHash_.empty();
}

void Access::setPassword(const std::string& password) {
    auto hash = password.empty() ? "" : hashPassword(password);  // slow, so before the lock
    std::scoped_lock lock(mutex_);
    passwordHash_ = std::move(hash);
    if (!passwordHash_.empty()) devices_.clear();
    code_ = newCode();
    if (changed_) changed_(devices_, passwordHash_);
}

std::optional<std::string> Access::pair(std::string_view secret, std::string name, Clock::time_point now) {
    std::string cleaned;
    for (char c : secret)
        if (c != ' ' && c != '-')
            cleaned += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));

    std::scoped_lock lock(mutex_);
    if (now < blockedUntil_) return std::nullopt;
    if (!(passwordHash_.empty() ? sameSecret(cleaned, code_) : checkPassword(std::string(secret), passwordHash_))) {
        if (++failures_ >= 5) {
            failures_ = 0;
            blockedUntil_ = now + std::chrono::minutes(1);
        }
        return std::nullopt;
    }
    failures_ = 0;
    devices_.push_back({randomId(), std::move(name), randomString(kHex, 64), unixTime()});
    if (changed_) changed_(devices_, passwordHash_);
    return devices_.back().token;
}

bool Access::isPaired(const std::string& token) {
    if (token.empty()) return false;
    std::scoped_lock lock(mutex_);
    const auto it = std::ranges::find_if(devices_, [&](const Device& d) { return sameSecret(d.token, token); });
    if (it == devices_.end()) return false;
    if (const auto now = unixTime(); now - it->seen >= 600 || now < it->seen) {
        it->seen = now;
        if (changed_) changed_(devices_, passwordHash_);
    }
    return true;
}

std::vector<Device> Access::devices() const {
    std::scoped_lock lock(mutex_);
    return devices_;
}

bool Access::remove(const std::string& id) {
    std::scoped_lock lock(mutex_);
    if (std::erase_if(devices_, [&](const Device& d) { return d.id == id; }) == 0) return false;
    code_ = newCode();
    if (changed_) changed_(devices_, passwordHash_);
    return true;
}

void Access::save() const {
    std::scoped_lock lock(mutex_);
    if (changed_) changed_(devices_, passwordHash_);
}

std::string randomId() { return randomString(kHex, 16); }

std::string deviceName(std::string_view agent) {
    const auto has = [&](std::string_view text) { return agent.find(text) != std::string_view::npos; };
    if (has("iPhone")) return "iPhone";
    if (has("iPad")) return "iPad";
    if (has("Android")) return has("Mobile") ? "Android phone" : "Android tablet";
    const std::string system = has("Windows") ? "Windows PC" : has("Macintosh") ? "Mac or iPad" : has("Linux") ? "Linux PC" : "";
    // Edge and Chrome also claim to be the browsers listed after them.
    const std::string browser = has("Edg/") ? "Edge" : has("Firefox/") ? "Firefox" : has("Chrome/") ? "Chrome" : has("Safari/") ? "Safari" : "";
    if (system.empty()) return "Other device";
    return browser.empty() ? system : system + " (" + browser + ")";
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
