// ---------------------------------------------------------------------------
// tests/perf/perf_rmp.cpp
//
// The framework's half of the performance suite (tools/perf_check.py): one
// case a run, written the way a game writes it -- a scene, objects, behaviors
// -- and tests/perf/perf_raylib.c is the same case in plain raylib, which is
// what "the framework's overhead" is measured against.
//
//   PERF_CASE    static, moving, orbit, orbit_collide, behaviors3,
//                bunnymark, scenes, churn; and outside the object model,
//                rmp::ecs as a game with an ECS writes it: ecs_bunnymark
//                (arrays of bunnies, one SpriteBatch) and ecs_grid (squares
//                moved in arrays, their pairs from an rmp::ecs::Grid);
//                and what stands still on most screens: ui_menu (a title and
//                N buttons of rmp::ui), ui_texts (N lines of text) and map
//                (one Tiled layer of N x N,
//                the view on its middle)
//   PERF_N       how many objects (for scenes: how many scenes, a thousand
//                objects split between them)
//   PERF_WARM    frames before the measurement starts
//   PERF_FRAMES  frames measured
//
// Under callgrind (--collect-atstart=no) the measured frames are exactly the
// instructions collected: CALLGRIND_TOGGLE_COLLECT at the first and after the
// last. Without it, each frame's wall time, from one _update to the next.
// PERF_ALLOCS is how many times the measured frames asked for memory, whoever
// did: with operator new, and on Linux with malloc(), calloc() and realloc() too,
// which is how raylib and the other C libraries ask (the linker's --wrap, in
// tests/perf.cmake).
// It runs under the smoke test's fixed 1/60 s step (RAY_TEST_MAX_FRAMES), so
// a run is the same run every time and its instructions a number that
// does not move.
// ---------------------------------------------------------------------------

#include <rmp/app.h>
#include <rmp/assets.h>
#include <rmp/behavior.h>
#include <rmp/ecs.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/tilemap.h>
#include <rmp/ui.h>

#include <rlgl.h> // rlDrawRenderBatchActive(), before PERF_PICTURE reads the frame

#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#endif

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Every time the program asks for memory, counted while the frames are measured.
// NOLINTBEGIN(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads,custom-rmp-raw-pointer,bugprone-reserved-identifier,readability-identifier-naming)
static struct {
    bool counting = false;
    std::int64_t asked = 0;

    void ask() {
        if (counting) ++asked;
    }
} memory;

#if defined(RMP_PERF_WRAPS_MALLOC)
// The linker hands every malloc() of the program to __wrap_malloc(), and the real
// one is __real_malloc(): the names are its own.
extern "C" {
void *__real_malloc(std::size_t size);
void *__real_calloc(std::size_t count, std::size_t size);
void *__real_realloc(void *old, std::size_t size);
void *__wrap_malloc(std::size_t size) {
    memory.ask();
    return __real_malloc(size);
}
void *__wrap_calloc(std::size_t count, std::size_t size) {
    memory.ask();
    return __real_calloc(count, size);
}
void *__wrap_realloc(void *old, std::size_t size) {
    memory.ask();
    return __real_realloc(old, size);
}
}
#endif

void *operator new(std::size_t size) {
#if !defined(RMP_PERF_WRAPS_MALLOC)
    memory.ask();
#endif
    void *got = std::malloc(size == 0 ? 1 : size);
    if (got == nullptr) std::abort();
    return got;
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t /*size*/) noexcept { std::free(p); }
// NOLINTEND(cppcoreguidelines-no-malloc,cppcoreguidelines-owning-memory,misc-new-delete-overloads,custom-rmp-raw-pointer,bugprone-reserved-identifier,readability-identifier-naming)

