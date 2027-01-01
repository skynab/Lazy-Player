#pragma once
#include <filesystem>
#include <vector>

namespace lazy {

// Where the library database is kept on this system.
std::filesystem::path defaultDataFolder();

// "lazyplayer scan ...": builds or updates the library and prints a summary.
int scanCommand(const std::vector<std::filesystem::path>& args);

}  // namespace lazy
