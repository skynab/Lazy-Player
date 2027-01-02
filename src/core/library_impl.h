#pragma once
#include <SQLiteCpp/SQLiteCpp.h>
#include <SQLiteCpp/VariadicBind.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/library.h"

// What the library_*.cpp files share. Everything else uses core/library.h.
namespace lazy {

struct FoundFile;
struct TrackRecord;

// Takes the right to write from the start. Otherwise a change that begins by reading would
// fail if the other connection (the scan, or the interface) wrote in between.
struct Change : SQLite::Transaction {
    explicit Change(SQLite::Database& db) : Transaction(db, SQLite::TransactionBehavior::IMMEDIATE) {}
};

// A cover's name contains its size, so a browser never shows an old cover that had the same id.
#define ARTWORK_NAME "ifnull((SELECT w.id || '-' || length(w.jpeg) FROM artwork w WHERE w.id = a.artwork_id), '')"

// Queries for Impl::readTracks and Impl::readAlbums. Tracks are "t" and albums are "a".
std::string trackQuery(const std::string& rest);
std::string albumQuery(const std::string& where);

struct Library::Impl {
    SQLite::Database db;
    mutable std::unordered_map<std::string, std::unique_ptr<SQLite::Statement>> statements;

    explicit Impl(const std::filesystem::path& path);  // also brings an older library up to date

    // Prepares each statement once.
    template <typename... Args>
    SQLite::Statement& query(const std::string& sql, const Args&... args) const {
        auto& statement = statements[sql];
        if (!statement) statement = std::make_unique<SQLite::Statement>(db, sql);
        statement->reset();
        statement->clearBindings();
        if constexpr (sizeof...(args) > 0) SQLite::bind(*statement, args...);
        return *statement;
    }

    template <typename... Args>
    void run(const std::string& sql, const Args&... args) {
        auto& statement = query(sql, args...);
        while (statement.executeStep()) {}
        statement.reset();
    }

    template <typename... Args>
    std::int64_t number(const std::string& sql, const Args&... args) const {
        auto& statement = query(sql, args...);
        const std::int64_t value = statement.executeStep() ? statement.getColumn(0).getInt64() : 0;
        statement.reset();
        return value;
    }

    // Runs one change and tells whether it had any effect.
    template <typename... Args>
    bool changes(const std::string& sql, const Args&... args) {
        run(sql, args...);
        return db.getChanges() > 0;
    }

    // In library_browse.cpp.
    static std::vector<TrackSummary> readTracks(SQLite::Statement& rows);
    static std::vector<AlbumSummary> readAlbums(SQLite::Statement& rows);
    void useFoundCover(std::int64_t album);

    // In library_scan.cpp.
    std::int64_t artistId(const std::string& name);
    void save(std::int64_t folder, const FoundFile& file, const TrackRecord& record);
    void scanFolder(std::int64_t folder, const std::filesystem::path& root, ScanResult& result, const Progress& progress);
    void regroup();
    void updateArtwork(const Progress& progress, ScanResult& result);
};

}  // namespace lazy