// The behaviors below are interface implementations: their signatures belong
// to the contract, as tests/property/behavior_prop.cpp's do.
// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)
namespace {

constexpr float WORLD_WIDTH = 800;
constexpr float WORLD_HEIGHT = 450;
constexpr int SCENES_OBJECTS = 1000;

std::optional<std::string> env(std::string_view name) {
    const std::string key(name);
    // NOLINTNEXTLINE(custom-rmp-raw-pointer): what getenv() hands back, copied at once
    const char *value = std::getenv(key.c_str());
    if (value == nullptr) return std::nullopt;
    return std::string(value);
}

// What DrawTexture() is handed, an int cut toward zero, as perf_raylib.c
// casts it.
float whole(float x) { return static_cast<float>(static_cast<int>(x)); }

// A whole number from the environment, or the fallback for one that is not.
int env_int(std::string_view name, int fallback) {
    const std::optional<std::string> value = env(name);
    if (!value) return fallback;
    int out = fallback;
    const auto [end, error] =
        std::from_chars(value->data(), value->data() + value->size(), out);
    return error == std::errc{} && end == value->data() + value->size() ? out : fallback;
}

// callgrind's collection on or off (--collect-atstart=no): nothing without it.
void toggle_measurement() {
#if __has_include(<valgrind/callgrind.h>)
    CALLGRIND_TOGGLE_COLLECT;
#endif
}

// The same numbers on every run and in perf_raylib.c: a 32-bit LCG.
struct Lcg {
    std::uint32_t state = 12345;
    float next(float lo, float hi) {
        state = state * 1664525U + 1013904223U;
        return lo + (static_cast<float>(state >> 8) / 16777216.0f) * (hi - lo);
    }
};

struct Gravity {
    float pull = 500;
    void _update(rmp::Object &self, float delta) { self.velocity.y += pull * delta; }
};

struct Tick {
    int ticks = 0;
    void _update(rmp::Object &, float) { ++ticks; }
};

struct Settle {
    void _late_update(rmp::Object &self, float) {
        self.rotation = std::fmod(self.rotation, 360.0f);
    }
};

struct Lifetime {
    float left = 1;
    void _update(rmp::Object &self, float delta) {
        left -= delta;
        if (left <= 0) self.destroy();
    }
};

constexpr Rectangle WORLD{ 0, 0, WORLD_WIDTH, WORLD_HEIGHT };

Color colour_of(int i) {
    return Color{ static_cast<unsigned char>(i * 7), static_cast<unsigned char>(i * 13),
                  static_cast<unsigned char>(i * 29), 255 };
}

rmp::Object &square(rmp::Scene &scene, Lcg &rng, int i, Vector2 velocity) {
    rmp::Object &o =
        scene.spawn({ .position = { rng.next(0, WORLD_WIDTH), rng.next(0, WORLD_HEIGHT) },
                      .shape = { .kind = rmp::ShapeKind::RECTANGLE,
                                 .size = { 8, 8 },
                                 .color = colour_of(i) },
                      .velocity = velocity,
                      .edges = rmp::Edge::BOUNCE,
                      .bounds = WORLD });
    o.collision_layer = 0; // these collide with nothing: the cases that do say so
    o.collision_mask = 0;
    return o;
}

rmp::Object &orbiter(rmp::Scene &scene, Lcg &rng, int i, bool collide) {
    rmp::Object &o = scene.spawn({ .shape = { .kind = rmp::ShapeKind::RECTANGLE,
                                              .size = { 8, 8 },
                                              .color = colour_of(i) } });
    if (!collide) {
        o.collision_layer = 0;
        o.collision_mask = 0;
    }
    o.add<rmp::behavior::Orbit>(
        { .point = { rng.next(40, WORLD_WIDTH - 40), rng.next(40, WORLD_HEIGHT - 40) },
          .radius = static_cast<float>(20 + i % 40),
          .degrees_per_second =
              static_cast<float>(45 + i % 90) * (i % 2 != 0 ? 1.0f : -1.0f),
          .angle = static_cast<float>(i % 360),
          .face = rmp::behavior::Face::OUTWARD });
    return o;
}

// One of the scenes of the "scenes" case: its share of moving squares, and
// the scenes under it keep running and drawing. Each pushes the next from its
// _ready() -- one push a frame, since a frame takes one push of a type -- so
// the stack is whole a few frames in, long before the measurement starts.
class Layer : public rmp::Scene {
public:
    Layer(int count, int above) : _count(count), _above(above) {
        updates_below = true;
        draws_below = true;
    }
    void _ready() override {
        Lcg rng{ static_cast<std::uint32_t>(_count + _above) * 7919U };
        for (int i = 0; i < _count; ++i)
            square(*this, rng, i, { rng.next(-120, 120), rng.next(-120, 120) });
        if (_above > 0) push<Layer>(_count, _above - 1);
    }

private:
    int _count;
    int _above;
};

class Perf : public rmp::Scene {
public:
    void _ready() override {
        // `rmp test perf` on a GPU (tools/perf_check.py): nothing waits for
        // the screen, whatever [window] vsync and fps say -- plain raylib's
        // program never asks for either.
        // Never on the web, where the browser paces the frame
        // (NoSetTargetFpsOnTheWebTest); the suite does not build there.
#if !defined(PLATFORM_WEB) && !defined(__EMSCRIPTEN__)
        if (env("PERF_VSYNC_OFF") == "1") {
            ClearWindowState(FLAG_VSYNC_HINT);
            SetTargetFPS(0);
        }
#endif
        _case = env("PERF_CASE").value_or("static");
        _n = env_int("PERF_N", 0);
        _warm = env_int("PERF_WARM", 10);
        _frames = env_int("PERF_FRAMES", 30);
        _bunny = rmp::assets::load_texture("bunny.png");
        Lcg rng;
        if (_case == "static") {
            for (int i = 0; i < _n; ++i) square(*this, rng, i, {});
        } else if (_case == "moving") {
            for (int i = 0; i < _n; ++i)
                square(*this, rng, i, { rng.next(-120, 120), rng.next(-120, 120) });
        } else if (_case == "orbit" || _case == "orbit_collide") {
            for (int i = 0; i < _n; ++i) orbiter(*this, rng, i, _case == "orbit_collide");
        } else if (_case == "behaviors3") {
            for (int i = 0; i < _n; ++i) {
                rmp::Object &o = orbiter(*this, rng, i, false);
                o.add<Tick>();
                o.add<Settle>();
            }
        } else if (_case == "bunnymark") {
            for (int i = 0; i < _n; ++i) bunny(rng);
        } else if (_case == "ecs_bunnymark") {
            background = BLACK; // what perf_raylib.c clears to
            for (int i = 0; i < _n; ++i) {
                _at.push_back(
                    { rng.next(0, WORLD_WIDTH), rng.next(0, WORLD_HEIGHT / 2) });
                _speed.push_back({ rng.next(-250, 250), rng.next(-250, 250) });
            }
        } else if (_case == "ecs_grid") {
            background = BLACK;
            for (int i = 0; i < _n; ++i) {
                _at.push_back({ rng.next(0, WORLD_WIDTH), rng.next(0, WORLD_HEIGHT) });
                _speed.push_back({ rng.next(-120, 120), rng.next(-120, 120) });
            }
        } else if (_case == "map") {
            map = rmp::assets::load_map("tiles.json");
            if (!map.valid())
                std::abort(); // an empty map is a case that measures nothing
            camera.position = { static_cast<float>(_n) * 8, static_cast<float>(_n) * 8 };
        } else if (_case == "ui_menu") {
            for (int i = 0; i < _n; ++i) _labels.push_back("Button " + std::to_string(i));
        } else if (_case == "scenes") {
            const int scenes = std::max(1, _n);
            if (scenes > 1) push<Layer>(SCENES_OBJECTS / scenes, scenes - 2);
            for (int i = 0; i < SCENES_OBJECTS / scenes; ++i)
                square(*this, rng, i, { rng.next(-120, 120), rng.next(-120, 120) });
        }
        _times.reserve(static_cast<std::size_t>(std::max(0, _frames)) + 1);
        _rng = rng;
        _last = std::chrono::steady_clock::now();
    }

