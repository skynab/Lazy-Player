#include "core/health.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <system_error>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "core/artwork.h"
#include "core/files.h"
#include "core/grouping.h"
#include "core/guess.h"
#include "core/parallel.h"
#include "core/text.h"

namespace lazy {
namespace {

namespace fs = std::filesystem;
constexpr const char* kUnknownArtist = "Unknown Artist";

// Reasons, in English. The interface translates them.
constexpr const char* kGone = "It is no longer there";
constexpr const char* kTaken = "Another file with that name is already there";
constexpr const char* kLocked = "It is in use or may not be changed";
constexpr const char* kOtherGone = "The copy to keep is no longer there";
constexpr const char* kDiffers = "The two copies are no longer the same";
constexpr const char* kNotWritten = "It could not be written, so it was left as it was";

// The path inside the music folder, for showing to a person.
std::string shortPath(const std::string& path, const std::string& root) {
    return toUtf8(fromUtf8(path).lexically_relative(fromUtf8(root)));
}

int discOf(const FileFacts& f) { return std::max(f.disc, 1); }

// Compares whole files, or with "quick" only three parts of them.
bool sameContents(const fs::path& a, const fs::path& b, bool quick) {
    std::error_code error;
    const auto size = fs::file_size(a, error);
    if (error || fs::file_size(b, error) != size || error) return false;
    std::ifstream one(a, std::ios::binary), two(b, std::ios::binary);
    constexpr std::size_t kPart = 256 * 1024;
    std::vector<char> x(kPart), y(kPart);
    const auto samePart = [&] {
        one.read(x.data(), static_cast<std::streamsize>(kPart));
        two.read(y.data(), static_cast<std::streamsize>(kPart));
        return one.gcount() == two.gcount() && std::equal(x.begin(), x.begin() + one.gcount(), y.begin());
    };
    if (!one || !two) return false;
    if (quick && size > 3 * kPart) {
        for (const auto at : {std::uintmax_t{0}, size / 2, size - kPart}) {
            one.seekg(static_cast<std::streamoff>(at));
            two.seekg(static_cast<std::streamoff>(at));
            if (!samePart() || !one || !two) return false;
        }
        return true;
    }
    std::uintmax_t compared = 0;
    while (compared < size) {
        if (!samePart() || one.gcount() == 0) return false;
        compared += static_cast<std::uintmax_t>(one.gcount());
    }
    return true;
}

std::string numbered(const std::string& stem, int n) { return n < 2 ? stem : stem + " (" + std::to_string(n) + ")"; }

// Finds the folders that are there already, in whatever capitals, so that files go into
// those, and the library and the disk agree about the spelling.
class Folders {
public:
    std::string resolve(const fs::path& root, const std::vector<std::string>& parts) {
        auto at = root;
        for (const auto& part : parts) {
            auto& names = inside(at);
            const auto [it, added] = names.try_emplace(matchKey(part), part);
            at /= fromUtf8(it->second);
        }
        return toUtf8(at);
    }

private:
    std::map<std::string, std::string>& inside(const fs::path& folder) {
        const auto [it, added] = known_.try_emplace(toUtf8(folder));
        if (!added) return it->second;
        std::error_code error, ignored;
        for (fs::directory_iterator i(folder, error), end; !error && i != end; i.increment(error))
            if (i->is_directory(ignored)) {
                const auto name = toUtf8(i->path().filename());
                it->second.try_emplace(matchKey(name), name);
            }
        return it->second;
    }
    std::map<std::string, std::map<std::string, std::string>> known_;
};

// True if the name may start with a track number.
bool nameHasNumber(const FileFacts& f) {
    const auto name = toUtf8(fromUtf8(f.path).filename());
    return !name.empty() && name[0] >= '0' && name[0] <= '9';
}

std::string twoDigits(int n) { return (n < 10 ? "0" : "") + std::to_string(n); }

// For finding names that are meant to be the same. Ignores capitals, "The", and the
// difference between "&" and "and" and between kinds of punctuation.
std::string looseKey(const std::string& name, bool ignoreThe) {
    std::u32string plain;
    for (const char32_t c : decodeUtf8(matchKey(name))) {
        if (c == '\'' || c == '.') continue;
        if (c == '&') plain += U" and ";
        else if (c < 0x80 && !(c >= 'a' && c <= 'z') && !(c >= '0' && c <= '9') && c != '+' && c != '$' && c != '#') plain += ' ';
        else if (c == 0x2026) plain += ' ';  // "…"
        else plain += c;
    }
    auto key = tidy(encodeUtf8(plain));
    if (ignoreThe) {
        if (key.size() > 4 && key.starts_with("the ")) key = key.substr(4);
        else if (key.size() > 4 && key.ends_with(" the") && matchKey(name).ends_with(", the")) key.resize(key.size() - 4);
    }
    return key;
}

// Which spelling to keep: the one most songs have, then one that is not all in capitals or
// all in small letters, then the longest.
std::string bestSpelling(const std::map<std::string, int>& spellings) {
    const auto mixed = [](const std::string& s) {
        const bool upper = std::ranges::any_of(s, [](char c) { return c >= 'A' && c <= 'Z'; });
        const bool lower = std::ranges::any_of(s, [](char c) { return c >= 'a' && c <= 'z'; });
        return upper && lower;
    };
    return std::ranges::max_element(spellings, {}, [&](const auto& s) {
               return std::tuple(s.second, mixed(s.first), s.first.size());
           })->first;
}

std::string albumFileName(const FileFacts& f, bool manyDiscs) {
    std::string name;
    if (f.track > 0) name = (manyDiscs ? std::to_string(discOf(f)) + "-" : "") + twoDigits(f.track) + " - ";
    if (f.albumBy == kVariousArtists && f.artist != kUnknownArtist) name += f.artist + " - ";
    return name + f.title;
}

}  // namespace

std::string safeName(const std::string& text, std::size_t longest) {
    std::u32string out;
    for (const char32_t c : decodeUtf8(tidy(text))) {
        if (c < 0x20 || c == 0x7F || c == '?' || c == '*') continue;
        if (c == '"') out += '\'';
        else if (c == '/' || c == '\\' || c == '|' || c == ':') out += '-';
        else if (c == '<') out += '(';
        else if (c == '>') out += ')';
        else out += c;
    }
    if (out.size() > longest) out.resize(longest);
    while (encodeUtf8(out).size() > 200) out.pop_back();  // systems also limit the bytes
    // Windows drops dots and spaces at the end. A dot at the start hides a file elsewhere.
    while (!out.empty() && (out.back() == '.' || out.back() == ' ')) out.pop_back();
    while (!out.empty() && (out.front() == '.' || out.front() == ' ')) out.erase(out.begin());
    auto name = encodeUtf8(out);
    if (name.empty()) return "Untitled";
    // Windows keeps these names for devices, also with an ending.
    const auto base = matchKey(name.substr(0, name.find('.')));
    static const std::set<std::string> reserved = {"con", "prn", "aux", "nul"};
    const bool port = base.size() == 4 && (base.starts_with("com") || base.starts_with("lpt")) && base[3] >= '0' && base[3] <= '9';
    if (reserved.contains(base) || port) name = "_" + name;
    return name;
}

FilePlan planDuplicates(const Library& library, const Cancel& cancel) {
    FilePlan plan{"duplicates", {}, 0};
    // Exact copies come first in the plan, because the file they are a copy of may itself give
    // way to a better one after that.
    std::vector<FileFacts> files;
    for (auto& f : library.files())
        if (f.available && f.readable && f.albumId) files.push_back(std::move(f));
    const auto add = [&](const FileFacts& f, const FileFacts& keep, bool exact) {
        FileStep step;
        step.kind = FileStep::Kind::Remove;
        step.track = f.id;
        step.root = f.root;
        step.source = f.path;
        step.target = keep.path;
        step.exact = exact;
        plan.items.push_back({shortPath(f.path, f.root), shortPath(keep.path, keep.root), exact, 1, {step}});
    };
    const auto looksCopied = [](const FileFacts& f) {
        const auto stem = matchKey(toUtf8(fromUtf8(f.path).stem()));
        return stem.ends_with("copy") || (stem.size() > 3 && stem.ends_with(")") && stem[stem.size() - 3] == '(');
    };

    // First the exact copies, whatever their names: without tags, "Song (1).mp3" has another
    // title. The track number must be the same, because some albums have many equal silent tracks.
    std::ranges::sort(files, {}, [&](const FileFacts& f) {
        return std::tuple(f.albumId, discOf(f), f.track, f.size, looksCopied(f), f.path.size(), f.path);
    });
    std::map<std::tuple<std::int64_t, int, int, std::string>, std::vector<const FileFacts*>> same;
    std::vector<const FileFacts*> alike;  // those before this one that have the same size, and stay
    for (const auto& f : files) {
        if (cancel) return plan;
        const auto group = [](const FileFacts& x) { return std::tuple(x.albumId, discOf(x), x.track, x.size); };
        if (!alike.empty() && group(*alike[0]) != group(f)) alike.clear();
        const auto twin = std::ranges::find_if(
            alike, [&](const auto* other) { return sameContents(fromUtf8(other->path), fromUtf8(f.path), true); });
        if (twin != alike.end()) {
            add(f, **twin, true);
            continue;
        }
        alike.push_back(&f);
        // The same test as in Library::needsAttention.
        same[{f.albumId, discOf(f), f.track, matchKey(f.title)}].push_back(&f);
    }

    // Then the same song in other files. The best is the one without loss, then the largest.
    const auto rank = [](const FileFacts& f) {
        const auto ext = matchKey(toUtf8(fromUtf8(f.path).extension()));
        return ext == ".flac" ? 2 : ext == ".wav" || ext == ".aif" || ext == ".aiff" ? 1 : 0;
    };
    for (auto& [key, songs] : same) {
        std::ranges::stable_sort(songs, {}, [&](const auto* f) { return std::tuple(-rank(*f), -f->size); });
        std::vector<const FileFacts*> kept;
        for (const auto* f : songs) {
            const auto better = std::ranges::find_if(
                kept, [&](const auto* other) { return std::abs(other->durationMs - f->durationMs) < 3000; });
            if (better == kept.end()) kept.push_back(f);
            else add(*f, **better, false);
        }
    }
    return plan;
}

FilePlan planLayout(const Library& library, Layout layout, bool rename, const Cancel& cancel) {
    FilePlan plan{layout == Layout::Keep ? "rename" : "organise", {}, 0};
    const auto files = library.files();
    std::unordered_map<std::int64_t, int> discs;
    std::unordered_map<std::int64_t, std::map<std::string, int>> genres;
    for (const auto& f : files) {
        discs[f.albumId] = std::max(discs[f.albumId], discOf(f));
        if (!f.genre.empty()) ++genres[f.albumId][f.genre];
    }

    // A track number may come from the file's name alone. It must not be lost with that name.
    const bool flat = layout == Layout::Artist || layout == Layout::Songs;
    std::vector<char> numberless(files.size());
    if (flat && rename)
        parallelFor(files.size(), [&](std::size_t i) {
            const auto& f = files[i];
            if (!cancel && f.available && f.readable && f.track > 0 && nameHasNumber(f))
                numberless[i] = readTagValues(fromUtf8(f.path), "TRACKNUMBER").empty();
        });
    if (cancel) return plan;

    // The new folder of each file that may move.
    Folders folders;
    std::unordered_map<std::int64_t, std::string> goal;
    for (std::size_t i = 0; i < files.size(); ++i) {
        const auto& f = files[i];
        if (!f.available) continue;
        if (!f.readable || f.guessed || f.garbled || f.mainArtist == kUnknownArtist || numberless[i]) {
            ++plan.leftOut;
            continue;
        }
        const auto by = f.albumId ? f.albumBy : withoutGuests(f.mainArtist);
        std::vector<std::string> parts;
        switch (layout) {
            case Layout::Keep: break;
            case Layout::ArtistAlbum: parts = {by}; break;
            case Layout::Album: break;
            case Layout::Genre: {
                const auto& names = genres[f.albumId];
                const auto genre = f.albumId && !names.empty() ? std::ranges::max_element(names, {}, [](const auto& n) { return n.second; })->first
                                                               : f.genre;
                parts = {genre, by};
                break;
            }
            case Layout::Artist: parts = {by}; break;
            case Layout::Songs: break;
        }
        if ((layout == Layout::ArtistAlbum || layout == Layout::Genre) && f.albumId) parts.push_back(f.albumTitle);
        if (layout == Layout::Album && f.albumId) parts.push_back(f.albumTitle + " (" + by + ")");
        if ((layout == Layout::Album && !f.albumId) || (layout == Layout::Genre && parts[0].empty())) {
            ++plan.leftOut;
            continue;
        }
        // Without a new name, only a folder can say which disc the song is on.
        if (!rename && !flat && layout != Layout::Keep && f.albumId && discs[f.albumId] > 1)
            parts.push_back("CD" + std::to_string(discOf(f)));
        for (auto& part : parts) part = safeName(part, 60);
        goal[f.id] = layout == Layout::Keep ? toUtf8(fromUtf8(f.path).parent_path()) : folders.resolve(fromUtf8(f.root), parts);
    }

    // Albums without an "album artist" are told apart by their folder. Try out how the songs
    // would be grouped afterwards, and leave alone every album that would come out different.
    std::unordered_map<std::int64_t, std::int64_t> albumOf;
    for (const auto& f : files) albumOf[f.id] = f.albumId;
    while (layout != Layout::Keep) {
        std::vector<TrackTags> tracks;
        for (const auto& f : files) {
            const auto it = goal.find(f.id);
            const auto path = it == goal.end() ? fromUtf8(f.path) : fromUtf8(it->second) / "x";
            tracks.push_back({f.id, toUtf8(albumFolder(path)), f.album, f.albumArtist, f.mainArtist, f.year, f.compilation});
        }
        std::unordered_map<std::int64_t, int> parts;
        std::unordered_set<std::int64_t> wrong;
        for (const auto& group : groupAlbums(tracks)) {
            std::set<std::int64_t> albums;
            for (const auto id : group.tracks) albums.insert(albumOf[id]);
            for (const auto album : albums) {
                if (albums.size() > 1) wrong.insert(album);
                if (++parts[album] > 1) wrong.insert(album);
            }
        }
        const auto before = goal.size();
        std::erase_if(goal, [&](const auto& g) { return wrong.contains(albumOf[g.first]); });
        plan.leftOut += static_cast<int>(before - goal.size());
        if (goal.size() == before) break;
    }

    // Names that are in use now count as taken, even if their file is about to move.
    std::unordered_set<std::string> taken;
    for (const auto& f : files) taken.insert(matchKey(f.path));
    for (const auto& f : files) {
        const auto it = goal.find(f.id);
        if (it == goal.end()) continue;
        const auto path = fromUtf8(f.path);
        const auto ending = toUtf8(path.extension());
        auto stem = toUtf8(path.stem());
        if (rename) {
            stem = layout == Layout::Artist  ? f.title
                   : layout == Layout::Songs ? f.artist + " - " + f.title
                                             : albumFileName(f, discs[f.albumId] > 1 && f.albumId);
            stem = safeName(stem);
        }
        std::string target;
        for (int n = 1; n < 1000; ++n) {
            const auto candidate = fromUtf8(it->second) / fromUtf8(numbered(stem, n) + ending);
            const auto text = toUtf8(candidate);
            std::error_code error;
            if (matchKey(text) == matchKey(f.path) || (!taken.contains(matchKey(text)) && !fs::exists(candidate, error))) {
                target = text;
                break;
            }
        }
        if (target.empty() || target == f.path) continue;
        taken.insert(matchKey(target));
        FileStep step;
        step.track = f.id;
        step.root = f.root;
        step.source = f.path;
        step.target = target;
        plan.items.push_back({shortPath(f.path, f.root), shortPath(target, f.root), true, 1, {step}});
    }
    return plan;
}

FilePlan planNames(const Library& library, const Cancel& cancel) {
    FilePlan plan{"names", {}, 0};
    std::vector<FileFacts> files;
    for (auto& f : library.files())
        if (f.available && f.readable && !f.garbled) files.push_back(std::move(f));

    // For each name without its details: how many songs have each spelling.
    std::map<std::string, std::map<std::string, int>> artists, albums;
    const auto albumKey = [](const FileFacts& f) {
        const auto key = looseKey(f.album, false);
        const auto& by = f.albumArtist.empty() ? f.mainArtist : f.albumArtist;
        return key.empty() ? "" : looseKey(by, true) + "\n" + key;
    };
    for (const auto& f : files) {
        for (const auto* name : {&f.mainArtist, &f.albumArtist})
            if (const auto key = looseKey(*name, true); !key.empty() && *name != kUnknownArtist) ++artists[key][*name];
        if (const auto key = albumKey(f); !key.empty()) ++albums[key][f.album];
    }

    std::map<std::tuple<int, std::string, std::string, std::string>, PlanItem> items;
    const auto add = [&](const FileFacts& f, const char* field, const std::string& key, const std::string& name,
                         const std::map<std::string, std::map<std::string, int>>& names) {
        const auto it = names.find(key);
        if (key.empty() || it == names.end() || it->second.size() < 2) return;
        const auto best = bestSpelling(it->second);
        if (name == best) return;
        // The library may have repaired or guessed the name, so look at what the file says.
        auto before = readTagValues(fromUtf8(f.path), field);
        auto after = before;
        for (auto& value : after)
            if (tidy(value) == name) value = best;
        if (after == before) return;
        const bool isArtist = &names == &artists;
        auto& item = items[{isArtist ? 0 : 1, key, name, best}];
        item.from = name;
        item.to = best;
        // "The" can matter, so a person should look at those.
        item.sure = !isArtist || looseKey(name, false) == looseKey(best, false);
        FileStep step;
        step.kind = FileStep::Kind::Tags;
        step.track = f.id;
        step.root = f.root;
        step.source = f.path;
        step.tags = {{field, std::move(before), std::move(after)}};
        item.steps.push_back(std::move(step));
    };
    for (const auto& f : files) {
        if (cancel) return plan;
        if (f.mainArtist != kUnknownArtist) add(f, "ARTIST", looseKey(f.mainArtist, true), f.mainArtist, artists);
        add(f, "ALBUMARTIST", looseKey(f.albumArtist, true), f.albumArtist, artists);
        add(f, "ALBUM", albumKey(f), f.album, albums);
    }
    for (auto& [key, item] : items) {
        std::set<std::string> paths;
        for (const auto& step : item.steps) paths.insert(step.source);
        item.files = static_cast<int>(paths.size());
        plan.items.push_back(std::move(item));
    }
    return plan;
}

FilePlan planMissingTags(const Library& library, const Cancel& cancel) {
    FilePlan plan{"tags", {}, 0};
    std::vector<FileFacts> files;
    for (auto& f : library.files())
        if (f.available && f.readable && !f.garbled && (f.guessed || nameHasNumber(f))) files.push_back(std::move(f));
    std::vector<std::vector<TagChange>> changes(files.size());
    parallelFor(files.size(), [&](std::size_t i) {
        if (cancel) return;
        const auto& f = files[i];
        const auto fill = [&](const char* field, const std::string& value) {
            const auto before = readTagValues(fromUtf8(f.path), field);
            if (!value.empty() && std::ranges::all_of(before, [](const auto& v) { return tidy(v).empty(); }))
                changes[i].push_back({field, before, {value}});
        };
        fill("TITLE", f.title);
        fill("ARTIST", f.mainArtist == kUnknownArtist ? "" : f.mainArtist);
        fill("ALBUM", f.album);
        fill("TRACKNUMBER", f.track > 0 ? std::to_string(f.track) : "");
    });
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (changes[i].empty()) continue;
        const auto& f = files[i];
        std::string names;
        for (const auto& change : changes[i])
            names += std::string(names.empty() ? "" : " · ") + (change.field == "TRACKNUMBER" ? "#" : "") + change.after[0];
        FileStep step;
        step.kind = FileStep::Kind::Tags;
        step.track = f.id;
        step.root = f.root;
        step.source = f.path;
        step.tags = std::move(changes[i]);
        plan.items.push_back({shortPath(f.path, f.root), names, true, 1, {step}});
    }
    return plan;
}

