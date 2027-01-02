#include "server/password.h"

#include <array>
#include <charconv>
#include <cstdint>
#include <memory>
#include <stdexcept>

extern "C" {
#include <libavutil/hmac.h>
#include <libavutil/mem.h>
}

#include "server/access.h"

namespace lazy {
namespace {

constexpr int kRounds = 200'000;  // some tenths of a second
constexpr int kMostRounds = 10'000'000;
constexpr unsigned kSize = 32;

// PBKDF2 with HMAC-SHA-256, as in RFC 8018, for one block. In hexadecimal. The building
// blocks come from FFmpeg, which is there already.
std::string derive(const std::string& password, const std::string& salt, int rounds) {
    struct Free {
        void operator()(AVHMAC* h) const { av_hmac_free(h); }
    };
    const std::unique_ptr<AVHMAC, Free> hmac(av_hmac_alloc(AV_HMAC_SHA256));
    if (!hmac) throw std::runtime_error("no memory for the password");
    std::array<std::uint8_t, kSize> block{}, sum{};
    const auto sign = [&](const std::uint8_t* data, std::size_t size) {
        av_hmac_init(hmac.get(), reinterpret_cast<const std::uint8_t*>(password.data()), static_cast<unsigned>(password.size()));
        av_hmac_update(hmac.get(), data, static_cast<unsigned>(size));
        av_hmac_final(hmac.get(), block.data(), kSize);
    };
    const std::string first = salt + std::string("\0\0\0\1", 4);
    sign(reinterpret_cast<const std::uint8_t*>(first.data()), first.size());
    sum = block;
    for (int i = 1; i < rounds; ++i) {
        sign(block.data(), block.size());
        for (std::size_t n = 0; n < sum.size(); ++n) sum[n] ^= block[n];
    }
    std::string out;
    for (const auto byte : sum) {
        out += "0123456789abcdef"[byte >> 4];
        out += "0123456789abcdef"[byte & 15];
    }
    return out;
}

}  // namespace

std::string hashPassword(const std::string& password) {
    const auto salt = randomId() + randomId();
    return std::to_string(kRounds) + ":" + salt + ":" + derive(password, salt, kRounds);
}

bool checkPassword(const std::string& password, const std::string& hash) {
    const auto one = hash.find(':'), two = hash.rfind(':');
    if (one == std::string::npos || one == two || hash.size() - two - 1 != 2 * kSize) return false;
    int rounds = 0;
    const auto [end, error] = std::from_chars(hash.data(), hash.data() + one, rounds);
    if (error != std::errc{} || end != hash.data() + one || rounds < 1 || rounds > kMostRounds) return false;
    return sameSecret(derive(password, hash.substr(one + 1, two - one - 1), rounds), hash.substr(two + 1));
}

bool sameSecret(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    unsigned char difference = 0;
    for (std::size_t i = 0; i < a.size(); ++i) difference |= static_cast<unsigned char>(a[i] ^ b[i]);
    return difference == 0;
}

}  // namespace lazy
