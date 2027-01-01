#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lazy {

// What grouping needs to know about one track.
struct TrackTags {
    std::int64_t id = 0;
    std::string folder;       // containing folder, without any "CD1" part
    std::string album;
    std::string albumArtist;  // "" if not tagged
    std::string artist;       // main artist
    int year = 0;
    bool compilation = false;
};

struct AlbumGroup {
    std::string key;  // stays the same between scans
    std::string title;
    std::string artist;
    int year = 0;
    bool compilation = false;
    std::vector<std::int64_t> tracks;
};

inline constexpr const char* kVariousArtists = "Various Artists";

// Sorts tracks into albums. Tracks with no album title are left out.
std::vector<AlbumGroup> groupAlbums(const std::vector<TrackTags>& tracks);

// "Artist feat. Guest" -> "Artist"
std::string withoutGuests(const std::string& artist);

}  // namespace lazy
