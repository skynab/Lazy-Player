#include "core/tags.h"

#include <asfproperties.h>
#include <fileref.h>
#include <mp4properties.h>
#include <tpropertymap.h>
#include <tvariant.h>

#include <algorithm>
#include <array>
#include <charconv>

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
    const TagLib::FileRef file(path.c_str());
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
    const TagLib::FileRef file(path.c_str(), false);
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

std::string readLyricsTag(const std::filesystem::path& path) {
    const TagLib::FileRef file(path.c_str(), false);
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
