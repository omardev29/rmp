// ---------------------------------------------------------------------------
// examples/ecs/02_flecs/src/main.cpp
//
// A swarm in Flecs, on four threads: its units are entities, their data are
// components, and what they do are systems -- the scene owns the world and
// steps it. rmp gives it the three things Flecs has no answer for: a grid of
// who is where (rmp::ecs::Grid, which any number of threads may query at
// once), one draw call for the whole swarm (rmp::ecs::SpriteBatch), and the
// window, the input and the frame around it.
//
// Each frame: Flecs moves the units, puts where they are now in the grid and
// lets each one count its neighbours, the first and the last spread over four
// workers; then the units that touch bounce apart. A crowded unit glows. Space
// adds five hundred more.
//
// On the web it has its four threads when the game asks for them -- [web]
// threads = true, which compiles it with Emscripten's -pthread, and a page
// served cross-origin isolated -- and one otherwise: there a thread cannot
// start, and Flecs stops the game when one does not.
//
// Flecs is compiled into a game whose rmp.toml says [ecs] flecs = true; an
// example gets it by including <flecs.h>. Run it: `rmp example 02_flecs`.
// ---------------------------------------------------------------------------

#include <flecs.h>

#include <rmp/app.h>
#include <rmp/ecs.h>
#include <rmp/input.h>
#include <rmp/random.h>
#include <rmp/scene.h>
#include <rmp/ui.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace {

// The components: plain data, nothing else.
struct Position {
    Vector2 at;
};
struct Velocity {
    Vector2 v;
};
struct Neighbours {
    int count = 0;
};

constexpr int START = 1500;
constexpr int MORE = 500;
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
constexpr int THREADS = 1;
#else
constexpr int THREADS = 4;
#endif
constexpr float SIZE = 5;
constexpr float SPEED = 50;
constexpr float SIGHT = 10; // how far a unit counts its neighbours
constexpr int CROWDED = 4;
constexpr Color CALM{ 120, 200, 140, 255 };
constexpr Color TENSE{ 255, 120, 90, 255 };
constexpr auto WIDTH = static_cast<float>(RMP_WINDOW_WIDTH);
constexpr auto HEIGHT = static_cast<float>(RMP_WINDOW_HEIGHT);

// Whether two units are coming closer: then touching is a collision, and
// otherwise they are already parting.
bool closing(Vector2 a, Vector2 b, Vector2 va, Vector2 vb) {
    return ((b.x - a.x) * (vb.x - va.x)) + ((b.y - a.y) * (vb.y - va.y)) < 0;
}

void bounce(float &at, float &speed, float most) {
    if (at < 0 || at > most) {
        at = std::clamp(at, 0.0f, most);
        speed = -speed;
    }
}

} // namespace

class SwarmScene : public rmp::Scene {
public:
    void _ready() override {
        background = Color{ 16, 18, 24, 255 };
        rmp::input::action("more", KEY_SPACE, GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
        _world.set_threads(THREADS);

        // Flecs's builders keep a pointer into themselves, which clang's
        // analyzer reads as stack memory leaving the call (flecs.h,
        // query_builder_i::with): `rmp lint` is not shown them. The game
        // builds and runs them as written, under ASan in every debug run.
#ifndef __clang_analyzer__
        // doc-region: systems
        // Each unit moves itself: its own data only, so any thread may.
        _world.system<Position, Velocity>("Move").multi_threaded().each(
            [](flecs::iter &it, std::size_t, Position &p, Velocity &v) {
                p.at.x += v.v.x * it.delta_time();
                p.at.y += v.v.y * it.delta_time();
                bounce(p.at.x, v.v.x, WIDTH - SIZE);
                bounce(p.at.y, v.v.y, HEIGHT - SIZE);
            });
        // The grid of where every unit is NOW: after Move, or two that meet in
        // this frame are not found until the next one. Not multi_threaded():
        // Flecs waits for every worker before it and lets them go after it.
        _world.system<const Position>("Index").run([this](flecs::iter &it) {
            _boxes.clear();
            _entities.clear();
            while (it.next()) {
                const auto position = it.field<const Position>(0);
                for (const std::size_t i : it) {
                    _boxes.push_back({ position[i].at.x, position[i].at.y, SIZE, SIZE });
                    _entities.push_back(it.entity(i));
                }
            }
            _grid.build(_boxes);
        });
        // Each unit counts who is near: the grid is read by every worker at
        // once, each into a vector of its own -- thread_local is one a thread.
        _world.system<const Position, Neighbours>("Perceive")
            .multi_threaded()
            .each([this](const Position &p, Neighbours &n) {
                thread_local std::vector<std::uint32_t> seen;
                _grid.query(
                    Rectangle{ p.at.x - SIGHT, p.at.y - SIGHT, 2 * SIGHT, 2 * SIGHT },
                    seen);
                n.count = static_cast<int>(seen.size()) - 1; // not itself
            });
        // doc-region-end: systems
        _drawn = _world.query<const Position, const Neighbours>();
#endif
        add(START);
    }

    void _update(float delta) override {
        if (rmp::input::just_pressed("more")) add(MORE);
        // Move, Index, Perceive, in the order they were made. A delta of 0 --
        // a game's first frame -- would make Flecs read a clock of its own.
        if (delta <= 0) return;
        _world.progress(delta);
        bounce_touching(); // the pairs of the same grid, on this thread
    }

    void _draw() override {
        _batch.clear();
        _drawn.each([this](const Position &p, const Neighbours &n) {
            _batch.add({ .position = p.at,
                         .size = { SIZE, SIZE },
                         .tint = n.count >= CROWDED ? TENSE : CALM });
        });
        BeginMode2D(camera.raylib());
        _batch.draw();
        EndMode2D();

        rmp::ui::begin({ .placement = rmp::ui::Align::TOP_LEFT });
        rmp::ui::text(
            TextFormat("%d units on %d threads", _world.count<Position>(), THREADS));
        rmp::ui::end();
    }

private:
    void add(int count) {
        for (int i = 0; i < count; ++i) {
            const Vector2 heading = rmp::random::direction();
            _world.entity()
                .set(Position{ { rmp::random::range(0.0f, WIDTH - SIZE),
                                 rmp::random::range(0.0f, HEIGHT - SIZE) } })
                .set(Velocity{ { heading.x * SPEED, heading.y * SPEED } })
                .set(Neighbours{});
        }
    }

    // Two that run into each other swap their velocities.
    void bounce_touching() {
        for (const rmp::ecs::Pair &pair : _grid.pairs()) {
            Velocity &a = _world.entity(_entities[pair.a]).get_mut<Velocity>();
            Velocity &b = _world.entity(_entities[pair.b]).get_mut<Velocity>();
            const Rectangle &box_a = _boxes[pair.a];
            const Rectangle &box_b = _boxes[pair.b];
            if (closing({ box_a.x, box_a.y }, { box_b.x, box_b.y }, a.v, b.v))
                std::swap(a.v, b.v);
        }
    }

    flecs::world _world;
    flecs::query<const Position, const Neighbours> _drawn;

    std::vector<Rectangle> _boxes; // the grid's, in its order
    std::vector<flecs::entity_t> _entities; // which entity each box is
    rmp::ecs::Grid _grid;
    rmp::ecs::SpriteBatch _batch;
};

RMP_GAME(SwarmScene);
