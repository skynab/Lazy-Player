#pragma once
#include <string>

namespace lazy {

class Catalog;
class Player;

// The queue, position, volume and play modes, as text to keep between runs.
std::string saveSession(const Player& player);

// Restores them, paused. Ignores text it does not understand and tracks that are gone.
void restoreSession(const std::string& text, Player& player, const Catalog& catalog, bool restoreQueue);

}  // namespace lazy
