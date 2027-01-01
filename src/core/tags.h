#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace lazy {

enum class FileStatus { Ok, Protected, Unreadable };

struct FileTags {
    FileStatus status = FileStatus::Unreadable;
    std::string title, album, albumArtist;
    std::vector<std::string> artists, genres;
    int year = 0, disc = 0, track = 0;
    bool compilation = false;
    bool garbled = false;
    std::int64_t durationMs = 0;
};

bool isMusicFile(const std::filesystem::path& path);

// Reads a file without ever changing it.
FileTags readTags(const std::filesystem::path& path);

// The embedded front cover, or the first picture if none is marked as the front.
std::optional<std::string> readPicture(const std::filesystem::path& path);

// The words of the song, if the file contains them.
std::string readLyricsTag(const std::filesystem::path& path);

}  // namespace lazy
