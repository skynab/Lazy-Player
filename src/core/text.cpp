#include "core/text.h"

#include <algorithm>
#include <array>
#include <optional>

namespace lazy {
namespace {

constexpr char32_t kBad = 0xFFFD;

bool isSpace(char32_t c) {
    return c == ' ' || (c >= 0x09 && c <= 0x0D) || c == 0xA0 || (c >= 0x2000 && c <= 0x200A) ||
           c == 0x3000 || c == 0xFEFF || c == 0;
}

char32_t lower(char32_t c) {
    if (c >= 'A' && c <= 'Z') return c + 32;
    if (c < 0xC0) return c;
    if (c <= 0xDE) return c == 0xD7 ? c : c + 32;                      // Latin-1
    if (c == 0x130) return 'i';                                        // Turkish dotted I
    if (c == 0x178) return 0xFF;                                       // Y with diaeresis
    if ((c >= 0x100 && c <= 0x137) || (c >= 0x14A && c <= 0x177)) return c | 1;
    if ((c >= 0x139 && c <= 0x148) || (c >= 0x179 && c <= 0x17E)) return (c & 1) ? c + 1 : c;
    if (c == 0x386) return 0x3AC;                                      // accented Greek
    if (c >= 0x388 && c <= 0x38A) return c + 37;
    if (c == 0x38C) return 0x3CC;
    if (c == 0x38E || c == 0x38F) return c + 63;
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2) return c + 32;         // Greek
    if (c >= 0x400 && c <= 0x40F) return c + 80;                       // Cyrillic
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0x1E00 && c <= 0x1E95) return c | 1;                      // Vietnamese and others
    if (c >= 0x1EA0 && c <= 0x1EFF) return c | 1;
    return c;
}

// Strict decoding: nullopt if the bytes are not valid UTF-8.
std::optional<std::u32string> decode(std::string_view s, bool strict) {
    std::u32string out;
    for (std::size_t i = 0; i < s.size();) {
        const auto b = static_cast<unsigned char>(s[i]);
        const int extra = b < 0x80 ? 0 : b >= 0xC2 && b < 0xE0 ? 1 : (b & 0xF0) == 0xE0 ? 2
                        : b >= 0xF0 && b < 0xF5 ? 3 : -1;
        char32_t c = extra <= 0 ? b : b & (0x3F >> extra);
        bool ok = extra >= 0 && i + static_cast<std::size_t>(extra) < s.size();
        for (int k = 1; ok && k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(s[i + static_cast<std::size_t>(k)]);
            ok = (next & 0xC0) == 0x80;
            c = (c << 6) | (next & 0x3F);
        }
        if (ok)  // overlong forms, surrogates, out of range
            ok = !(extra == 2 && c < 0x800) && !(extra == 3 && c < 0x10000) && c <= 0x10FFFF &&
                 !(c >= 0xD800 && c <= 0xDFFF);
        if (!ok && strict) return std::nullopt;
        out += ok ? c : kBad;
        i += ok ? static_cast<std::size_t>(extra) + 1 : 1;
    }
    return out;
}

// Windows-1252 characters for bytes 0x80 to 0x9F; 0 where undefined.
constexpr std::array<char32_t, 32> kWindows1252 = {
    0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0,      0x017D, 0,      0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178};

}  // namespace

std::string toUtf8(const std::filesystem::path& path) {
    const auto text = path.u8string();
    return {text.begin(), text.end()};
}

std::filesystem::path fromUtf8(std::string_view text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

std::u32string decodeUtf8(std::string_view text) { return *decode(text, false); }

std::string encodeUtf8(std::u32string_view text) {
    std::string out;
    for (char32_t c : text) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::string tidy(std::string_view text) {
    std::u32string out;
    for (char32_t c : decodeUtf8(text)) {
        if (!isSpace(c))
            out += c;
        else if (!out.empty() && out.back() != ' ')
            out += ' ';
    }
    if (!out.empty() && out.back() == ' ') out.pop_back();
    return encodeUtf8(out);
}

std::string matchKey(std::string_view text) {
    auto chars = decodeUtf8(tidy(text));
    for (auto& c : chars) {
        if (c == 0x2018 || c == 0x2019 || c == 0x60 || c == 0xB4) c = '\'';
        else if (c == 0x201C || c == 0x201D) c = '"';
        else if (c >= 0x2010 && c <= 0x2015) c = '-';
        else c = lower(c);
    }
    return encodeUtf8(chars);
}

std::string sortKey(std::string_view text) {
    auto key = matchKey(text);
    for (std::string_view article : {"the ", "a ", "an "})
        if (key.size() > article.size() && key.starts_with(article)) return key.substr(article.size());
    return key;
}

std::string repairText(std::string_view text) {
    auto chars = decodeUtf8(text);
    const bool latin1 = std::ranges::all_of(chars, [](char32_t c) { return c <= 0xFF; });
    const bool high = std::ranges::any_of(chars, [](char32_t c) { return c >= 0x80; });
    if (latin1 && high) {
        std::string bytes;
        for (char32_t c : chars) bytes += static_cast<char>(c);
        if (decode(bytes, true)) return bytes;  // it was UTF-8 all along
    }
    for (auto& c : chars)
        if (c >= 0x80 && c <= 0x9F && kWindows1252[c - 0x80]) c = kWindows1252[c - 0x80];
    return encodeUtf8(chars);
}

bool looksGarbled(std::string_view text) {
    int run = 0;
    for (char32_t c : decodeUtf8(text)) {
        if (c == kBad || (c >= 0x80 && c <= 0x9F)) return true;
        // Real words rarely have four accented Latin letters in a row.
        run = c >= 0xA1 && c <= 0xFF ? run + 1 : 0;
        if (run >= 4) return true;
    }
    return false;
}

std::string textFromBytes(std::string_view bytes) {
    if (bytes.starts_with("\xEF\xBB\xBF")) bytes.remove_prefix(3);
    if (decode(bytes, true)) return std::string(bytes);
    std::u32string out;
    for (const char byte : bytes) {
        const auto b = static_cast<unsigned char>(byte);
        const char32_t c = b >= 0x80 && b < 0xA0 ? kWindows1252[b - 0x80] : b;
        out += c || !b ? c : kBad;
    }
    return encodeUtf8(out);
}

}  // namespace lazy