    void _update(float delta) override {
        const auto now = std::chrono::steady_clock::now();
        if (_frame > _warm && _frame <= _warm + _frames)
            _times.push_back(
                std::chrono::duration<double, std::milli>(now - _last).count());
        _last = now;
        if (_frame == _warm || _frame == _warm + _frames) {
            toggle_measurement();
            memory.counting = _frame == _warm;
        }
        if (_case == "churn") churn(delta);
        if (_case == "ecs_bunnymark" || _case == "ecs_grid") move_arrays(delta);
        if (_case == "ecs_grid") pair_up();
        if (++_frame > _warm + _frames) finish();
    }

    // The same picture perf_raylib.c draws: in the world, under the scene's
    // camera -- a scene's own _draw() is in screen space, and the crowd drawn
    // there was a 320x180 corner of the world at two and a half times the
    // size, more pixels early and fewer later than raylib's, so its
    // instructions (frames 10 to 30) and its time (30 to 270) measured two
    // other pictures -- and each one where raylib puts it: a bunny's corner at
    // its centre less half its size, as DrawTexture is given it; a square
    // turned about its centre, as DrawRectanglePro's origin says.
    void _draw() override {
        if (_case == "ui_menu") menu();
        if (_case == "ui_texts") texts();
        if (_case == "ui_menu" || _case == "ui_texts" || _case == "map") take_picture();
        if (_case != "ecs_bunnymark" && _case != "ecs_grid") return;
        _batch.clear();
        if (_case == "ecs_bunnymark") {
            const Vector2 half{ static_cast<float>(_bunny.raw().width) / 2,
                                static_cast<float>(_bunny.raw().height) / 2 };
            for (const Vector2 &at : _at)
                _batch.add(
                    { .position = { whole(at.x - half.x), whole(at.y - half.y) } });
        } else {
            for (std::size_t i = 0; i < _at.size(); ++i)
                _batch.add({ .position = _at[i],
                             .size = { 8, 8 },
                             .origin = { 4, 4 },
                             .tint = colour_of(static_cast<int>(i)) });
        }
        BeginMode2D(camera.raylib());
        if (_case == "ecs_bunnymark") {
            _batch.draw(_bunny);
        } else {
            _batch.draw();
        }
        EndMode2D();
        take_picture();
    }

private:
    // churn: _n objects alive at any time, each living one second, so a
    // sixtieth of them made and destroyed every frame.
    void churn(float delta) {
        _owed += static_cast<float>(_n) * delta;
        while (_owed >= 1) {
            _owed -= 1;
            rmp::Object &o =
                square(*this, _rng, _made, { _rng.next(-60, 60), _rng.next(-60, 60) });
            o.add<Lifetime>();
            ++_made;
        }
    }

