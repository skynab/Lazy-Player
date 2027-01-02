#pragma once
#include <filesystem>
#include <string>

namespace lazy {

std::string readFile(const std::filesystem::path& file);  // "" if it cannot be read

// Replaces the file in one step, so a crash cannot leave half of it.
// Only the current user can read it, where the system supports that.
void writeFile(const std::filesystem::path& file, const std::string& text);

// Compares whole files, or with "quick" only three parts of them.
bool sameContents(const std::filesystem::path& a, const std::filesystem::path& b, bool quick);

// The name for the nth file that would have this one: "Song", then "Song (2)".
std::string numbered(const std::string& stem, int n);

}  // namespace lazy
