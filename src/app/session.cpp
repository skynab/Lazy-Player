#include "app/session.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <vector>

#include "audio/player.h"
#include "server/catalog.h"

namespace lazy {

using nlohmann::json;

std::string saveSession(const Player& player) {
    const auto state = player.state();
    auto items = player.queue();
    std::ranges::sort(items, {}, &QueueItem::order);  // unshuffled
    json tracks = json::array();
    std::size_t index = 0;
    for (const auto& item : items) {
        if (item.track <= 0) continue;  // opened directly, so not in the library
        if (item.key == state.key) index = tracks.size();
        tracks.push_back(item.track);
    }
    return json{{"tracks", tracks},           {"index", index},
                {"position", state.position}, {"volume", state.volume},
                {"shuffle", state.shuffle},   {"repeat", static_cast<int>(state.repeat)}}
        .dump();
}

void restoreSession(const std::string& text, Player& player, const Catalog& catalog, bool restoreQueue) {
    try {
        const auto saved = json::parse(text);
        player.setVolume(saved.at("volume").get<float>());
        player.setRepeat(static_cast<Repeat>(std::clamp(saved.at("repeat").get<int>(), 0, 2)));
        player.setShuffle(saved.at("shuffle").get<bool>());
        if (!restoreQueue) return;
        const auto ids = saved.at("tracks").get<std::vector<std::int64_t>>();
        const auto index = saved.at("index").get<std::size_t>();
        if (index >= ids.size()) return;
        const auto tracks = catalog.tracks(ids);
        // Tracks may have gone, so look for the current one by id.
        const auto current = std::ranges::find(tracks, ids[index], &TrackSummary::id);
        const bool found = current != tracks.end();
        auto start = found ? static_cast<std::size_t>(current - tracks.begin()) : 0;
        player.setQueue(queueItems(tracks, &start), start, false,
                        found ? saved.at("position").get<double>() : 0);
    } catch (const json::exception&) {
        // A damaged session only means starting with an empty queue.
    }
}

std::string readFile(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeFile(const std::filesystem::path& file, const std::string& text) {
    auto temporary = file;
    temporary += ".tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!(out << text) || !out.flush()) return;
    }
    std::error_code ignored;
    std::filesystem::rename(temporary, file, ignored);
}

}  // namespace lazy
