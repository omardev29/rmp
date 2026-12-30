// The records a frame of the interface hands Clay (src/rmp/ui/recycled.h): where they are, what is
// in them, and when what they held is let go. Their count and order are proved
// (tests/prove/recycled.cpp).

#include "doctest.h"

#include "../src/rmp/ui/recycled.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace {

struct Record {
    std::shared_ptr<int> held;
    std::vector<int> numbers;
    int plain = 0;
};
using rmp::ui::detail::Recycled;

std::uintptr_t place(const Record &r) { return reinterpret_cast<std::uintptr_t>(&r); }

} // namespace

TEST_SUITE_BEGIN("ui: recycled records");

TEST_CASE("one stays where it was put while a thousand more are added") {
    Recycled<Record> records;
    records.add().plain = 1;
    const std::uintptr_t first = place(records.at(0));
    for (int i = 0; i < 1000; ++i) records.add().plain = i;
    CHECK(place(records.at(0)) == first);
    CHECK(records.at(0).plain == 1);
    CHECK(records.size() == 1001);
}

TEST_CASE("the next frame's are in the places of the last one's, and as new") {
    Recycled<Record> records;
    std::vector<std::uintptr_t> places;
    for (int frame = 0; frame < 3; ++frame) {
        for (std::size_t i = 0; i < 40; ++i) {
            Record &r = records.add();
            CHECK(r.plain == 0);
            CHECK(r.numbers.empty());
            CHECK(r.held == nullptr);
            if (frame == 0) {
                places.push_back(place(r));
            } else {
                CHECK(place(r) == places[i]);
            }
            r = { .held = std::make_shared<int>(1), .numbers = { 1, 2 }, .plain = 9 };
        }
        records.clear();
    }
}

TEST_CASE("what a record held is let go with it, not when its place is used next") {
    Recycled<Record> records;
    const auto texture = std::make_shared<int>(7);
    records.add().held = texture;
    records.add().held = texture;
    CHECK(texture.use_count() == 3);
    records.pop();
    CHECK(texture.use_count() == 2);
    records.clear();
    CHECK(texture.use_count() == 1);
    records.pop(); // there is none
    CHECK(records.empty());
    records.add().held = texture;
    records.forget();
    CHECK(texture.use_count() == 1);
    CHECK(records.empty());
}

TEST_SUITE_END();
