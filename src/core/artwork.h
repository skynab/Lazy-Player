#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lazy {

// Converts a JPEG, PNG, BMP or GIF to a JPEG of at most 600 by 600 pixels.
std::optional<std::string> makeThumbnail(const std::string& image);

// Finds a cover inside the tracks, or an image such as "folder.jpg" beside them.
std::optional<std::string> findCover(const std::vector<std::filesystem::path>& tracks,
                                     bool lookInsideTracks);

// How much a file's name looks like a cover's. Lower is better; -1 means not at all.
int coverRank(const std::filesystem::path& path);

}  // namespace lazy
