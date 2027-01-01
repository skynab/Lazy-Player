#include "core/guess.h"

#include <regex>
#include <vector>

#include "core/text.h"

namespace lazy {

int discFolder(std::string_view name) {
    static const std::regex pattern(R"(^\s*(?:cd|dis[ck])[\s._-]*(\d{1,2})\s*$)", std::regex::icase);
    std::cmatch m;
    return std::regex_match(name.data(), name.data() + name.size(), m, pattern) ? std::stoi(m[1]) : 0;
}

std::filesystem::path albumFolder(const std::filesystem::path& track) {
    const auto folder = track.parent_path();
    return discFolder(toUtf8(folder.filename())) ? folder.parent_path() : folder;
}

int takeDiscSuffix(std::string& album) {
    static const std::regex pattern(
        R"(^(.*\S)\s*(?:[(\[]\s*(?:cd|dis[ck])[\s._-]*(\d{1,2})[^)\]]*[)\]]|[\s,:-]+(?:cd|dis[ck])\s*(\d{1,2}))\s*$)",
        std::regex::icase);
    std::smatch m;
    if (album.size() > 500 || !std::regex_match(album, m, pattern)) return 0;
    const int disc = std::stoi(m[2].matched ? m[2] : m[3]);
    std::string rest = m[1];
    while (!rest.empty() && std::string_view(" ,:-").find(rest.back()) != std::string_view::npos)
        rest.pop_back();
    if (rest.empty()) return 0;
    album = rest;
    return disc;
}

PathGuess guessFromPath(const std::filesystem::path& relative) {
    PathGuess g;
    std::vector<std::string> folders;
    for (const auto& part : relative.parent_path())
        if (!part.empty() && part != ".") folders.push_back(toUtf8(part));
    if (!folders.empty() && (g.disc = discFolder(folders.back())) > 0) folders.pop_back();

    const auto split = [](const std::string& text, std::string& left, std::string& right) {
        const auto at = text.find(" - ");
        if (at == std::string::npos || at == 0) return false;
        left = tidy(text.substr(0, at));
        right = tidy(text.substr(at + 3));
        return !left.empty() && !right.empty();
    };
    if (folders.size() >= 2) {
        g.artist = tidy(folders[folders.size() - 2]);
        g.album = tidy(folders.back());
        std::string left, right;  // "Artist/Artist - Album"
        if (split(g.album, left, right) && matchKey(left) == matchKey(g.artist)) g.album = right;
    } else if (folders.size() == 1 && !split(folders[0], g.artist, g.album)) {
        g.album = tidy(folders[0]);
    }

    std::string name = toUtf8(relative.stem());
    if (name.size() < 500 && name.find(' ') == std::string::npos)
        for (char& c : name)
            if (c == '_') c = ' ';
    name = tidy(name);

    // "1-03 Title", "03 - Title", "03. Title" or "03 Title". A number with only a space
    // after it may belong to the title, as in "7 Rings" or "99 Luftballons".
    static const std::regex numbered(R"(^(?:(\d)-)?(\d{1,3})(?:\s*[._-]\s*|(\s+))(\S.*)$)");
    std::smatch m;
    if (name.size() < 500 && std::regex_match(name, m, numbered)) {
        const int number = std::stoi(m[2]);
        const bool onlySpace = m[3].matched;
        const bool sure = !onlySpace || m[1].matched || (m[2].length() == 2 && number <= 30);
        if (sure && number > 0) {
            if (m[1].matched) g.disc = std::stoi(m[1]);
            g.track = number;
            name = std::string(m[4]);
        }
    }
    std::string left, right;
    if (split(name, left, right)) {
        if (g.artist.empty()) g.artist = left;
        if (matchKey(left) == matchKey(g.artist)) name = right;
    }
    g.title = name;
    return g;
}

}  // namespace lazy
