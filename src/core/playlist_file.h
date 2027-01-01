#pragma once
#include <string>
#include <string_view>
#include <vector>

#include "core/library.h"

namespace lazy {

// The files named in an M3U or M3U8 playlist, in order. Web addresses are left out.
std::vector<std::string> readM3u(std::string_view text);

std::string writeM3u(const std::vector<TrackSummary>& tracks);

// For each entry, the index of the library path it means, or -1. Playlists often come from
// another computer or an older folder, so the end of the path matters most: the file name
// must be the same, and the path with the most matching folders wins.
std::vector<int> matchPaths(const std::vector<std::string>& entries, const std::vector<std::string>& library);

}  // namespace lazy
