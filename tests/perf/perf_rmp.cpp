// ---------------------------------------------------------------------------
// tests/perf/perf_rmp.cpp
//
// The framework's half of the performance suite (tools/perf_check.py): one
// case a run, written the way a game writes it -- a scene, objects, behaviors
// -- and tests/perf/perf_raylib.c is the same case in plain raylib, which is
// what "the framework's overhead" is measured against.
//
//   PERF_CASE    static, moving, orbit, orbit_collide, behaviors3,
//                bunnymark, scenes, churn
//   PERF_N       how many objects (for scenes: how many scenes, a thousand
//                objects split between them)
//   PERF_WARM    frames before the measurement starts
//   PERF_FRAMES  frames measured
//
// Under callgrind (--collect-atstart=no) the measured frames are exactly the
// instructions collected: CALLGRIND_TOGGLE_COLLECT at the first and after the
// last. Without it, each frame's time, the thread's (thread_ms()), from one
// _update to the next.
// It runs under the smoke test's fixed 1/60 s step (RAY_TEST_MAX_FRAMES), so
// a run is the same run every time and its instructions a number that
// does not move.
// ---------------------------------------------------------------------------

#include <rmp/app.h>
#include <rmp/assets.h>
#include <rmp/behavior.h>
#include <rmp/object.h>
#include <rmp/scene.h>

#if __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#endif

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// The milliseconds this thread has run, not the wall clock (Omar,
// 2026-12-19): on a shared runner the time the machine gave to somebody else
// is not in it, and it landed on one program more than the other -- the same
// instructions measured 1.18 times raylib's frame on one runner and 1.60 on
// another. perf_raylib.c reads the same clock. Wall time where a thread has
// no clock of its own to ask.
double thread_ms() {
    timespec now{};
#if defined(__unix__) || defined(__APPLE__)
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &now);
#else
    timespec_get(&now, TIME_UTC);
#endif
    return (static_cast<double>(now.tv_sec) * 1000.0) +
           (static_cast<double>(now.tv_nsec) / 1e6);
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
        } else if (_case == "scenes") {
            const int scenes = std::max(1, _n);
            if (scenes > 1) push<Layer>(SCENES_OBJECTS / scenes, scenes - 2);
            for (int i = 0; i < SCENES_OBJECTS / scenes; ++i)
                square(*this, rng, i, { rng.next(-120, 120), rng.next(-120, 120) });
        }
        _rng = rng;
        _last = thread_ms();
    }

    void _update(float delta) override {
        const double now = thread_ms();
        if (_frame > _warm && _frame <= _warm + _frames) _times.push_back(now - _last);
        _last = now;
        if (_frame == _warm || _frame == _warm + _frames) {
            toggle_measurement();
        }
        if (_case == "churn") churn(delta);
        if (++_frame > _warm + _frames) finish();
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
        std::printf("PERF_DONE case=%s n=%d frames=%d median_ms=%.5f mean_ms=%.5f\n",
                    _case.c_str(), _n, static_cast<int>(_times.size()), median, mean);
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
    std::vector<double> _times;
    double _last = 0;
};

} // namespace
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)

RMP_GAME(Perf);
