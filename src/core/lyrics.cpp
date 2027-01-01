#include "core/lyrics.h"

#include <algorithm>
#include <charconv>
#include <optional>

#include "core/files.h"
#include "core/tags.h"
#include "core/text.h"

namespace lazy {
namespace {

// Reads "mm:ss", "mm:ss.xx" or "mm:ss:xx".
std::optional<double> readTime(std::string_view s) {
    const auto number = [&](int longest) -> std::optional<int> {
        int value = 0;
        const auto [end, error] = std::from_chars(s.data(), s.data() + std::min<std::size_t>(s.size(), static_cast<std::size_t>(longest)), value);
        if (error != std::errc{} || value < 0) return std::nullopt;
        s.remove_prefix(static_cast<std::size_t>(end - s.data()));
        return value;
    };
    const auto minutes = number(3);
    if (!minutes || !s.starts_with(':')) return std::nullopt;
    s.remove_prefix(1);
    const auto seconds = number(2);
    if (!seconds || *seconds > 59) return std::nullopt;
    double out = *minutes * 60 + *seconds;
    if (s.empty()) return out;
    if (s.front() != '.' && s.front() != ':') return std::nullopt;
    s.remove_prefix(1);
    double unit = 0.1;
    for (const char c : s) {
        if (c < '0' || c > '9') return std::nullopt;
        out += (c - '0') * unit;
        unit /= 10;
    }
    return out;
}

// Removes times inside a line, such as "<00:12.34>", which mark single words.
std::string withoutWordTimes(std::string_view line) {
    std::string out;
    while (!line.empty()) {
        const auto end = line.front() == '<' ? line.find('>') : std::string_view::npos;
        if (end != std::string_view::npos && readTime(line.substr(1, end - 1))) {
            line.remove_prefix(end + 1);
            continue;
        }
        out += line.front();
        line.remove_prefix(1);
    }
    return out;
}

}  // namespace

std::vector<LyricLine> parseLyrics(std::string_view raw) {
    const auto text = textFromBytes(raw);
    std::vector<LyricLine> timed, plain;
    double offset = 0;
    for (std::size_t at = 0; at <= text.size();) {
        const auto end = std::min(text.find('\n', at), text.size());
        std::string_view line(text.data() + at, end - at);
        at = end + 1;
        if (line.ends_with('\r')) line.remove_suffix(1);

        std::vector<double> times;
        bool information = false;  // such as "[ar:Artist]"
        auto rest = line;
        while (rest.starts_with('[')) {
            const auto close = rest.find(']');
            if (close == std::string_view::npos) break;
            const auto inside = rest.substr(1, close - 1);
            if (const auto time = readTime(inside)) {
                times.push_back(*time);
            } else if (times.empty() && close + 1 == rest.size() && inside.find(':') != std::string_view::npos) {
                information = true;
                if (inside.starts_with("offset:")) {
                    auto value = inside.substr(7);
                    while (value.starts_with(' ') || value.starts_with('+')) value.remove_prefix(1);
                    int milliseconds = 0;
                    std::from_chars(value.data(), value.data() + value.size(), milliseconds);
                    offset = milliseconds / 1000.0;
                }
            } else {
                break;  // words in brackets, such as "[Chorus]"
            }
            rest.remove_prefix(close + 1);
        }
        for (const double time : times) timed.push_back({time, tidy(withoutWordTimes(rest))});
        if (times.empty() && !information) plain.push_back({-1, tidy(line)});
    }
    if (!timed.empty()) {
        for (auto& line : timed) line.time = std::max(0.0, line.time - offset);
        std::ranges::stable_sort(timed, {}, &LyricLine::time);
        return timed;
    }
    while (!plain.empty() && plain.back().text.empty()) plain.pop_back();
    while (!plain.empty() && plain.front().text.empty()) plain.erase(plain.begin());
    return plain;
}

std::vector<LyricLine> lyricsFor(const std::filesystem::path& track) {
    constexpr std::uintmax_t kLargest = 1'000'000;  // anything bigger is not lyrics
    for (const char* extension : {".lrc", ".LRC"}) {
        auto file = track;
        file.replace_extension(extension);
        std::error_code error;
        if (!std::filesystem::is_regular_file(file, error) || std::filesystem::file_size(file, error) > kLargest) continue;
        if (auto lines = parseLyrics(readFile(file)); !lines.empty()) return lines;
    }
    const auto text = readLyricsTag(track);
    return text.size() > kLargest ? std::vector<LyricLine>() : parseLyrics(text);
}

}  // namespace lazy
