#pragma once
#include <filesystem>
#include <string_view>
#include <string>
#include <vector>

namespace lazy {

struct LyricLine {
    double time = -1;  // seconds from the start, or negative if the words have no times
    std::string text;
};

// Reads plain words, or LRC text such as "[01:23.45]Hello". If any line has a time, only the
// lines with times are returned, in order.
std::vector<LyricLine> parseLyrics(std::string_view text);

// From an .lrc file beside the track, or else from the track's own tags.
std::vector<LyricLine> lyricsFor(const std::filesystem::path& track);

}  // namespace lazy
