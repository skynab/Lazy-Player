#pragma once
#include <httplib.h>  // first: it must come before windows.h

#include <cstdint>
#include <filesystem>
#include <functional>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

#include "core/library.h"
#include "core/lyrics.h"

// What the parts of the server share: reading requests and writing answers.
namespace lazy {

using nlohmann::json;

std::string extension(const std::filesystem::path& path);  // in small letters, such as ".mp3"
std::string mimeType(const std::filesystem::path& path);

// tools/languages.mjs finds the messages by this name, so that they get translated.
void fail(httplib::Response& res, int status, const char* message);
void send(httplib::Response& res, const json& body);

// Answers with the state of the player and the library, after something has changed.
using SendState = std::function<void(bool isHost, httplib::Response& res)>;

json toJson(const TrackSummary& t);
json toJson(const AlbumSummary& a);
json toJson(const ArtistSummary& a);
json toJson(const PlaylistSummary& p);
json toJson(const PlayedTrack& p);
json toJson(const LyricLine& l);
json toJson(const FolderSummary& f);
json toJson(const PlaylistItem& i);
json toJson(const GenreSummary& g);

template <typename T>
json toJson(const std::vector<T>& list) {
    json out = json::array();
    for (const auto& item : list) out.push_back(toJson(item));
    return out;
}

std::int64_t number(const std::string& text, std::int64_t fallback = 0);

// Reads a value of the right type from a request, or nothing.
template <typename T>
std::optional<T> field(const json& body, const char* name) {
    if (!body.is_object() || !body.contains(name)) return std::nullopt;
    const auto& value = body[name];
    if constexpr (std::is_same_v<T, bool>) {
        if (!value.is_boolean()) return std::nullopt;
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!value.is_string()) return std::nullopt;
    } else if constexpr (std::is_integral_v<T>) {
        if (!value.is_number_integer() || value.template get<std::int64_t>() < 0) return std::nullopt;
    } else {
        if (!value.is_number()) return std::nullopt;
    }
    return value.template get<T>();
}

std::vector<std::int64_t> idList(const json& body, const char* name);

}  // namespace lazy
