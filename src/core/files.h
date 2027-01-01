#pragma once
#include <filesystem>
#include <string>

namespace lazy {

std::string readFile(const std::filesystem::path& file);  // "" if it cannot be read

// Replaces the file in one step, so a crash cannot leave half of it.
// Only the current user can read it, where the system supports that.
void writeFile(const std::filesystem::path& file, const std::string& text);

}  // namespace lazy
