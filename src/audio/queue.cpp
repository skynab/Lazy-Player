#include "audio/queue.h"

#include <algorithm>
#include <iterator>

namespace lazy {

std::optional<std::size_t> Queue::indexOf(std::uint64_t key) const {
    const auto it = std::ranges::find(items_, key, &QueueItem::key);
    if (it == items_.end()) return std::nullopt;
    return static_cast<std::size_t>(it - items_.begin());
}

const QueueItem* Queue::find(std::uint64_t key) const {
    const auto i = indexOf(key);
    return i ? &items_[*i] : nullptr;
}

void Queue::giveKeys(std::vector<QueueItem>& items) {
    for (auto& item : items) item.key = nextKey_++;
}

// While not shuffled, the visible order is the real order.
void Queue::renumber() {
    if (shuffle_) return;
    double n = 0;
    for (auto& item : items_) item.order = n++;
}

void Queue::shuffleAfterCurrent() {
    const auto from = current_ ? *current_ + 1 : 0;
    std::shuffle(items_.begin() + static_cast<std::ptrdiff_t>(from), items_.end(), random_);
}

void Queue::replace(std::vector<QueueItem> items, std::size_t start) {
    giveKeys(items);
    items_ = std::move(items);
    current_.reset();
    double n = 0;
    for (auto& item : items_) item.order = n++;
    if (items_.empty()) return;
    current_ = std::min(start, items_.size() - 1);
    if (shuffle_) {
        std::swap(items_[0], items_[*current_]);
        current_ = 0;
        shuffleAfterCurrent();
    }
}

void Queue::append(std::vector<QueueItem> items) {
    if (items.empty()) return;
    giveKeys(items);
    double n = 0;
    for (const auto& item : items_) n = std::max(n, item.order + 1);
    for (auto& item : items) item.order = n++;
    items_.insert(items_.end(), std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    if (!current_) current_ = 0;
}

bool Queue::relocate(std::int64_t track, std::int64_t now, const std::filesystem::path& path) {
    bool found = false;
    for (auto& item : items_) {
        if (item.track != track) continue;
        item.track = now;
        item.path = path;
        found = true;
    }
    return found;
}

void Queue::insertNext(std::vector<QueueItem> items) {
    if (!current_) return append(std::move(items));
    if (items.empty()) return;
    giveKeys(items);
    // Squeeze the new items in directly after the current one in the unshuffled order.
    const double here = items_[*current_].order;
    double following = here + 1;
    for (const auto& item : items_)
        if (item.order > here) following = std::min(following, item.order);
    const double step = (following - here) / static_cast<double>(items.size() + 1);
    for (std::size_t i = 0; i < items.size(); ++i) items[i].order = here + step * static_cast<double>(i + 1);
    items_.insert(items_.begin() + static_cast<std::ptrdiff_t>(*current_ + 1),
                  std::make_move_iterator(items.begin()), std::make_move_iterator(items.end()));
    renumber();
}

bool Queue::remove(std::uint64_t key) {
    const auto i = indexOf(key);
    if (!i) return false;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(*i));
    if (items_.empty()) {
        current_.reset();
    } else if (current_) {
        if (*i < *current_) --*current_;
        if (*current_ >= items_.size()) current_ = 0;
    }
    renumber();
    return true;
}

bool Queue::move(std::uint64_t key, std::size_t to) {
    const auto from = indexOf(key);
    if (!from || to >= items_.size()) return false;
    const auto playing = currentItem()->key;
    const auto at = [&](std::size_t i) { return items_.begin() + static_cast<std::ptrdiff_t>(i); };
    if (*from < to) std::rotate(at(*from), at(*from + 1), at(to + 1));
    else std::rotate(at(to), at(*from), at(*from + 1));
    current_ = indexOf(playing);
    renumber();
    return true;
}

void Queue::clear() {
    items_.clear();
    current_.reset();
}

bool Queue::select(std::uint64_t key) {
    const auto i = indexOf(key);
    if (i) current_ = i;
    return i.has_value();
}

void Queue::setShuffle(bool on) {
    if (on == shuffle_) return;
    shuffle_ = on;
    if (!current_) return;
    const auto playing = currentItem()->key;
    if (on) {
        std::swap(items_[0], items_[*current_]);
        current_ = 0;
        shuffleAfterCurrent();
    } else {
        std::ranges::stable_sort(items_, {}, &QueueItem::order);
        current_ = indexOf(playing);
        renumber();
    }
}

const QueueItem* Queue::after(std::uint64_t key) const {
    const auto i = indexOf(key);
    if (!i) return nullptr;
    if (repeat_ == Repeat::One) return &items_[*i];
    if (*i + 1 < items_.size()) return &items_[*i + 1];
    return repeat_ == Repeat::All ? &items_[0] : nullptr;
}

const QueueItem* Queue::next() const {
    if (!current_) return nullptr;
    if (*current_ + 1 < items_.size()) return &items_[*current_ + 1];
    return repeat_ == Repeat::Off ? nullptr : &items_[0];
}

const QueueItem* Queue::previous() const {
    if (!current_) return nullptr;
    if (*current_ > 0) return &items_[*current_ - 1];
    return repeat_ == Repeat::Off ? nullptr : &items_.back();
}

}  // namespace lazy