FilePlan planCovers(const Library& library, bool insideSongs, const Cancel& cancel) {
    FilePlan plan{insideSongs ? "embed" : "covers", {}, 0};
    const auto files = library.files();

    if (insideSongs) {
        std::vector<char> lacks(files.size());
        parallelFor(files.size(), [&](std::size_t i) {
            const auto& f = files[i];
            if (!cancel && f.available && f.readable && !f.artwork.empty()) lacks[i] = !readPicture(fromUtf8(f.path));
        });
        std::map<std::int64_t, PlanItem> albums;
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (!lacks[i]) continue;
            const auto& f = files[i];
            auto& item = albums[f.albumId];
            item.from = f.albumTitle;
            item.to = f.albumBy;
            FileStep step;
            step.kind = FileStep::Kind::Embed;
            step.track = f.id;
            step.root = f.root;
            step.source = f.path;
            step.artwork = f.artwork;
            item.steps.push_back(std::move(step));
            item.files = static_cast<int>(item.steps.size());
        }
        for (auto& [id, item] : albums) plan.items.push_back(std::move(item));
        return plan;
    }

    // A picture in a folder counts for every song there, so all of them must be on one album.
    std::map<std::string, std::vector<const FileFacts*>> folders;
    for (const auto& f : files)
        if (f.available) folders[toUtf8(albumFolder(fromUtf8(f.path)))].push_back(&f);
    for (const auto& [folder, songs] : folders) {
        if (cancel) break;
        const auto& first = *songs[0];
        if (first.artwork.empty()) continue;
        if (std::ranges::any_of(songs, [&](const auto* f) { return f->albumId != first.albumId; })) {
            plan.leftOut += static_cast<int>(songs.size());
            continue;
        }
        std::set<fs::path> places{fromUtf8(folder)};
        for (const auto* f : songs) places.insert(fromUtf8(f->path).parent_path());
        bool has = false;
        for (const auto& place : places) {
            std::error_code error;
            for (fs::directory_iterator it(place, error), end; !error && it != end; it.increment(error))
                has |= coverRank(it->path()) >= 0;
        }
        if (has) continue;
        FileStep step;
        step.kind = FileStep::Kind::Cover;
        step.root = first.root;
        step.target = toUtf8(fromUtf8(folder) / "cover.jpg");
        step.artwork = first.artwork;
        plan.items.push_back({first.albumTitle, shortPath(step.target, step.root), true, 1, {step}});
    }
    return plan;
}

