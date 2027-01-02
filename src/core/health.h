#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/library.h"
#include "core/tags.h"

namespace lazy {

// Tidying the music files themselves. This is the only part of Lazy Player that changes them.
//
// It works in two steps. A "plan" only looks, and lists what would happen. After a person has
// agreed, "applyPlan" does just that. Each change is written down in the library before it is
// made, so "undoLast" can take it back, even after a crash. Nothing is ever overwritten.
//
// The plans are in health_plan.cpp, and everything that changes files is in health_apply.cpp.

enum class Layout {
    Keep,         // only rename, in the same folder
    ArtistAlbum,  // Artist/Album/01 - Title
    Album,        // Album (Artist)/01 - Title
    Genre,        // Genre/Artist/Album/01 - Title
    Artist,       // Artist/Title
    Songs,        // Artist - Title
};

struct FileStep {
    enum class Kind { Move, Remove, Cover, Embed, Tags, Forget };
    Kind kind = Kind::Move;
    std::int64_t track = 0;
    std::string root;            // the music folder that the change must stay inside
    std::string source, target;  // for Remove, "target" is the copy that is kept
    bool exact = false;          // for Remove: both must be the same, byte for byte
    std::string artwork;         // for Cover and Embed: its name in the library
    std::vector<TagChange> tags;
};

// One thing that a person can agree to or not.
struct PlanItem {
    std::string from, to;
    bool sure = true;  // false if a person should look first
    int files = 1;
    std::vector<FileStep> steps;
};

struct FilePlan {
    std::string tool;
    std::vector<PlanItem> items;
    int leftOut = 0;  // files that were passed over, because too little is known about them
};

using Cancel = std::atomic<bool>;

// Songs that are there more than once. The best copy is kept.
FilePlan planDuplicates(const Library& library, const Cancel& cancel);
// Where files would go. Songs without proper tags stay where they are, because their folder
// may be all that tells what they are. So do albums that would be split or mixed together.
FilePlan planLayout(const Library& library, Layout layout, bool rename, const Cancel& cancel);
// Artists and albums that are spelled in more than one way, such as "Beatles" and "The Beatles".
FilePlan planNames(const Library& library, const Cancel& cancel);
// Writes names that the library took from file and folder names into the files.
FilePlan planMissingTags(const Library& library, const Cancel& cancel);
// Puts covers in the album's folder as "cover.jpg", or inside the songs. Only where there is none.
FilePlan planCovers(const Library& library, bool insideSongs, const Cancel& cancel);
// Library entries whose file is gone. Those on a drive that is not connected are left alone.
FilePlan planForget(const Library& library);

struct WorkResult {
    struct Failure {
        std::string path, reason;
    };
    std::string tool;
    bool undone = false;
    int done = 0;
    std::vector<Failure> failed;
    bool stopped = false;
};

// Called when a track has a new path, or when another track takes its place.
using Relocated = std::function<void(std::int64_t track, std::int64_t now, const std::string& path)>;

// Scan afterwards. None of these may run during a scan.
WorkResult applyPlan(Library& library, const FilePlan& plan, const Library::Progress& progress = {},
                     const Relocated& relocated = {});
WorkResult undoLast(Library& library, const Library::Progress& progress = {}, const Relocated& relocated = {});
// Deletes the duplicates that were taken away. This cannot be undone.
WorkResult deleteRemoved(Library& library, const Library::Progress& progress = {});

// A name that every system accepts as one part of a path.
std::string safeName(const std::string& text, std::size_t longest = 80);

}  // namespace lazy
