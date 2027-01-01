#include "core/playlist_file.h"

#include <algorithm>
#include <unordered_map>

#include "core/text.h"

namespace lazy {
namespace {

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string decodeUrl(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hexDigit(text[i + 1]) >= 0 && hexDigit(text[i + 2]) >= 0) {
            out += static_cast<char>(hexDigit(text[i + 1]) * 16 + hexDigit(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

// The parts of a path, last first, ready to compare.
std::vector<std::string> partsOf(std::string_view path) {
    std::vector<std::string> out;
    std::string part;
    const auto add = [&] {
        if (part == ".." && !out.empty()) out.pop_back();
        else if (!part.empty() && part != "." && part != "..") out.push_back(matchKey(part));
        part.clear();
    };
    for (const char c : path) {
        if (c == '/' || c == '\\') add();
        else part += c;
    }
    add();
    std::ranges::reverse(out);
    return out;
}

}  // namespace

std::vector<std::string> readM3u(std::string_view raw) {
    const auto text = textFromBytes(raw);
    std::vector<std::string> out;
    for (std::size_t at = 0; at < text.size();) {
        const auto end = std::min(text.find_first_of("\r\n", at), text.size());
        std::string_view line(text.data() + at, end - at);
        at = end + 1;
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);
        if (line.empty() || line.front() == '#') continue;
        if (line.starts_with("file://")) out.push_back(decodeUrl(line.substr(7)));
        else if (line.find("://") == std::string_view::npos) out.emplace_back(line);
    }
    return out;
}

std::string writeM3u(const std::vector<TrackSummary>& tracks) {
    const auto oneLine = [](std::string text) {
        std::ranges::replace_if(text, [](char c) { return c == '\n' || c == '\r'; }, ' ');
        return text;
    };
    std::string out = "#EXTM3U\n";
    for (const auto& t : tracks)
        out += "#EXTINF:" + std::to_string((t.durationMs + 500) / 1000) + "," + oneLine(t.artist + " - " + t.title) +
               "\n" + t.path + "\n";
    return out;
}

std::vector<int> matchPaths(const std::vector<std::string>& entries, const std::vector<std::string>& library) {
    std::vector<std::vector<std::string>> parts;
    std::unordered_map<std::string, std::vector<int>> byName;
    for (const auto& path : library) {
        parts.push_back(partsOf(path));
        if (!parts.back().empty()) byName[parts.back()[0]].push_back(static_cast<int>(parts.size()) - 1);
    }
    std::vector<int> out;
    for (const auto& entry : entries) {
        const auto wanted = partsOf(entry);
        int best = -1;
        std::size_t bestScore = 0;
        if (const auto found = wanted.empty() ? byName.end() : byName.find(wanted[0]); found != byName.end()) {
            for (const int i : found->second) {
                const auto& have = parts[static_cast<std::size_t>(i)];
                std::size_t score = 0;
                while (score < wanted.size() && score < have.size() && wanted[score] == have[score]) ++score;
                if (score > bestScore) best = i, bestScore = score;
            }
        }
        out.push_back(best);
    }
    return out;
}

}  // namespace lazy
