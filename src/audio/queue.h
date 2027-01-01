#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <random>
#include <vector>

namespace lazy {

enum class Repeat { Off, All, One };

struct QueueItem {
    std::uint64_t key = 0;    // unique in the queue; the same track can appear twice
    std::int64_t track = 0;   // the library's id for the track
    std::filesystem::path path;
    double duration = 0;      // seconds
    double order = 0;         // place in the unshuffled queue
};

// The list of tracks to play. Knows nothing about sound. Not thread-safe.
class Queue {
public:
    const std::vector<QueueItem>& items() const { return items_; }
    std::optional<std::size_t> current() const { return current_; }
    const QueueItem* currentItem() const { return current_ ? &items_[*current_] : nullptr; }
    const QueueItem* find(std::uint64_t key) const;

    // Replaces the queue. With shuffle on, the chosen track still plays first.
    void replace(std::vector<QueueItem> items, std::size_t start);
    void append(std::vector<QueueItem> items);
    void insertNext(std::vector<QueueItem> items);
    // Removing the current item makes the one after it current.
    bool remove(std::uint64_t key);
    bool move(std::uint64_t key, std::size_t to);
    void clear();
    bool select(std::uint64_t key);
    // For a file that was moved, or replaced by another copy. Returns false if it is not here.
    bool relocate(std::int64_t track, std::int64_t now, const std::filesystem::path& path);

    void setShuffle(bool on);
    bool shuffle() const { return shuffle_; }
    void setRepeat(Repeat repeat) { repeat_ = repeat; }
    Repeat repeat() const { return repeat_; }

    // What plays after the given item when it ends, or nullptr to stop.
    const QueueItem* after(std::uint64_t key) const;
    // What the Next and Previous buttons lead to. Unlike after(), these ignore Repeat::One.
    const QueueItem* next() const;
    const QueueItem* previous() const;

private:
    std::optional<std::size_t> indexOf(std::uint64_t key) const;
    void renumber();
    void shuffleAfterCurrent();
    void giveKeys(std::vector<QueueItem>& items);

    std::vector<QueueItem> items_;
    std::optional<std::size_t> current_;
    std::uint64_t nextKey_ = 1;
    bool shuffle_ = false;
    Repeat repeat_ = Repeat::Off;
    std::mt19937 random_{std::random_device{}()};
};

}  // namespace lazy