    // ecs_*: the bunnies or squares in two arrays, moved and bounced in one
    // loop as perf_raylib.c moves its own -- gravity for the bunnies, and a
    // turn back where half the thing would leave the world, moving out.
    void move_arrays(float delta) {
        const bool falls = _case == "ecs_bunnymark";
        const Vector2 half = falls
            ? Vector2{ static_cast<float>(_bunny.raw().width) / 2,
                       static_cast<float>(_bunny.raw().height) / 2 }
            : Vector2{ 4, 4 };
        for (std::size_t i = 0; i < _at.size(); ++i) {
            if (falls) _speed[i].y += 500 * delta;
            _at[i].x += _speed[i].x * delta;
            _at[i].y += _speed[i].y * delta;
            Vector2 &v = _speed[i];
            if ((_at[i].x - half.x < 0 && v.x < 0) ||
                (_at[i].x + half.x > WORLD_WIDTH && v.x > 0))
                v.x = -v.x;
            if ((_at[i].y - half.y < 0 && v.y < 0) ||
                (_at[i].y + half.y > WORLD_HEIGHT && v.y > 0))
                v.y = -v.y;
        }
    }

    // ecs_grid: every square's box into the grid, and the pairs that touch.
    void pair_up() {
        _boxes.clear();
        for (const Vector2 &at : _at) _boxes.push_back({ at.x, at.y, 8, 8 });
        _grid.build(_boxes);
        _touching += _grid.pairs().size();
    }