FilePlan planForget(const Library& library) {
    FilePlan plan{"forget", {}, 0};
    std::map<std::string, bool> connected;
    for (const auto& f : library.files()) {
        if (f.available) continue;
        const auto [it, added] = connected.try_emplace(f.root);
        std::error_code error;
        if (added) it->second = fs::is_directory(fromUtf8(f.root), error);
        if (!it->second) {
            ++plan.leftOut;
            continue;
        }
        FileStep step;
        step.kind = FileStep::Kind::Forget;
        step.track = f.id;
        step.root = f.root;
        step.source = f.path;
        plan.items.push_back({shortPath(f.path, f.root), "", true, 1, {step}});
    }
    return plan;
}

// --- Doing it -----------------------------------------------------------------------

namespace {

// Tag changes as text, for the library. These characters separate things and are not in names.
constexpr char kValue = '\x1f', kPart = '\x1e', kChange = '\x1d';

std::vector<std::string> split(const std::string& text, char at) {
    std::vector<std::string> out(1);
    for (const char c : text) {
        if (c == at) out.emplace_back();
        else out.back() += c;
    }
    return out;
}

std::string toText(const std::vector<TagChange>& changes) {
    std::string out;
    for (const auto& change : changes) {
        out += change.field;
        for (const auto* values : {&change.before, &change.after}) {
            out += kPart;
            for (const auto& value : *values) out += kValue + value;  // so that none differs from one empty one
        }
        out += kChange;
    }
    return out;
}

std::vector<TagChange> fromText(const std::string& text) {
    std::vector<TagChange> out;
    for (const auto& change : split(text, kChange)) {
        const auto parts = split(change, kPart);
        if (parts.size() != 3) continue;
        const auto values = [](const std::string& list) {
            auto found = split(list, kValue);
            found.erase(found.begin());
            return found;
        };
        out.push_back({parts[0], values(parts[1]), values(parts[2])});
    }
    return out;
}

class Worker {
public:
    Worker(Library& library, WorkResult& result, const Relocated& relocated)
        : library_(library), result_(result), relocated_(relocated) {}

