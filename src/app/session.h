#pragma once
#include <filesystem>
#include <string>

namespace lazy {

class Catalog;
class Player;

// The queue, position, volume and play modes, as text to keep between runs.
std::string saveSession(const Player& player);

// Restores them, paused. Ignores text it does not understand and tracks that are gone.
void restoreSession(const std::string& text, Player& player, const Catalog& catalog, bool restoreQueue);

std::string readFile(const std::filesystem::path& file);

// Replaces the file in one step, so a crash cannot leave half of it.
void writeFile(const std::filesystem::path& file, const std::string& text);

}  // namespace lazy
