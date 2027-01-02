#pragma once
#include <string>
#include <string_view>

namespace lazy {

// Passwords are never kept. What is kept can only check one, and is slow to guess from.

std::string hashPassword(const std::string& password);  // "rounds:salt:hash"
// False too if "hash" is not something that hashPassword made.
bool checkPassword(const std::string& password, const std::string& hash);

// Takes the same time wherever the first difference is, so timing gives nothing away.
bool sameSecret(std::string_view a, std::string_view b);

}  // namespace lazy