    std::string tool;
    std::int64_t batch = 0;

    // Renames without ever replacing a file. Returns why it could not, or "".
    const char* rename(const fs::path& from, const fs::path& to) {
        std::error_code error, ignored;
        if (!fs::is_regular_file(from, error)) return kGone;
        // Changing only capitals finds the file itself at its new name.
        if (fs::exists(fs::symlink_status(to, error)) && !fs::equivalent(from, to, error)) return kTaken;
        fs::create_directories(to.parent_path(), ignored);
        fs::rename(from, to, error);
        // Something may be reading the file just now. Be patient, but not with every file.
        for (int i = 0; error == std::errc::permission_denied && i < 8 && patience_ > 0; ++i, --patience_) {
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
            fs::rename(from, to, error);
        }
        return error ? kLocked : "";
    }

    const char* move(std::int64_t track, const std::string& from, const std::string& to) {
        const auto id = note("move", from, to);
        const char* problem = rename(fromUtf8(from), fromUtf8(to));
        if (*problem) {
            library_.dropChange(id);
            return problem;
        }
        library_.fileMoved(from, to);
        if (relocated_ && track) relocated_(track, track, to);
        return "";
    }

    const char* remove(const FileStep& step) {
        const auto source = fromUtf8(step.source), keep = fromUtf8(step.target);
        std::error_code error;
        if (!fs::is_regular_file(source, error)) return kGone;
        if (!fs::is_regular_file(keep, error) || fs::equivalent(source, keep, error)) return kOtherGone;
        if (step.exact && !sameContents(source, keep, false)) return kDiffers;
        const auto root = fromUtf8(step.root);
        const auto wanted = root / kRemovedFolder / source.lexically_relative(root);
        auto target = wanted;
        for (int n = 2; fs::exists(target, error); ++n)
            target = wanted.parent_path() / fromUtf8(numbered(toUtf8(wanted.stem()), n) + toUtf8(wanted.extension()));
        const auto id = note("remove", step.source, toUtf8(target));
        if (const char* problem = rename(source, target); *problem) {
            library_.dropChange(id);
            return problem;
        }
        library_.fileReplaced(step.source, step.target);
        const auto now = library_.trackIds({step.target});
        if (relocated_ && !now.empty()) relocated_(step.track, now[0], step.target);
        return "";
    }