    // PERF_PICTURE: the last measured frame's pixels, raw RGBA, beside
    // perf_raylib.c's (tools/perf_check.py's same_picture()).
    void take_picture() {
        if (_frame != _warm + _frames) return;
        const std::optional<std::string> picture = env("PERF_PICTURE");
        if (!picture) return;
        rlDrawRenderBatchActive();
        const Image shot = LoadImageFromScreen();
        ExportImage(shot, picture->c_str());
        UnloadImage(shot);
    }

    // Words of a menu as long as they come: none of them fits where a std::string
    // keeps a short one.
    void texts() {
        rmp::ui::begin({ .gap = 2 });
        for (int i = 0; i < _n; ++i)
            rmp::ui::text("A line of a menu, long enough to read");
        rmp::ui::end();
    }

    void menu() {
        rmp::ui::begin({ .gap = 2 });
        rmp::ui::text("A menu");
        for (const std::string &label : _labels) {
            if (rmp::ui::button(label)) ++_touching;
        }
        rmp::ui::end();
    }

    void bunny(Lcg &rng) {
        rmp::Object &b = spawn(
            { .position = { rng.next(0, WORLD_WIDTH), rng.next(0, WORLD_HEIGHT / 2) },
              .velocity = { rng.next(-250, 250), rng.next(-250, 250) },
              .edges = rmp::Edge::BOUNCE,
              .bounds = WORLD });
        b.sprite.texture = _bunny;
        b.collision_layer = 0;
        b.collision_mask = 0;
        b.add<Gravity>();
    }

    void finish() {
        if (_done) return;
        _done = true;
        std::ranges::sort(_times);
        double sum = 0;
        for (const double t : _times) sum += t;
        const double median = _times.empty() ? 0 : _times[_times.size() / 2];
        const double mean = _times.empty() ? 0 : sum / static_cast<double>(_times.size());
        // The window as it is and not as it was asked for: a window manager may
        // have made it another size, and then its frames are other pixels.
        std::printf("PERF_DONE case=%s n=%d frames=%d median_ms=%.5f mean_ms=%.5f "
                    "window=%dx%d\n",
                    _case.c_str(), _n, static_cast<int>(_times.size()), median, mean,
                    GetRenderWidth(), GetRenderHeight());
        std::printf("PERF_ALLOCS %s\n", std::to_string(memory.asked).c_str());
        if (_case == "ecs_grid") std::printf("PERF_PAIRS %zu\n", _touching);
        std::fflush(stdout);
        rmp::app::quit();
    }

    std::string _case;
    int _n = 0;
    int _warm = 10;
    int _frames = 30;
    int _frame = 0;
    int _made = 0;
    float _owed = 0;
    bool _done = false;
    Lcg _rng;
    rmp::Texture _bunny;
    std::vector<Vector2> _at; // ecs_*: where each one is
    std::vector<Vector2> _speed;
    std::vector<std::string> _labels; // ui_menu: what its buttons say
    std::vector<Rectangle> _boxes;
    rmp::ecs::Grid _grid;
    rmp::ecs::SpriteBatch _batch;
    std::size_t _touching = 0;
    std::vector<double> _times;
    std::chrono::steady_clock::time_point _last;
};

} // namespace
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)

RMP_GAME(Perf);
