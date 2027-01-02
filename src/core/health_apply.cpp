#include "core/health.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <unordered_map>

#include "core/artwork.h"
#include "core/files.h"
#include "core/guess.h"
#include "core/text.h"

// Doing what was planned, and undoing it. All changes to music files are made here.
namespace lazy {
namespace {

namespace fs = std::filesystem;

// Reasons, in English. The interface translates them.
constexpr const char* kGone = "It is no longer there";
constexpr const char* kTaken = "Another file with that name is already there";
constexpr const char* kLocked = "It is in use or may not be changed";
constexpr const char* kOtherGone = "The copy to keep is no longer there";
constexpr const char* kDiffers = "The two copies are no longer the same";
constexpr const char* kNotWritten = "It could not be written, so it was left as it was";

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

// Makes changes to files, and takes them back. Each kind of change is followed by its undo.
// What is written down stays in people's libraries, so later versions must still understand it.
class Worker {
public:
    Worker(Library& library, WorkResult& result, const Relocated& relocated)
        : library_(library), result_(result), relocated_(relocated) {}

    std::string tool;
    std::int64_t batch = 0;

    // Takes back a change that was written down. Returns why it could not, or "".
    const char* undo(const FileChange& c) {
        const auto how = undoFor(c.kind);
        return how ? (this->*how)(c) : kNotWritten;
    }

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

    const char* undoMove(const FileChange& c) {
        if (const char* problem = putBack(c); *problem) return problem;
        library_.fileMoved(c.target, c.source);
        isBack(c);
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

    const char* undoRemove(const FileChange& c) {
        if (const char* problem = putBack(c); *problem) return problem;
        isBack(c);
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

    const char* undoCover(const FileChange& c) {
        const auto target = fromUtf8(c.target);
        std::error_code error;
        // Only if it is still the picture that was put there.
        if (std::to_string(fs::file_size(target, error)) == c.data && !error) fs::remove(target, error);
        return fs::exists(target, error) ? kLocked : "";
    }

    const char* embed(const FileStep& step) {
        const auto path = fromUtf8(step.source);
        std::error_code error;
        if (!fs::is_regular_file(path, error)) return kGone;
        const auto jpeg = library_.artwork(step.artwork);
        if (jpeg.empty() || readPicture(path)) return kTaken;
        return change("embed", step.source, "", [&] { return writePicture(path, jpeg); });
    }

    const char* undoEmbed(const FileChange& c) {
        const auto source = fromUtf8(c.source);
        const bool done = !readPicture(source) || writePicture(source, "");
        rewritten(c.source);
        return done ? "" : kNotWritten;
    }

    const char* tags(const std::string& source, const std::vector<TagChange>& changes) {
        std::error_code error;
        if (!fs::is_regular_file(fromUtf8(source), error)) return kGone;
        return change("tags", source, toText(changes), [&] { return writeTags(fromUtf8(source), changes); });
    }

    const char* undoTags(const FileChange& c) {
        const auto source = fromUtf8(c.source);
        auto tags = fromText(c.data);
        for (auto& tag : tags) std::swap(tag.before, tag.after);
        const bool made = !std::ranges::all_of(tags, [&](const auto& t) { return readTagValues(source, t.field) == t.after; });
        const bool done = !made || writeTags(source, tags);
        rewritten(c.source);
        return done ? "" : kNotWritten;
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
    using Undo = const char* (Worker::*)(const FileChange&);

    // Every kind of change that can be written down. nullptr if it is not one of them.
    static Undo undoFor(const std::string& kind) {
        if (kind == "move") return &Worker::undoMove;
        if (kind == "remove") return &Worker::undoRemove;
        if (kind == "cover") return &Worker::undoCover;
        if (kind == "embed") return &Worker::undoEmbed;
        if (kind == "tags") return &Worker::undoTags;
        return nullptr;
    }

    // Writes down a change before it is made.
    std::int64_t note(const char* kind, const std::string& source, const std::string& target, const std::string& data = "") {
        if (!undoFor(kind)) throw std::logic_error("a change that cannot be undone");  // so nothing is changed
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

    // The sound is the same, so its loudness does not have to be measured again.
    void rewritten(const std::string& path) {
        std::error_code error;
        const auto size = fs::file_size(fromUtf8(path), error);
        const auto time = fs::last_write_time(fromUtf8(path), error);
        if (!error)
            library_.fileRewritten(path, static_cast<std::int64_t>(size), static_cast<std::int64_t>(time.time_since_epoch().count()));
    }

    // Renames a file to what it was. After a crash, the last change may have been written
    // down but not made.
    const char* putBack(const FileChange& c) {
        const auto source = fromUtf8(c.source), target = fromUtf8(c.target);
        std::error_code error;
        const bool made = fs::exists(target, error) || !fs::exists(source, error);
        return made ? rename(target, source) : "";
    }

    void isBack(const FileChange& c) {
        const auto now = library_.trackIds({c.source});
        if (relocated_ && !now.empty()) relocated_(now[0], now[0], c.source);
        removeEmpty(fromUtf8(c.target).parent_path());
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
        const char* problem = worker.undo(c);
        std::error_code error;
        // A change that cannot be undone is given up, so that it does not stand in the way of
        // older ones. A file that was taken away stays listed until it is back or deleted.
        if (!*problem || c.kind != "remove" || !fs::exists(fromUtf8(c.target), error)) library.dropChange(c.id);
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