    const char* saveCover(const FileStep& step) {
        const auto jpeg = library_.artwork(step.artwork);
        const auto target = fromUtf8(step.target);
        std::error_code error;
        if (jpeg.empty()) return kGone;
        if (fs::exists(target, error)) return kTaken;
        const auto id = note("cover", "", step.target, std::to_string(jpeg.size()));
        std::ofstream(target, std::ios::binary) << jpeg;
        if (readFile(target) == jpeg) return "";
        fs::remove(target, error);
        library_.dropChange(id);
        return kNotWritten;
    }

    const char* embed(const FileStep& step) {
        const auto path = fromUtf8(step.source);
        std::error_code error;
        if (!fs::is_regular_file(path, error)) return kGone;
        const auto jpeg = library_.artwork(step.artwork);
        if (jpeg.empty() || readPicture(path)) return kTaken;
        return change("embed", step.source, "", [&] { return writePicture(path, jpeg); });
    }

    const char* tags(const std::string& source, const std::vector<TagChange>& changes) {
        std::error_code error;
        if (!fs::is_regular_file(fromUtf8(source), error)) return kGone;
        return change("tags", source, toText(changes), [&] { return writeTags(fromUtf8(source), changes); });
    }

    // The sound is the same, so its loudness does not have to be measured again.
    void rewritten(const std::string& path) {
        std::error_code error;
        const auto size = fs::file_size(fromUtf8(path), error);
        const auto time = fs::last_write_time(fromUtf8(path), error);
        if (!error)
            library_.fileRewritten(path, static_cast<std::int64_t>(size), static_cast<std::int64_t>(time.time_since_epoch().count()));
    }

