#pragma once
#include <string>
#include <vector>

namespace lazy {

// This computer's IPv4 addresses on home networks, the most likely one first.
std::vector<std::string> localAddresses();

// This computer's name, or "Lazy Player" if it has none.
std::string computerName();

}  // namespace lazy
