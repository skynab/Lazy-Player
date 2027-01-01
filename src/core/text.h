#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace lazy {

// All text in the library is UTF-8.
std::string toUtf8(const std::filesystem::path& path);
std::filesystem::path fromUtf8(std::string_view text);

std::u32string decodeUtf8(std::string_view text);  // invalid bytes become U+FFFD
std::string encodeUtf8(std::u32string_view text);

// Trims, and turns runs of whitespace into single spaces.
std::string tidy(std::string_view text);

// For comparing names: tidy, lower case, and plain quotes and dashes.
// Lower case covers Latin, Greek and Cyrillic letters.
std::string matchKey(std::string_view text);

// For ordering names: matchKey without a leading "The", "A" or "An".
std::string sortKey(std::string_view text);

// Undoes two certain mistakes common in old tags: UTF-8 that was read as Latin-1
// ("BjÃ¶rk") and Windows quotes and dashes stored as control characters.
std::string repairText(std::string_view text);

// True when text is probably in an old regional encoding, such as Russian
// ("Êèíî") or Japanese, and would show as nonsense.
bool looksGarbled(std::string_view text);

// The text of a file from any era: UTF-8 if it is valid, otherwise Windows-1252.
std::string textFromBytes(std::string_view bytes);

}  // namespace lazy