    void count(const std::string& path, const char* problem) {
        if (*problem) result_.failed.push_back({path, problem});
        else ++result_.done;
    }

    // Removes the folder if nothing is in it, then the one around it, but never a music folder.
    void removeEmpty(fs::path folder) const {
        const auto roots = library_.folders();
        const auto inside = [&](const fs::path& path) {
            return std::ranges::any_of(roots, [&](const auto& root) {
                const auto rest = path.lexically_relative(fromUtf8(root));
                return !rest.empty() && rest != "." && *rest.begin() != "..";
            });
        };
        std::error_code error;
        while (inside(folder) && fs::is_directory(folder, error) && fs::is_empty(folder, error) && !error &&
               fs::remove(folder, error))
            folder = folder.parent_path();
    }

private:
    std::int64_t note(const char* kind, const std::string& source, const std::string& target, const std::string& data = "") {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        return library_.addChange({0, batch, std::chrono::duration_cast<std::chrono::seconds>(now).count(), tool, kind, source, target, data});
    }

    template <typename Write>
    const char* change(const char* kind, const std::string& path, const std::string& data, const Write& write) {
        const auto id = note(kind, path, "", data);
        if (!write()) {
            library_.dropChange(id);
            return kNotWritten;
        }
        rewritten(path);
        return "";
    }

