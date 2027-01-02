#include "core/tags.h"

#include <asfproperties.h>
#include <fileref.h>
#include <mp4properties.h>
#include <tfilestream.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdlib>
#include <functional>

#include "core/text.h"

namespace lazy {
namespace {

std::string extension(const std::filesystem::path& path) { return matchKey(toUtf8(path.extension())); }

// "7", "7/12" and "1998-05-01" all start with the number that matters.
int leadingNumber(const std::string& text) {
    int value = 0;
    std::from_chars(text.data(), text.data() + text.size(), value);
    return std::clamp(value, 0, 9999);
}

// A file opened for reading only. Given just a path, TagLib asks to write as well, and then
// Windows lets nobody else open the file, nor us if somebody else has it open.
struct Reading {
    TagLib::FileStream stream;  // first, because "file" uses it to the end
    TagLib::FileRef file;
    explicit Reading(const std::filesystem::path& path, bool withAudio = false)
        : stream(path.c_str(), true), file(&stream, withAudio) {}
};

}  // namespace

bool isMusicFile(const std::filesystem::path& path) {
    static constexpr std::array<std::string_view, 12> known = {
        ".mp3", ".flac", ".wav", ".m4a", ".m4p", ".aac", ".ogg", ".oga", ".opus", ".wma", ".aif", ".aiff"};
    // macOS leaves "._song.mp3" companions, which are not music, on shared drives.
    return std::ranges::find(known, extension(path)) != known.end() &&
           !toUtf8(path.filename()).starts_with("._");
}

FileTags readTags(const std::filesystem::path& path) {
    FileTags tags;
    const Reading reading(path, true);
    const auto& file = reading.file;
    if (file.isNull() || !file.audioProperties()) {
        if (extension(path) == ".m4p") tags.status = FileStatus::Protected;
        return tags;
    }
    const auto* audio = file.audioProperties();
    tags.durationMs = audio->lengthInMilliseconds();
    tags.status = tags.durationMs > 0 ? FileStatus::Ok : FileStatus::Unreadable;
    const auto* asf = dynamic_cast<const TagLib::ASF::Properties*>(audio);
    const auto* mp4 = dynamic_cast<const TagLib::MP4::Properties*>(audio);
    if ((asf && asf->isEncrypted()) || (mp4 && mp4->isEncrypted()) || extension(path) == ".m4p")
        tags.status = FileStatus::Protected;

    const auto properties = file.properties();
    const auto all = [&](const char* name) {
        std::vector<std::string> values;
        for (const auto& value : properties.value(name)) {
            auto text = tidy(repairText(value.to8Bit(true)));
            if (text.empty()) continue;
            tags.garbled |= looksGarbled(text);
            values.push_back(std::move(text));
        }
        return values;
    };
    const auto first = [&](const char* name) {
        const auto values = all(name);
        return values.empty() ? std::string() : values.front();
    };
    tags.title = first("TITLE");
    tags.album = first("ALBUM");
    tags.albumArtist = first("ALBUMARTIST");
    tags.artists = all("ARTIST");
    tags.genres = all("GENRE");
    tags.year = leadingNumber(first("DATE"));
    tags.track = leadingNumber(first("TRACKNUMBER"));
    tags.disc = leadingNumber(first("DISCNUMBER"));
    tags.compilation = leadingNumber(first("COMPILATION")) == 1;
    return tags;
}

std::optional<std::string> readPicture(const std::filesystem::path& path) {
    const Reading reading(path);
    const auto& file = reading.file;
    if (file.isNull()) return std::nullopt;
    std::optional<std::string> found;
    for (const auto& picture : file.complexProperties("PICTURE")) {
        const auto data = picture.value("data").toByteVector();
        if (data.isEmpty()) continue;
        const bool front = picture.value("pictureType").toString() == "Front Cover";
        if (front || !found) found = std::string(data.data(), data.size());
        if (front) break;
    }
    return found;
}

namespace {

std::vector<std::string> exactValues(const TagLib::FileRef& file, const std::string& field) {
    std::vector<std::string> out;
    if (!file.isNull())
        for (const auto& value : file.properties().value(field)) out.push_back(value.to8Bit(true));
    return out;
}

// "edit" changes the copy, and "check" looks at the result.
bool rewrite(const std::filesystem::path& path, const std::function<bool(TagLib::FileRef&)>& edit,
             const std::function<bool(const std::filesystem::path&)>& check) {
    namespace fs = std::filesystem;
    const auto before = readTags(path);
    if (before.status != FileStatus::Ok) return false;
    // A name that scans pass by. The ending stays, because TagLib goes by it.
    auto copy = path.parent_path() / "._lazyplayer";
    copy += path.extension();
    std::error_code error, ignored;
    bool ok = fs::copy_file(path, copy, fs::copy_options::overwrite_existing, error);
    if (ok) {
        TagLib::FileRef file(copy.c_str());
        ok = !file.isNull() && edit(file) && file.save();
    }
    if (ok) {
        const auto after = readTags(copy);
        ok = after.status == FileStatus::Ok && std::abs(after.durationMs - before.durationMs) < 100 && check(copy);
    }
    if (ok) {
        fs::rename(copy, path, error);
        ok = !error;
    }
    if (!ok) fs::remove(copy, ignored);
    return ok;
}

}  // namespace

std::vector<std::string> readTagValues(const std::filesystem::path& path, const std::string& field) {
    return exactValues(Reading(path).file, field);
}

bool writeTags(const std::filesystem::path& path, const std::vector<TagChange>& changes) {
    return rewrite(
        path,
        [&](TagLib::FileRef& file) {
            auto properties = file.properties();
            for (const auto& change : changes) {
                if (exactValues(file, change.field) != change.before) return false;
                TagLib::StringList values;
                for (const auto& value : change.after) values.append(TagLib::String(value, TagLib::String::UTF8));
                if (values.isEmpty()) properties.erase(change.field);
                else properties.replace(change.field, values);
            }
            file.setProperties(properties);
            return true;
        },
        [&](const std::filesystem::path& copy) {
            return std::ranges::all_of(
                changes, [&](const TagChange& change) { return readTagValues(copy, change.field) == change.after; });
        });
}

bool writePicture(const std::filesystem::path& path, const std::string& jpeg) {
    return rewrite(
        path,
        [&](TagLib::FileRef& file) {
            TagLib::List<TagLib::VariantMap> pictures;
            if (!jpeg.empty()) {
                TagLib::VariantMap picture;
                picture["data"] = TagLib::ByteVector(jpeg.data(), static_cast<unsigned int>(jpeg.size()));
                picture["pictureType"] = TagLib::String("Front Cover");
                picture["mimeType"] = TagLib::String("image/jpeg");
                pictures.append(picture);
            }
            return file.setComplexProperties("PICTURE", pictures);
        },
        [&](const std::filesystem::path& copy) { return readPicture(copy).value_or("") == jpeg; });
}

std::string readLyricsTag(const std::filesystem::path& path) {
    const Reading reading(path);
    const auto& file = reading.file;
    if (file.isNull()) return {};
    std::string best;
    for (const auto& [name, values] : file.properties()) {
        // Some files add a description, as in "LYRICS:ENG".
        if (!name.startsWith("LYRICS") && !name.startsWith("UNSYNCEDLYRICS")) continue;
        for (const auto& value : values)
            if (const auto text = repairText(value.to8Bit(true)); text.size() > best.size()) best = text;
    }
    return best;
}

}  // namespace lazy
