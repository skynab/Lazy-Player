#include "core/grouping.h"

#include <map>
#include <regex>
#include <set>

#include "core/text.h"

namespace lazy {
namespace {

// Counts spellings or years and remembers the most common; the first one wins a tie.
template <typename T>
class MostCommon {
public:
    void add(const T& value) {
        const int n = ++counts_[value];
        if (n > best_) best_ = n, value_ = value;
    }
    const T& value() const { return value_; }
    int count() const { return best_; }

private:
    std::map<T, int> counts_;
    int best_ = 0;
    T value_{};
};

bool isVarious(const std::string& key) {
    return key == "various artists" || key == "various" || key == "va" || key == "v.a." ||
           key == "v/a";
}

struct Builder {
    MostCommon<std::string> title, artist;
    MostCommon<int> year;
    bool compilation = false;
    std::vector<std::int64_t> tracks;
};

}  // namespace

std::string withoutGuests(const std::string& artist) {
    static const std::regex guests(R"(\s+[(\[]?(?:feat\.?|ft\.?|featuring)\s.*$)", std::regex::icase);
    if (artist.size() > 500) return artist;
    const auto main = std::regex_replace(artist, guests, "");
    return main.empty() ? artist : main;
}

std::vector<AlbumGroup> groupAlbums(const std::vector<TrackTags>& tracks) {
    // First look at each title within each folder, to fill in missing album artists.
    std::map<std::pair<std::string, std::string>, std::vector<const TrackTags*>> buckets;
    for (const auto& t : tracks)
        if (!t.album.empty()) buckets[{t.folder, matchKey(t.album)}].push_back(&t);

    std::map<std::string, Builder> albums;
    for (const auto& [where, bucket] : buckets) {
        const auto& [folder, titleKey] = where;
        std::set<std::string> taggedKeys;
        std::string tagged;
        MostCommon<std::string> mainArtist;
        std::map<std::string, std::string> spelling;
        bool flagged = false;
        for (const auto* t : bucket) {
            if (!t->albumArtist.empty()) {
                taggedKeys.insert(matchKey(t->albumArtist));
                tagged = t->albumArtist;
            }
            const auto artist = withoutGuests(t->artist);
            mainArtist.add(matchKey(artist));
            spelling.try_emplace(matchKey(artist), artist);
            flagged |= t->compilation;
        }

        // For tracks with no album artist: use the one the rest of the album has, or the
        // artist of most tracks. If there is no such artist it is a compilation.
        std::string fallback;
        if (taggedKeys.size() == 1)
            fallback = tagged;
        else if (!flagged && mainArtist.count() * 10 >= static_cast<int>(bucket.size()) * 6)
            fallback = spelling[mainArtist.value()];
        else
            fallback = kVariousArtists;

        for (const auto* t : bucket) {
            const auto& artist = t->albumArtist.empty() ? fallback : t->albumArtist;
            const bool various = isVarious(matchKey(artist));
            // Unrelated compilations often share a title such as "Greatest Hits". Without
            // an album artist tag, only tracks in the same folder belong together.
            const bool inferred = various && taggedKeys.empty();
            auto key = (various ? "various" : matchKey(artist)) + "\n" + titleKey;
            if (inferred) key += "\n" + folder;
            auto& album = albums[key];
            album.title.add(t->album);
            album.artist.add(various ? kVariousArtists : artist);
            if (t->year > 0) album.year.add(t->year);
            album.compilation |= various || flagged;
            album.tracks.push_back(t->id);
        }
    }

    std::vector<AlbumGroup> result;
    for (auto& [key, a] : albums)
        result.push_back({key, a.title.value(), a.artist.value(), a.year.value(), a.compilation,
                          std::move(a.tracks)});
    return result;
}

}  // namespace lazy
