#include <doctest/doctest.h>

#include <algorithm>
#include <string>

#include "audio/queue.h"

using namespace lazy;

static std::vector<QueueItem> letters(const std::string& names) {
    std::vector<QueueItem> out;
    for (char c : names) {
        QueueItem item;
        item.track = c;
        out.push_back(item);
    }
    return out;
}
static std::string show(const Queue& q) {
    std::string out;
    for (const auto& item : q.items()) out += static_cast<char>(item.track);
    return out;
}
static std::string playing(const Queue& q) {
    return q.currentItem() ? std::string(1, static_cast<char>(q.currentItem()->track)) : "";
}
static std::uint64_t key(const Queue& q, char name) {
    return std::ranges::find(q.items(), static_cast<std::int64_t>(name), &QueueItem::track)->key;
}

TEST_CASE("adding, moving and removing keep the current track") {
    Queue q;
    q.replace(letters("abcd"), 1);
    CHECK(playing(q) == "b");
    q.insertNext(letters("xy"));
    q.append(letters("z"));
    CHECK(show(q) == "abxycdz");
    CHECK(q.move(key(q, 'z'), 0));
    CHECK(q.move(key(q, 'b'), 6));
    CHECK(show(q) == "zaxycdb");
    CHECK(playing(q) == "b");
    CHECK(q.remove(key(q, 'z')));
    CHECK(playing(q) == "b");
    CHECK(q.remove(key(q, 'b')));  // the current and last track
    CHECK(playing(q) == "a");
    CHECK(q.remove(key(q, 'a')));
    CHECK(playing(q) == "x");
    CHECK_FALSE(q.remove(12345));
    CHECK_FALSE(q.move(key(q, 'x'), 99));
    q.clear();
    CHECK(q.currentItem() == nullptr);
    CHECK(q.next() == nullptr);
    q.insertNext(letters("n"));
    CHECK(playing(q) == "n");
}

TEST_CASE("repeat decides what follows") {
    Queue q;
    q.replace(letters("ab"), 1);
    CHECK(q.after(key(q, 'b')) == nullptr);
    CHECK(q.next() == nullptr);
    q.setRepeat(Repeat::All);
    CHECK(q.after(key(q, 'b'))->track == 'a');
    q.setRepeat(Repeat::One);
    CHECK(q.after(key(q, 'b'))->track == 'b');
    CHECK(q.next()->track == 'a');  // the Next button still moves on
    CHECK(q.previous()->track == 'a');
}

TEST_CASE("shuffle plays everything once and can be undone") {
    const std::string all = "abcdefghijklmnopqrstuvwxyz";
    Queue q;
    q.replace(letters(all), 5);
    q.setShuffle(true);
    CHECK(playing(q) == "f");
    CHECK(*q.current() == 0);
    CHECK(show(q) != all);
    auto sorted = show(q);
    std::ranges::sort(sorted);
    CHECK(sorted == all);

    q.insertNext(letters("12"));
    CHECK(show(q).substr(0, 3) == "f12");
    q.append(letters("9"));
    q.setShuffle(false);
    CHECK(show(q) == "abcdef12ghijklmnopqrstuvwxyz9");
    CHECK(playing(q) == "f");

    q.setShuffle(true);
    q.replace(letters(all), 3);
    CHECK(playing(q) == "d");
    q.setShuffle(false);
    CHECK(show(q) == all);
}
