// ===========================================================================
// Flecs on several threads, held to Flecs on one: our patches to it
// (thirdparty/flecs/PATCHES.md). The world is the same game either way -- a
// writer, a walk that may be sorted, a reader after it -- so whatever the
// threads do, it has to end the same, entity by entity.
//
// Unpatched, "sorted" crashed: every worker sorted the same table at once. The
// races are ThreadSanitizer's to see, in the nightly's run of these tests
// (rmp ci nightly tsan), which has no suppression for Flecs.
// ===========================================================================

#include <doctest.h>

#include <flecs.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <thread>
#include <vector>

namespace {

struct Key {
    int order;
    int id;
};
struct Walked {
    int times;
    int out_of_order;
};
struct Read {
    int total;
};
struct Extra {};

// What one of the entities a scenario starts with ends as.
struct End {
    int order = 0;
    int walked = 0;
    int out_of_order = 0;
    int read = 0;
    int found = 0; // how many entities carry its id: one
    bool operator==(const End &) const = default;
};

struct Outcome {
    std::vector<End> entities;
    int frames_changed = 0; // as a query with detect_changes() saw it
    int unsorted_walks = 0; // steps back in a sorted query walked after the frame
    bool operator==(const Outcome &) const = default;
};

struct Scenario {
    std::string_view name;
    bool sorted = false; // the walk is order_by()
    bool threaded_writer = false; // what it is sorted by is written on the workers
    bool churn = false; // entities made and destroyed as it goes
    bool resize = false; // another number of threads every frame
};

constexpr auto PLAYED = std::to_array<Scenario>({
    { .name = "plain" },
    { .name = "sorted", .sorted = true },
    { .name = "sorted, what it is sorted by written on the workers just before",
      .sorted = true,
      .threaded_writer = true },
    { .name = "plain, written on the workers", .threaded_writer = true },
    { .name = "sorted, entities made and destroyed", .sorted = true, .churn = true },
    { .name = "sorted, another number of threads each frame",
      .sorted = true,
      .resize = true },
});

#if defined(RMP_SANITIZE_VALGRIND)
// Under memcheck, which runs one thread at a time and each of them some thirty
// times slower: it is there for the memory they touch, not for their timing.
constexpr int COUNT = 60;
constexpr int FRAMES = 5;
constexpr std::array THREADS{ 3 };
#else
constexpr int COUNT = 700;
constexpr int FRAMES = 24;
constexpr std::array THREADS{ 2, 4, 7 };
#endif

// A number that jumps about, so a sorted table is out of order every frame.
[[maybe_unused]] int shuffled(const int order) {
    return static_cast<int>((static_cast<std::uint32_t>(order) * 1103515245U + 12345U) &
                            0x7fffffffU);
}

// The comparison Flecs asks for, in its own types: order_by<Key>()'s typed one
// is called through a pointer of another type, which clang's UBSan stops.
// NOLINTBEGIN(custom-rmp-raw-pointer): Flecs's signature
[[maybe_unused]] int by_order(flecs::entity_t /*of_a*/, const void *a,
                              flecs::entity_t /*of_b*/, const void *b) {
    // NOLINTEND(custom-rmp-raw-pointer)
    const int left = static_cast<const Key *>(a)->order;
    const int right = static_cast<const Key *>(b)->order;
    return (left > right) - (left < right);
}

// What is built with Flecs's builders is out of the static analyzer's sight: it
// takes the temporary flecs::term each of them copies from for one whose address
// is kept (StackAddressEscape), in Flecs's header, where nothing can answer it.
void make_systems([[maybe_unused]] const flecs::world &world,
                  [[maybe_unused]] const Scenario &scenario) {
#if !defined(__clang_analyzer__)
    world.system<Key>("Shuffle")
        .multi_threaded(scenario.threaded_writer)
        .each([](Key &key) { key.order = shuffled(key.order); });
    auto walk = world.system<const Key, Walked>("Walk").multi_threaded();
    if (scenario.sorted) walk.order_by(world.component<Key>(), by_order);
    walk.run([sorted = scenario.sorted](flecs::iter &it) {
        while (it.next()) {
            const auto key = it.field<const Key>(0);
            const auto walked = it.field<Walked>(1);
            int last = -1;
            for (const std::size_t i : it) {
                ++walked[i].times;
                if (sorted && key[i].order < last) ++walked[i].out_of_order;
                last = key[i].order;
            }
        }
    });
    // Right after it: a sorted walk hands an entity to another worker than
    // this one does, so it has to have ended.
    world.system<const Walked, Read>("Read").multi_threaded().each(
        [](const Walked &walked, Read &read) { read.total += walked.times; });
#endif
}

struct Watching {
    flecs::query<const Read> changed; // detect_changes()
    flecs::query<const Key> in_order; // order_by()
};

Watching make_queries([[maybe_unused]] const flecs::world &world) {
#if defined(__clang_analyzer__)
    return {};
#else
    return { .changed = world.query_builder<const Read>().detect_changes().build(),
             .in_order = world.query_builder<const Key>()
                             .order_by(world.component<Key>(), by_order)
                             .build() };
#endif
}

Outcome play(const Scenario &scenario, const int threads) {
    flecs::world world;
    if (threads > 1) world.set_threads(threads);
    make_systems(world, scenario);
    const auto [changed, in_order] = make_queries(world);
    const auto make = [&world](const int order, const int id) {
        return world.entity()
            .set(Key{ .order = order, .id = id })
            .set(Walked{})
            .set(Read{});
    };
    for (int i = 0; i < COUNT; ++i) {
        const flecs::entity made = make(i * 7919, i);
        if (i % 3 == 0) made.add<Extra>(); // a second table
    }

    Outcome outcome;
    std::vector<flecs::entity> passing;
    for (int frame = 0; frame < FRAMES; ++frame) {
        if (scenario.resize && threads > 1) world.set_threads(2 + (frame % threads));
        if (scenario.churn && frame % 4 == 0)
            for (int i = 0; i < 40; ++i) passing.push_back(make(i, COUNT));
        if (scenario.churn && frame % 4 == 2) {
            for (const flecs::entity &entity : passing) entity.destruct();
            passing.clear();
        }
        world.progress(1.0f / 60);
        outcome.frames_changed += changed.changed() ? 1 : 0;
        changed.each([](const Read &) {}); // seen: what comes next is new
        int last = -1;
        in_order.each([&](const Key &key) {
            if (key.order < last) ++outcome.unsorted_walks;
            last = key.order;
        });
    }

    outcome.entities.resize(COUNT);
    world.each([&](const Key &key, const Walked &walked, const Read &read) {
        if (key.id >= COUNT) return;
        End &end = outcome.entities[static_cast<std::size_t>(key.id)];
        end = End{ .order = key.order,
                   .walked = walked.times,
                   .out_of_order = walked.out_of_order,
                   .read = read.total,
                   .found = end.found + 1 };
    });
    return outcome;
}

void hold_to_one_thread(const Scenario &scenario) {
    const Outcome one = play(scenario, 1);
    // One thread is the reference, so what it says is checked first.
    REQUIRE(one.entities.size() == static_cast<std::size_t>(COUNT));
    int wrong = 0;
    for (const End &end : one.entities) {
        const bool right = end.walked == FRAMES && end.out_of_order == 0 &&
            end.read == FRAMES * (FRAMES + 1) / 2 && end.found == 1;
        if (!right) ++wrong;
    }
    CHECK(wrong == 0);
    CHECK(one.frames_changed == FRAMES);
    CHECK(one.unsorted_walks == 0);
    for (const int threads : THREADS) {
        CAPTURE(threads);
        CHECK(play(scenario, threads) == one);
    }
}

// Every so many waits, a thread wakes with nobody having called it, which
// POSIX and Windows both allow. Flecs's own wait underneath.
struct {
    std::atomic<unsigned> waits{ 0 };
    std::atomic<unsigned> woken{ 0 };
    ecs_os_api_cond_wait_t real = nullptr;
} spurious;

void sometimes_wake(ecs_os_cond_t condition, ecs_os_mutex_t mutex) {
    if (++spurious.waits % 5 != 0) {
        spurious.real(condition, mutex);
        return;
    }
    ++spurious.woken;
    ecs_os_mutex_unlock(mutex);
    std::this_thread::yield();
    ecs_os_mutex_lock(mutex);
}

} // namespace

TEST_SUITE("flecs") {
    TEST_CASE("on two, four and seven threads a world ends as it does on one") {
        for (const Scenario &scenario : PLAYED) {
            CAPTURE(scenario.name);
            hold_to_one_thread(scenario);
        }
    }

    TEST_CASE("a worker that wakes with nobody calling it goes back to waiting") {
        {
            const flecs::world fills_the_os_api;
        }
        spurious.real = ecs_os_api.cond_wait_;
        REQUIRE(spurious.real != nullptr);
        ecs_os_api.cond_wait_ = sometimes_wake;
        for (const Scenario &scenario : PLAYED) {
            CAPTURE(scenario.name);
            hold_to_one_thread(scenario);
        }
        ecs_os_api.cond_wait_ = spurious.real;
        CHECK(spurious.woken > 0);
    }
}