    Library& library_;
    WorkResult& result_;
    const Relocated relocated_;
    int patience_ = 40;  // how often to try again, in all
};

// Files that belong to one song, or to an album as a whole, and should go with them.
std::vector<fs::path> companions(const fs::path& song) {
    std::vector<fs::path> out;
    std::error_code error;
    for (const char* ending : {".lrc", ".LRC"}) {
        auto file = song;
        file.replace_extension(ending);
        if (fs::is_regular_file(file, error)) {
            out.push_back(file);
            break;  // the two are the same file on most systems
        }
    }
    return out;
}

bool belongsToAlbum(const fs::path& file) {
    const auto ext = matchKey(toUtf8(file.extension()));
    return coverRank(file) >= 0 || ext == ".cue" || ext == ".log" || ext == ".nfo";
}

}  // namespace

WorkResult applyPlan(Library& library, const FilePlan& plan, const Library::Progress& progress, const Relocated& relocated) {
    WorkResult result;
    result.tool = plan.tool;
    Worker worker(library, result, relocated);
    worker.tool = plan.tool;
    worker.batch = library.nextBatch();

    // Several changes to one file's tags are made in one go.
    std::vector<FileStep> steps;
    std::unordered_map<std::string, std::size_t> tagged;
    for (const auto& item : plan.items)
        for (const auto& step : item.steps) {
            if (step.kind == FileStep::Kind::Tags) {
                const auto [it, added] = tagged.try_emplace(step.source, steps.size());
                if (!added) {
                    auto& tags = steps[it->second].tags;
                    tags.insert(tags.end(), step.tags.begin(), step.tags.end());
                    continue;
                }
            }
            steps.push_back(step);
        }

    std::map<fs::path, std::set<fs::path>> left;  // folders that songs left, and where those went

    int at = 0;
    for (const auto& step : steps) {
        if (progress && !progress(at++, static_cast<int>(steps.size()))) {
            result.stopped = true;
            break;
        }
        const char* problem = "";
        switch (step.kind) {
            case FileStep::Kind::Move: {
                const auto from = fromUtf8(step.source), to = fromUtf8(step.target);
                const auto others = companions(from);
                problem = worker.move(step.track, step.source, step.target);
                if (*problem) break;
                for (const auto& other : others) {
                    auto target = to;
                    target.replace_extension(other.extension());
                    worker.move(0, toUtf8(other), toUtf8(target));
                }
                if (from.parent_path() != to.parent_path()) left[from.parent_path()].insert(to.parent_path());
                break;
            }
            case FileStep::Kind::Remove:
                problem = worker.remove(step);
                if (!*problem) left[fromUtf8(step.source).parent_path()];
                break;
            case FileStep::Kind::Cover: problem = worker.saveCover(step); break;
            case FileStep::Kind::Embed: problem = worker.embed(step); break;
            case FileStep::Kind::Tags: problem = worker.tags(step.source, step.tags); break;
            case FileStep::Kind::Forget: library.forgetTrack(step.track); break;
        }
        worker.count(step.kind == FileStep::Kind::Cover ? step.target : step.source, problem);
    }

    // Covers and the like follow when a whole album has gone to a folder of its own. The
    // longest paths come first, so that "CD1" is done before the folder around it.
    std::map<fs::path, std::set<std::int64_t>> albums;  // in each folder; a song without one counts by itself
    if (!left.empty())
        for (const auto& f : library.files()) albums[fromUtf8(f.path).parent_path()].insert(f.albumId ? f.albumId : -f.id);
    std::vector<fs::path> order;
    for (const auto& [folder, to] : left) order.push_back(folder);
    std::ranges::sort(order, std::ranges::greater{}, [](const fs::path& p) { return p.native().size(); });
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto folder = order[i];
        const auto targets = left[folder];
        std::error_code error;
        std::vector<fs::path> extras;
        bool music = false;
        for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
            std::error_code ignored;
            if (it->is_directory(ignored)) music |= discFolder(toUtf8(it->path().filename())) > 0;
            else if (isMusicFile(it->path())) music = true;
            else if (belongsToAlbum(it->path())) extras.push_back(it->path());
        }
        if (music || error) continue;
        if (targets.size() == 1 && albums[*targets.begin()].size() == 1)
            for (const auto& extra : extras) worker.move(0, toUtf8(extra), toUtf8(*targets.begin() / extra.filename()));
        worker.removeEmpty(folder);
        if (discFolder(toUtf8(folder.filename())) && !targets.empty() && !fs::exists(folder, error)) {
            const auto around = folder.parent_path();
            if (!left.contains(around)) order.push_back(around);
            left[around].insert(targets.begin(), targets.end());
        }
    }
    return result;
}

