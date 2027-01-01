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

// The functions below change a file. They work on a copy beside it, read that again to check
// it, and only then put it in the file's place, so a crash or a full disk cannot damage music.

struct TagChange {
    std::string field;  // as TagLib names it, such as "ALBUMARTIST"
    std::vector<std::string> before, after;
};

// The exact text in the file, without any repair.
std::vector<std::string> readTagValues(const std::filesystem::path& path, const std::string& field);

// Returns false, with the file as it was, if it no longer has the values "before" or
// cannot be written.
bool writeTags(const std::filesystem::path& path, const std::vector<TagChange>& changes);

// Puts a JPEG picture in the file as its front cover. "" takes every picture out.
bool writePicture(const std::filesystem::path& path, const std::string& jpeg);

}  // namespace lazy
