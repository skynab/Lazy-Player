#include "core/library_impl.h"

#include <algorithm>
#include <cmath>
#include <optional>

// How loud each song is, for even volume.
namespace lazy {
namespace {

// The stored loudness of a track "t", if it is for the file as it is now.
constexpr const char* kMeasured = " JOIN loudness l ON l.path = t.path AND l.size = t.size AND l.modified = t.modified ";
constexpr const char* kUnmeasured =
    " FROM tracks t WHERE t.available = 1 AND t.status = 'ok' AND NOT EXISTS"
    " (SELECT 1 FROM loudness l WHERE l.path = t.path AND l.size = t.size AND l.modified = t.modified) ";

}  // namespace

std::optional<Unmeasured> Library::nextUnmeasured(const std::vector<std::int64_t>& first) const {
    const auto read = [](SQLite::Statement& rows) {
        std::optional<Unmeasured> out;
        if (rows.executeStep())
            out = Unmeasured{rows.getColumn(0).getInt64(), rows.getColumn(1).getString(), rows.getColumn(2).getInt64(),
                             rows.getColumn(3).getInt64()};
        rows.reset();
        return out;
    };
    const std::string select = std::string("SELECT t.id, t.path, t.size, t.modified") + kUnmeasured;
    for (const auto id : first)
        if (auto found = read(impl_->query(select + "AND t.id = ?", id))) return found;
    return read(impl_->query(select + "ORDER BY t.album_id, t.id LIMIT 1"));
}

int Library::unmeasured() const {
    return static_cast<int>(impl_->number(std::string("SELECT count(*)") + kUnmeasured));
}

void Library::saveLoudness(const Unmeasured& file, std::optional<StoredLoudness> loudness) {
    auto& row = impl_->query("INSERT OR REPLACE INTO loudness(path, size, modified, lufs, peak) VALUES(?,?,?,?,?)");
    row.bind(1, file.path);
    row.bind(2, file.size);
    row.bind(3, file.modified);
    if (loudness) {
        row.bind(4, loudness->lufs);
        row.bind(5, loudness->peak);
    }
    row.executeStep();
    row.reset();
}

std::optional<StoredLoudness> Library::trackLoudness(std::int64_t track) const {
    auto& rows = impl_->query(
        std::string("SELECT l.lufs, l.peak FROM tracks t") + kMeasured + "WHERE t.id = ? AND l.lufs IS NOT NULL", track);
    std::optional<StoredLoudness> out;
    if (rows.executeStep()) out = StoredLoudness{rows.getColumn(0).getDouble(), rows.getColumn(1).getDouble()};
    rows.reset();
    return out;
}

std::optional<StoredLoudness> Library::albumLoudness(std::int64_t track) const {
    auto& rows = impl_->query(std::string("SELECT l.lufs, l.peak, t.duration_ms FROM tracks t") + kMeasured +
                                  "WHERE t.album_id = (SELECT album_id FROM tracks WHERE id = ?) AND l.lufs IS NOT NULL",
                              track);
    // The average of the sound's power, in which long tracks count for more.
    double power = 0, time = 0, peak = 0;
    while (rows.executeStep()) {
        const double duration = std::max(1.0, rows.getColumn(2).getDouble());
        power += duration * std::pow(10, rows.getColumn(0).getDouble() / 10);
        time += duration;
        peak = std::max(peak, rows.getColumn(1).getDouble());
    }
    rows.reset();
    if (time == 0) return trackLoudness(track);  // not on an album
    return StoredLoudness{10 * std::log10(power / time), peak};
}

}  // namespace lazy
