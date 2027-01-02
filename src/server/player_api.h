#pragma once
#include "server/http.h"  // first: it must come before windows.h

#include <array>

namespace lazy {

class Catalog;
class Levelling;
class Player;

inline constexpr std::array<const char*, 3> kRepeatNames = {"off", "all", "one"};
inline constexpr std::array<const char*, 3> kLevelNames = {"off", "songs", "albums"};

// The host's player and its queue, and what devices need that play the music themselves.
void playerRoutes(httplib::Server& http, Player& player, Catalog& catalog, Levelling& levelling,
                  const SendState& sendState, bool isHost);

}  // namespace lazy