WorkResult undoLast(Library& library, const Library::Progress& progress, const Relocated& relocated) {
    WorkResult result;
    result.undone = true;
    const auto changes = library.lastBatch();
    if (changes.empty()) return result;
    result.tool = changes[0].tool;
    Worker worker(library, result, relocated);
    int at = 0;
    for (const auto& c : changes) {
        if (progress && !progress(at++, static_cast<int>(changes.size()))) {
            result.stopped = true;
            break;
        }
        const auto source = fromUtf8(c.source), target = fromUtf8(c.target);
        std::error_code error;
        const char* problem = "";
        if (c.kind == "move" || c.kind == "remove") {
            // After a crash, the last change may have been written down but not made.
            const bool made = fs::exists(target, error) || !fs::exists(source, error);
            if (made) problem = worker.rename(target, source);
            if (!*problem) {
                if (c.kind == "move") library.fileMoved(c.target, c.source);
                const auto now = library.trackIds({c.source});
                if (relocated && !now.empty()) relocated(now[0], now[0], c.source);
                worker.removeEmpty(target.parent_path());
            }
        } else if (c.kind == "cover") {
            // Only if it is still the picture that was put there.
            if (std::to_string(fs::file_size(target, error)) == c.data && !error) fs::remove(target, error);
            if (fs::exists(target, error)) problem = kLocked;
        } else if (c.kind == "embed") {
            if (readPicture(source) && !writePicture(source, "")) problem = kNotWritten;
            worker.rewritten(c.source);
        } else if (c.kind == "tags") {
            auto tags = fromText(c.data);
            for (auto& tag : tags) std::swap(tag.before, tag.after);
            const bool made = !std::ranges::all_of(tags, [&](const auto& t) { return readTagValues(source, t.field) == t.after; });
            if (made && !writeTags(source, tags)) problem = kNotWritten;
            worker.rewritten(c.source);
        }
        // A change that cannot be undone is given up, so that it does not stand in the way of
        // older ones. A file that was taken away stays listed until it is back or deleted.
        if (!*problem || c.kind != "remove" || !fs::exists(target, error)) library.dropChange(c.id);
        worker.count(c.source.empty() ? c.target : c.source, problem);
    }
    return result;
}

WorkResult deleteRemoved(Library& library, const Library::Progress& progress) {
    WorkResult result;
    result.tool = "delete";
    Worker worker(library, result, {});
    const auto files = library.removedFiles();
    int at = 0;
    for (const auto& c : files) {
        if (progress && !progress(at++, static_cast<int>(files.size()))) {
            result.stopped = true;
            break;
        }
        const auto file = fromUtf8(c.target);
        std::error_code error;
        // Nothing outside the folder for removed files is ever deleted.
        if (std::find(file.begin(), file.end(), fs::path(kRemovedFolder)) == file.end()) continue;
        fs::remove(file, error);
        if (!error) {
            library.dropChange(c.id);
            worker.removeEmpty(file.parent_path());
        }
        worker.count(c.target, error ? kLocked : "");
    }
    return result;
}

}  // namespace lazy
