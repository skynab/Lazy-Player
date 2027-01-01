#pragma once
#include <filesystem>
#include <string>

namespace lazy {

struct PathGuess {
    std::string artist, album, title;
    int disc = 0;
    int track = 0;
};

// Reads names from paths such as "Artist/Album/CD1/01 - Title.mp3".
// The path is relative to the music folder.
PathGuess guessFromPath(const std::filesystem::path& relative);

// The disc number of a folder such as "CD1" or "Disc 2", or 0.
int discFolder(std::string_view name);

// The folder of the track's album: the one it is in, or the one around its "CD1" folder.
std::filesystem::path albumFolder(const std::filesystem::path& track);

// Removes a suffix such as "(Disc 2)" or "[CD 1]" and returns its number, or 0.
int takeDiscSuffix(std::string& album);

}  // namespace lazy
