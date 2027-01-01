// ---------------------------------------------------------------------------
// The object storage, the integrator, the edge rules and the draw pass.
//
// The public surface is include/rmp/object.h. What lives here is the half the
// user never calls, and the reason that header can stay free of <vector> and
// <algorithm>: the storage, the passes and the sort are in here, so a file with
// an entity in it does not pay for them and this one pays once. (<memory> the
// header does include: a Callback's state and a behavior are shared_ptrs.)
//
// THE STORAGE, and why it is a vector of unique_ptr and not something cleverer.
//
// What is genuinely hard to change later is not the container, it is the
// contract: spawn() returns T&, that reference is good for the whole frame, and
// between frames you use a handle with a generation. That contract requires
// pointers to be stable within a frame, which rules out the one option that
// would be meaningfully faster -- a contiguous array of a concrete type, where
// growing moves everything and every reference dies. The API closes that door
// on purpose, because the price of opening it is that `auto &bullet = spawn()`
// stops being safe and all user code has to speak in handles.
//
// Inside what the contract allows, this is the obvious implementation, and the
// arithmetic says it is enough: 2 000 objects are 2 000 pointer chases a frame,
// and even if every one were a full cache miss (~100 ns) that is 200 us against
// a 16.6 ms budget -- 1.2 % of the frame. Per-type pools come when a real game
// measures a reason, and when they do, spawn() still returns T& and a handle is
// still index plus generation, so it is a commit inside src/rmp/ and nothing
// else.
// ---------------------------------------------------------------------------

#include <rmp/behavior.h>
#include <rmp/object.h>
#include <rmp/scene.h>
#include <rmp/generated/size.h>

#include "../assets/animation_internal.h"
#include "../behavior/behavior_internal.h" // RuleIdentity
#include "../input/input_internal.h"
#include "../internal.h"
#include "object_internal.h"
#include "../assets/slots.h"
#include "../tilemap/tilemap_internal.h" // smallest_cell() and way_out(), for the way through the map

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <typeinfo>
#include <utility>
#include <vector>

namespace rmp {

namespace {

// A vector and not an unordered_map keyed by Scene*, for two reasons that
// point the same way: iterating a hash map of POINTERS is nondeterministic --
// the order changes between runs with ASLR, and clang-tidy says so -- and the
// stack is three scenes deep on a bad day, so a linear scan over it is cheaper
// than hashing anyway.
struct SceneObjects {
    const Scene *scene = nullptr;
    std::vector<unsigned> indices;
    // Of those, the ones whose type has an _input(): all that a key costs.
    std::vector<unsigned> listeners;
};

// A few distinct layer masks and a small set of players cover the common case.
// Overflow always falls back to the full scan. Store references in scene order
// (including the first pickup itself), never positions or distances.
struct Collectors {
    unsigned mask = 0;
    std::array<Ref<const Object>, 32> members{};
    std::size_t count = 0;
};

// =============================================================================
// CRITICAL -- OPTIMISED CODE (Collectible's magnets), READ src/rmp/CLAUDE.md
// ("Collectible's magnets") BEFORE CHANGING MagnetRun, plain_magnet(),
// nearest_offset() OR THE PATH IN update() BETWEEN ONE OBJECT'S BEHAVIORS AND
// THE NEXT'S. A run of plain pickups reuses the collectors the first one found;
// it is right only while NO game code runs between two of them. A new callback,
// hook or report on that path must end the run (run.clear()) BEFORE it is
// entered, or a pickup flies at a collector that stopped collecting.
// =============================================================================
struct MagnetRun {
    std::array<Collectors, 4> groups{};
    std::size_t used = 0;
    int reports = 0;
    bool requested = false;
    Ref<const Object> current;

    void clear() {
        used = 0;
        current = {};
    }

    bool can_reuse(const Object &self) {
        if (current != Ref<const Object>(self)) return false;
        const int now = rmp::detail::report_count();
        if (now == reports) return true;
        // A report sink can re-enter this very pickup, then change a layer.
        // Leave reuse disabled until the next object, even on the way back out.
        clear();
        reports = now;
        return false;
    }
};

// Every object, in one pool. The dot at every use says "file state".
struct {
    // Where each is, and what makes a handle to a dead one stay dead when its
    // slot is used again: assets/slots.h.
    detail::Slots<std::unique_ptr<Object>> slots;
    std::vector<SceneObjects> by_scene;
    std::vector<unsigned> pending_free;
    std::vector<unsigned> freed; // of those, collect()'s scratch
    // Scratch, reused every draw pass so the sort does not allocate every frame.
    std::vector<Object *> draw_order;
    // And the listeners', in the same order, while one of them hears.
    std::vector<Object *> hearing;
    // Every point at which the framework knows the world may have changed shape
    // or moved. See world_version() in object_internal.h for what reads it.
    unsigned world_version = 1;
    unsigned frame = 1; // how many times collect() has run, round and round
    MagnetRun magnets;
#if defined(RMP_TEST_SCENE_WALKS)
    std::size_t scene_walks = 0;
#endif
} pool;

std::vector<unsigned> *indices_for(const Scene *scene) {
    for (SceneObjects &entry : pool.by_scene) {
        if (entry.scene == scene) return &entry.indices;
    }
    return nullptr;
}

std::vector<unsigned> &indices_for_or_add(const Scene *scene) {
    if (std::vector<unsigned> *found = indices_for(scene)) return *found;
    pool.by_scene.push_back(SceneObjects{ .scene = scene });
    return pool.by_scene.back().indices;
}

// RMP_COVERAGE_OFF(an invariant's: off where the tests are measured)
// An invariant's.
[[maybe_unused]] bool spawned_by(const Object &object, const Scene &scene) {
    const Ref<Scene> made = Storage::spawned_in(object);
    return made && &*made == &scene;
}
// RMP_COVERAGE_ON

// The object in a slot, alive or not; empty when nothing is in it.
Ref<Object> object_at(unsigned index) {
    if (!pool.slots.taken(index) || !pool.slots.at(index)) return {};
    return Ref<Object>(*pool.slots.at(index));
}
// The same, and only one that is alive.
Ref<Object> alive_at(unsigned index) {
    const Ref<Object> object = object_at(index);
    return object && object->alive() ? object : Ref<Object>{};
}

// The screen a test handed in with set_test_screen(), instead of the window.
// Zero is "none". The dot says "file state".
struct {
    float width = 0;
    float height = 0;
} test_screen;

// A Spawner's budgets while its on_spawn runs (objects::detail::begin_spawn_budget),
// and the inert objects a spawn past it handed back: the caller keeps a
// reference for the frame, as to any spawn, so they live until collect().
struct Budget {
    Ref<Scene> scene;
    int left = -1;
};
struct {
    std::vector<Budget> budgets; // the innermost last
    std::vector<std::unique_ptr<Object>> inert;
    // The scenes being torn down (objects::detail::release_scene), the innermost
    // last. What an _end spawns into one has nowhere to live: it is inert too.
    std::vector<Ref<const Scene>> closing;
} spawning;

void free_inert() {
    // Out of the list first: a destructor is the game's code, and may spawn.
    static_cast<void>(
        std::exchange(spawning.inert, std::vector<std::unique_ptr<Object>>()));
}

// What ObjectOptions says, on the object.
void take_options(Object &made, const ObjectOptions &options) {
    made.position = options.position;
    made.velocity = options.velocity;
    made.scale = options.scale;
    made.rotation = options.rotation;
    made.layer = options.layer;
    made.visible = options.visible;
    made.edges = options.edges;
    made.bounds = options.bounds;
    // `size` is shorthand and `shape` is the full form, so the full form wins.
    // Writing both is not an error: `{ .size = {12,12}, .shape = circle(6) }`
    // is a circle, because that is the one that says what it means.
    if (options.shape.kind != ShapeKind::NONE) {
        made.shape = options.shape;
    } else if (options.size.x > 0 || options.size.y > 0) {
        made.shape = rmp::rect(options.size);
    }
}

// The view, for an object whose `bounds` are empty. GetScreenWidth() is 0
// before a window exists, which is exactly the case tests/object_test.cpp runs
// in, so the design size from the .toml stands in. A test that cares about a
// specific rectangle sets `bounds` and does not depend on either.
Rectangle view_rect() {
    if (test_screen.width > 0 && test_screen.height > 0) {
        return Rectangle{ 0, 0, test_screen.width, test_screen.height };
    }
    auto w = static_cast<float>(GetScreenWidth());
    auto h = static_cast<float>(GetScreenHeight());
    if (w <= 0 || h <= 0) {
        w = static_cast<float>(RMP_WINDOW_WIDTH);
        h = static_cast<float>(RMP_WINDOW_HEIGHT);
    }
    return Rectangle{ 0, 0, w, h };
}

bool empty_rect(const Rectangle &r) { return r.width <= 0 || r.height <= 0; }

bool finite(Vector2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// A box whose four edges are numbers: x, y, its size, and where it ends.
bool finite_box(const Rectangle &r) {
    return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) &&
        std::isfinite(r.height) && std::isfinite(r.x + r.width) &&
        std::isfinite(r.y + r.height);
}

// One line for every way a motion stops being a number -- a NaN force, an
// impulse into infinity, a frame that would carry an object past FLT_MAX --
// keyed by which, because they are the same mistake seen from three places
// and the first of them is the one worth reading.
void refuse_motion(std::string_view what, Vector2 v) {
    const std::string key(what); // %s and the key want the NUL a view does not promise
    RMP_REPORT_ONCE_KEYED(key.c_str(),
                          "OBJECT: %s (%g, %g) would leave the object somewhere no float "
                          "can say; refused. A NaN here is usually a division by zero.",
                          key.c_str(), static_cast<double>(v.x),
                          static_cast<double>(v.y));
}

} // namespace

// ---------------------------------------------------------------------------
// Shapes
// ---------------------------------------------------------------------------

Shape rect(Vector2 size) {
    Shape s;
    s.kind = ShapeKind::RECTANGLE;
    s.size = size;
    return s;
}

Shape circle(float radius) {
    Shape s;
    s.kind = ShapeKind::CIRCLE;
    s.radius = radius;
    return s;
}

// ---------------------------------------------------------------------------
// Handles
// ---------------------------------------------------------------------------

namespace detail {

Ref<Object> resolve(unsigned index, unsigned generation) {
    if (!pool.slots.holds({ index, generation })) return {};
    const std::unique_ptr<Object> &object = pool.slots.at(index);
    // A handle goes false the moment destroy() is called, not when the memory
    // is finally released at the end of the frame. Anything else would let
    // `if (target)` pass and then hand back an object that has already had its
    // _end() run and is not being updated or drawn.
    if (object == nullptr || !object->alive()) return {};
    return Ref<Object>(*object);
}

// One counter for every type_id<T>() in the program. An int, and it starts at
// 1, so a 0 in a record means "no type" without anyone having to say so.
int next_type_id() {
    static int last = 0;
    return ++last;
}

void report_empty_ref(int type) {
    RMP_REPORT_ONCE_KEYED(std::to_string(type).c_str(),
                          "OBJECT: an empty rmp::Ref was reached through * or -> -- a "
                          "get<B>() on an object with no B, or a Handle whose object is "
                          "gone. Nothing happened: it went to a stand-in. Ask first: "
                          "`if (auto b = object.get<B>())`, `if (handle)`.");
}

#if !RMP_PRODUCTION_BUILD
void FrameStamp::now() { _frame = pool.frame; }

bool FrameStamp::over() const { return _frame != 0 && _frame != pool.frame; }

void FrameStamp::say(int type) {
    RMP_REPORT_ONCE_KEYED(std::to_string(type).c_str(),
                          "OBJECT: an rmp::Ref was used after the frame get() handed it "
                          "out in: what it refers to may be gone by now. Keep the "
                          "object's handle() instead, and ask get() again each frame.");
}
#endif

void no_stand_in(int type) {
    report_empty_ref(type);
    TraceLog(LOG_ERROR,
             "OBJECT: and its type has no default constructor, so there is "
             "no stand-in to give: the program ends here.");
    std::abort();
}

} // namespace detail

// Storage is declared in object_internal.h, so that src/rmp/scene/collision.cpp can
// reach the same private half without Object having to befriend every internal
// function by name.
Ref<Scene> Storage::spawned_in(const Object &object) { return object.spawned_in(); }

Vector2 Storage::take_force(Object &object) { return object.take_force(); }

Vector2 Storage::previous_position(const Object &object) {
    return object.previous_position();
}

void Storage::remember_position(Object &object) { object.remember_position(); }

void Storage::notify_collision(Object &self, Object &other) {
    self.notify_collision(other);
}

void Storage::notify_click(Object &self) { self.notify_click(); }

void Storage::notify_drag(Object &self, Vector2 moved) { self.notify_drag(moved); }

bool Storage::has_pointer_callback(const Object &object) {
    return object.has_pointer_callback();
}

std::shared_ptr<void> Storage::drag_handler(const Object &object) {
    return RuleIdentity::of(object.drag_handler());
}

void Storage::drop_drag_handler(Object &object) { object.drop_drag_handler(); }

bool Storage::entered_bounds(const Object &object) { return object.entered_bounds(); }
void Storage::set_entered_bounds(Object &object, bool entered) {
    object.set_entered_bounds(entered);
}

bool &Storage::hit_wall(Object &object) { return object.hit_wall(); }
unsigned Storage::slot_index(const Object &object) { return object.slot_index(); }
std::optional<float> Storage::left_at(const Object &object) {
    return object.left_at() < 0 ? std::nullopt : std::optional<float>(object.left_at());
}
void Storage::set_left_at(Object &object, const std::optional<float> share) {
    RMP_INVARIANT(!share || (*share >= 0 && *share < 1),
                  "what leaves, leaves at a moment of the step");
    object.set_left_at(share.value_or(-1.0f));
}

void Storage::make_inert(Object &object) { object.make_inert(); }

int Storage::behavior_slot(const Object &object) { return object.behavior_slot(); }

void Storage::set_behavior_slot(Object &object, int slot) {
    object.set_behavior_slot(slot);
}

// ---------------------------------------------------------------------------
// Object's private half, which Storage above forwards to
// ---------------------------------------------------------------------------

void Object::attach(Scene &scene, unsigned index, unsigned generation, Vector2 at) {
    _scene = Ref<Scene>(scene);
    _index = index;
    _generation = generation;
    _alive = true;
    // Not {0,0}. The swept test reads the difference between this and the
    // current position, so a brand new object at (900, 400) would look like it
    // had crossed the whole world this frame -- and in a scene full of them,
    // every swept box would span from the origin and they would all "collide"
    // near it. Found by the differential test, which is the one place a wrong
    // answer of that shape cannot hide.
    _previous_position = at;
}

Vector2 Object::take_force() {
    const Vector2 force = _pending_force;
    _pending_force = Vector2{ 0, 0 };
    return force;
}

Vector2 Object::previous_position() const { return _previous_position; }

void Object::remember_position() { _previous_position = position; }

void Object::notify_collision(Object &other) { _collision_handler(*this, other); }

void Object::notify_click() { _click_handler(*this); }

void Object::notify_drag(Vector2 moved) { _drag_handler(*this, moved); }

bool Object::has_pointer_callback() const {
    return static_cast<bool>(_click_handler) || static_cast<bool>(_drag_handler);
}

int Object::behavior_slot() const { return _behavior_slot; }

void Object::set_behavior_slot(int slot) { _behavior_slot = slot; }

bool Object::entered_bounds() const { return _entered_bounds; }

void Object::set_entered_bounds(bool entered) { _entered_bounds = entered; }

void Object::make_inert() { _alive = false; }

// ---------------------------------------------------------------------------
// Object
// ---------------------------------------------------------------------------

void Object::apply_force(Vector2 force) {
    // Refused whole when it is not a number, or when what has built up this
    // frame stops being one: a NaN pushed into the accumulator came out as the
    // velocity at the end of the frame, and from there it was the position.
    const Vector2 total{ _pending_force.x + force.x, _pending_force.y + force.y };
    if (!finite(total)) {
        refuse_motion("apply_force", force);
        return;
    }
    _pending_force = total;
}

void Object::apply_impulse(Vector2 impulse) {
    const float m = mass > 0 ? mass : 1.0f;
    const Vector2 after{ velocity.x + impulse.x / m, velocity.y + impulse.y / m };
    // The same refusal, at once: an impulse IS the velocity it leaves.
    if (!finite(after)) {
        refuse_motion("apply_impulse", impulse);
        return;
    }
    velocity = after;
}

namespace {

// Where a sprite's picture of `w` by `h`, before its scale, lands: how big it is
// and how far from its corner the position is. A mirrored scale is still a size,
// and it turns the picture over the position: what was on the left of it is on
// the right. One answer for the drawing and for world_bounds(), or a sprite is in
// one place on the screen and in another, or in none, for whatever it runs into.
struct Picture {
    Vector2 size{};
    Vector2 origin{};
};

Picture picture_of(const Object &object, const float w, const float h) {
    const Vector2 at = object.sprite.origin;
    Picture picture{ .size = { w * std::fabs(object.scale.x),
                               h * std::fabs(object.scale.y) } };
    // `origin` is normalised, so this is where the picture actually lands.
    picture.origin = { (object.scale.x < 0 ? 1 - at.x : at.x) * picture.size.x,
                       (object.scale.y < 0 ? 1 - at.y : at.y) * picture.size.y };
    return picture;
}

bool has_source(const Sprite &sprite) {
    return sprite.source.width > 0 && sprite.source.height > 0;
}

// How big a sheet's picture is before the object's scale: what `size` says, or the
// part of it that `source` is, or a frame.
Vector2 sheet_size(const Sprite &sprite) {
    const SheetData &data = sprite.sheet.raw();
    const bool part = has_source(sprite);
    const Vector2 own{ part ? sprite.source.width : static_cast<float>(data.width),
                       part ? sprite.source.height : static_cast<float>(data.height) };
    return Vector2{ sprite.size.x > 0 ? sprite.size.x : own.x,
                    sprite.size.y > 0 ? sprite.size.y : own.y };
}

Rectangle box_of(const Object &object, const float w, const float h) {
    const Picture picture = picture_of(object, w, h);
    return Rectangle{ object.position.x - picture.origin.x,
                      object.position.y - picture.origin.y, picture.size.x,
                      picture.size.y };
}

} // namespace

Rectangle Object::world_bounds() const {
    // A sheet wins over a loose texture, the same way it does when drawing.
    if (sprite.sheet.valid()) {
        const Vector2 size = sheet_size(sprite);
        return box_of(*this, size.x, size.y);
    }
    // The sprite wins, the same way it wins when drawing.
    if (sprite.texture.valid()) {
        float w = sprite.size.x;
        float h = sprite.size.y;
        if (w <= 0 || h <= 0) {
            const Texture2D &tex = sprite.texture;
            w = sprite.source.width > 0 ? sprite.source.width
                                        : static_cast<float>(tex.width);
            h = sprite.source.height > 0 ? sprite.source.height
                                         : static_cast<float>(tex.height);
        }
        return box_of(*this, w, h);
    }
    switch (shape.kind) {
        case ShapeKind::RECTANGLE: {
            // A mirrored scale, or a negative size, is still a size -- the box
            // the drawing covers and the collider collides as. Signed, it was a
            // box of negative width, which Edge::CLAMP read backwards.
            const float w = std::fabs(shape.size.x * scale.x);
            const float h = std::fabs(shape.size.y * scale.y);
            return Rectangle{ position.x + shape.offset.x - w / 2,
                              position.y + shape.offset.y - h / 2, w, h };
        }
        case ShapeKind::CIRCLE: {
            // ONE axis for both, because a circle scaled unevenly would be an
            // ellipse and this layer has no ellipses. The box used to be the
            // ellipse's -- width from x and height from y -- so a coin squashed
            // for a squash-and-stretch effect drew one size, collided at a
            // second and reported a third, and Edge::CLAMP (which reads this)
            // stopped it short of the floor with nothing to explain why. And a
            // negative radius is a disc that size, as the collider's is: signed,
            // the box ran backwards and Edge::CLAMP read it the wrong way round.
            const float d = std::fabs(shape.radius) * 2 * circle_scale(scale);
            return Rectangle{ position.x + shape.offset.x - d / 2,
                              position.y + shape.offset.y - d / 2, d, d };
        }
        case ShapeKind::NONE:
        default:
            // A logic object with neither is a point, and a point is a
            // perfectly good thing to clamp or wrap.
            return Rectangle{ position.x, position.y, 0, 0 };
    }
}

Object::~Object() {
    // The object may never have been through destroy() -- a stack variable, a
    // member of a scene, a test's object. Its behaviors are heap-allocated and
    // the engine holds a record for it, and this is the last moment either can
    // be given back. After destroy() there is nothing left to do but let go of
    // what an _end added since.
    _alive = false; // what their _end adds now starts nothing
    objects::detail::free_behaviors(*this);
}

Scene &Object::scene() const {
    if (_scene) return *_scene;
    // A member, a local, a test's object: nothing spawned it. A reference has
    // to refer to something, and the scene on top is the nearest thing to
    // what was meant -- and with no app running, Scene::current() says so too.
    RMP_REPORT_ONCE("OBJECT: scene() on an object no scene spawned; answering "
                    "Scene::current(). Make it with spawn() to give it one.");
    return Scene::current();
}

void Object::destroy() {
    if (!_alive) return; // twice is harmless, and happens
    _alive = false;
    _end();
    // After the object's own _end, for the same reason a scene's objects go
    // after the scene's: the thing being torn down gets to speak first, while
    // everything it owns is still there.
    objects::detail::release_behaviors(*this);
    // Generation 0 is "points at nothing", so an object carrying it was never
    // spawned and owns no slot. Releasing _index anyway frees SLOT ZERO --
    // whoever the scene happens to have put there -- and the game goes on
    // holding a reference to memory that has been handed back. It is reachable
    // from anything holding a plain rmp::Object: a member, a local, a test.
    if (_generation == 0) return;
    objects::detail::mark_for_release(_index);
}

// ---------------------------------------------------------------------------
// Scene's half
// ---------------------------------------------------------------------------

Object &Scene::detail_spawn(std::unique_ptr<Object> owned, const ObjectOptions &options,
                            const bool hears) {
    Object *made = owned.get(); // non-owning; the slot below takes `owned`
    // Past a Spawner's max_alive, inside its on_spawn (issue #92), or into a
    // scene that is being torn down: inert. The caller gets an object to write
    // to; nothing is added, drawn or readied.
    bool inert = std::ranges::find(spawning.closing, Ref<const Scene>(*this)) !=
        spawning.closing.end();
    if (!inert && !spawning.budgets.empty() &&
        spawning.budgets.back().scene == Ref<Scene>(*this)) {
        int &left = spawning.budgets.back().left;
        inert = left == 0;
        if (left > 0) --left;
    }
    if (inert) {
        take_options(*made, options);
        Storage::make_inert(*made);
        spawning.inert.push_back(std::move(owned));
        return *spawning.inert.back();
    }
    const detail::SlotKey key = pool.slots.take();
    const unsigned index = key.index;
    RMP_INVARIANT(pool.slots.at(index) == nullptr, "a place that is taken was empty");
    pool.slots.at(index) = std::move(owned);

    made->attach(*this, index, key.generation, options.position);
    take_options(*made, options);

    indices_for_or_add(this).push_back(index);
    if (hears)
        std::ranges::find(pool.by_scene, this, &SceneObjects::scene)
            ->listeners.push_back(index);
    objects::detail::bump_world_version();
    made->_ready();
    RMP_INVARIANT(pool.slots.at(index).get() == made,
                  "what was spawned is in its place when its _ready() ends");
    // The object as the scene keeps it, read again: _ready() may have spawned
    // and moved the slots, never this object.
    return *pool.slots.at(index);
}

void Scene::destroy(Object &object) {
    // The scene is not needed to do the work -- object.destroy() is the whole
    // of it -- but it is needed to notice this, and clang-tidy asking why the
    // method was not static is what prompted writing it. Destroying another
    // scene's object through this one is a real mistake with a confusing
    // symptom: the object does go away, and the count that did not move is on
    // the scene the caller was looking at.
    if (Storage::spawned_in(object) != Ref<Scene>(*this)) {
        RMP_REPORT_ONCE("SCENE: destroy() was given an object that belongs to "
                        "another scene. Destroying it anyway; call object.destroy().");
    }
    object.destroy();
}

int Scene::object_count() const {
    const std::vector<unsigned> *indices = indices_for(this);
    if (indices == nullptr) return 0;
    int n = 0;
    for (const unsigned index : *indices)
        n += objects::detail::live_object(index) ? 1 : 0;
    return n;
}

// ---------------------------------------------------------------------------
// The frame
// ---------------------------------------------------------------------------

namespace objects::detail {

// The anonymous-namespace one, reachable from the camera. Qualified, so it
// finds the file-scope function and not this wrapper.
Rectangle view_rect() { return rmp::view_rect(); }

void set_test_screen(const float width, const float height) {
    // Anything that is not a size -- zero, negative, NaN, infinite -- is
    // "no test screen": the window again.
    const bool size =
        width > 0 && height > 0 && std::isfinite(width) && std::isfinite(height);
    test_screen.width = size ? width : 0;
    test_screen.height = size ? height : 0;
}

void mark_for_release(unsigned index) {
    RMP_INVARIANT(pool.slots.taken(index), "what is destroyed has a place to give back");
    pool.pending_free.push_back(index);
    bump_world_version();
}

unsigned world_version() { return pool.world_version; }

// WARNING: also ends the magnets' run (src/rmp/CLAUDE.md, "Collectible's magnets"):
// anything that moves the world must come through here.
void bump_world_version() {
    ++pool.world_version;
    pool.magnets.clear();
}

namespace {

// What an edge rule is measured against. Empty bounds mean the MAP when the
// scene has one and the camera's VIEW when it does not. That is the difference
// between a paddle in a one-screen game, which wants the window, and a player in
// a Tiled level, which wants the level -- and neither of them should have to say
// so. The view and not the window, because a camera that has moved to x = 5000
// makes "the window" a rectangle nothing on screen is inside.
Rectangle edge_area(const Object &object) {
    if (!empty_rect(object.bounds)) return object.bounds;
    const Ref<Scene> scene = Storage::spawned_in(object);
    if (!scene) return view_rect();
    if (scene->map.valid() && !empty_rect(scene->map.bounds()))
        return scene->map.bounds();
    return scene->camera.view();
}

bool wholly_outside(const Rectangle &box, const Rectangle &area) {
    return box.x + box.width < area.x || box.x > area.x + area.width ||
        box.y + box.height < area.y || box.y > area.y + area.height;
}

// The last share of this step at which a box that ends as `box`, having come
// from `back` away, was not wholly outside; nothing when it was all along.
std::optional<double> last_inside(const Rectangle &box, const Vector2 back,
                                  const Rectangle &area) {
    double in = 0;
    double out = 1;
    // One axis: where the near edge began, how far it went, and where it may be.
    const auto stays = [&in, &out](const double from, const double by,
                                   const double lowest, const double highest) {
        if (by == 0) return from >= lowest && from <= highest;
        const double one = (lowest - from) / by;
        const double other = (highest - from) / by;
        in = std::max(in, std::min(one, other));
        out = std::min(out, std::max(one, other));
        return in <= out;
    };
    const double right = static_cast<double>(area.x) + area.width;
    const double bottom = static_cast<double>(area.y) + area.height;
    if (!stays(static_cast<double>(box.x) + back.x, -back.x,
               static_cast<double>(area.x) - box.width, right)) {
        return std::nullopt;
    }
    if (!stays(static_cast<double>(box.y) + back.y, -back.y,
               static_cast<double>(area.y) - box.height, bottom)) {
        return std::nullopt;
    }
    return out;
}

// It has left its bounds, `share` of the step into it, having gone `travel`. What
// a fast one met on its way out it has still met: the collision pass tells it,
// and ends it (finish_leaving()). One that moved so little that the last pass saw
// it, or that nothing can meet, goes at once.
void leave(Object &object, const double share, const Vector2 travel) {
    const Rectangle box = object.world_collider();
    const float smaller = std::min(box.width, box.height);
    const bool fast = travel.x * travel.x + travel.y * travel.y > (smaller * smaller) / 4;
    if (!fast || !(smaller > 0) ||
        (object.collision_layer | object.collision_mask) == 0) {
        object.destroy();
        return;
    }
    // Less than the whole step, also as a float: that is what says it left.
    Storage::set_left_at(object,
                         std::min(static_cast<float>(share), std::nextafter(1.0f, 0.0f)));
}

// Only shots which actually cross a wall need a time of impact. Use the
// map's segment test so even a thin cell between two empty endpoints counts.
void stop_at_wall(Object &object, const Tilemap &map) {
    if (!object.enabled<behavior::Projectile>()) return;
    const Ref<behavior::Projectile> shot = object.get<behavior::Projectile>();
    if (!shot || !shot->destroy_on_wall) return;
    const Vector2 a = Storage::previous_position(object);
    const Vector2 b = object.position;
    if (!finite(a) || !finite(b) || (a.x == b.x && a.y == b.y)) return;
    const auto &data = *tilemap::detail::Access::data(map);
    const auto hit = tilemap::detail::first_wall(data, a, b);
    if (!hit && !map.solid_at(b)) return;
    if (object.world_collider().width <= 0 ||
        (object.collision_layer | object.collision_mask) == 0) {
        object.destroy();
        return;
    }
    Storage::hit_wall(object) = true;
    Storage::set_left_at(object,
                         std::min(hit.value_or(1.0f), std::nextafter(1.0f, 0.0f)));
}

// Returns whether the object was TELEPORTED -- moved somewhere it did not
// travel to. Only WRAP does that; CLAMP and BOUNCE shift it by the depth it had
// gone past the wall, which is a correction and not a jump. The caller uses it
// to re-mark the position, because the swept test reads the difference between
// where the object was and where it is, and a wrap is the width of the world.
bool apply_edges(Object &object, bool defer_wrap) {
    if (object.edges == Edge::NONE) return false;

    const Rectangle area = edge_area(object);
    const Rectangle box = object.world_bounds();
    // An object somewhere no float can say is nowhere, and has no edge to
    // reach -- at infinity, CLAMP's correction was inf - inf. And an area no
    // float can say is a mistake in the game: its edges are not where it
    // meant them, and a correction towards one is a jump to infinity.
    if (!finite_box(box)) return false;
    if (!finite_box(area)) {
        RMP_REPORT_ONCE("OBJECT: an edge rule's bounds (%g, %g, %g, %g) are not a box a "
                        "float can say; the rule does nothing.",
                        static_cast<double>(area.x), static_cast<double>(area.y),
                        static_cast<double>(area.width),
                        static_cast<double>(area.height));
        return false;
    }
    // Every correction below is a difference of two finite numbers, which can
    // still be past FLT_MAX: a box at -3e38 clamped into bounds at 3e38. Such
    // a correction is not made.
    const Vector2 was = object.position;
    const Vector2 was_moving = object.velocity;

    const float left = area.x;
    const float right = area.x + area.width;
    const float top = area.y;
    const float bottom = area.y + area.height;

    switch (object.edges) {
        case Edge::CLAMP: {
            if (box.x < left) object.position.x += left - box.x;
            if (box.x + box.width > right)
                object.position.x -= (box.x + box.width) - right;
            if (box.y < top) object.position.y += top - box.y;
            if (box.y + box.height > bottom)
                object.position.y -= (box.y + box.height) - bottom;
            break;
        }
        case Edge::BOUNCE: {
            // The velocity is only flipped when it points OUT of the world. An
            // object that starts overlapping the wall would otherwise flip
            // every frame and vibrate against it instead of leaving.
            if (box.x < left) {
                object.position.x += left - box.x;
                if (object.velocity.x < 0) object.velocity.x = -object.velocity.x;
            }
            if (box.x + box.width > right) {
                object.position.x -= (box.x + box.width) - right;
                if (object.velocity.x > 0) object.velocity.x = -object.velocity.x;
            }
            if (box.y < top) {
                object.position.y += top - box.y;
                if (object.velocity.y < 0) object.velocity.y = -object.velocity.y;
            }
            if (box.y + box.height > bottom) {
                object.position.y -= (box.y + box.height) - bottom;
                if (object.velocity.y > 0) object.velocity.y = -object.velocity.y;
            }
            break;
        }
        case Edge::WRAP: {
            // Resolve the outgoing segment before teleporting. A solid
            // contact may keep it inside, in which case it never wraps.
            if (defer_wrap && wholly_outside(box, area)) {
                const Vector2 before = Storage::previous_position(object);
                const Vector2 back{ before.x - object.position.x,
                                    before.y - object.position.y };
                if (const auto last = last_inside(box, back, area);
                    last && *last > 0 && object.world_collider().width > 0) {
                    Storage::set_left_at(
                        object,
                        std::min(static_cast<float>(*last), std::nextafter(1.0f, 0.0f)));
                    return false;
                }
            }
            bool wrapped = false;
            // Completely past a side, not merely touching it: an asteroid that
            // teleported the instant it grazed the edge would pop rather than
            // slide across.
            //
            // And it comes back JUST OUTSIDE the far edge, so it slides in the
            // way it slid out. Shifting by the width of the world instead put
            // it back INSIDE -- an object that left the left edge reappeared
            // some way in from the right, which reads as a jump. The test for
            // both axes is what said so.
            if (box.x + box.width < left) {
                object.position.x += right - box.x;
                wrapped = true;
            } else if (box.x > right) {
                object.position.x += left - (box.x + box.width);
                wrapped = true;
            }
            if (box.y + box.height < top) {
                object.position.y += bottom - box.y;
                wrapped = true;
            } else if (box.y > bottom) {
                object.position.y += top - (box.y + box.height);
                wrapped = true;
            }
            if (!finite(object.position)) {
                object.position = was;
                return false;
            }
            return wrapped;
        }
        case Edge::DESTROY: {
            // Completely outside, again for a concrete reason: a bullet fired
            // from a muzzle on the edge of the screen would die at birth if
            // touching the boundary were enough. And only after it has been
            // INSIDE once: a runner spawns its obstacles ahead of the camera,
            // outside the view, and every one of them used to die on its first
            // frame -- DESTROY means "it left", and nothing can leave a place
            // it has not been.
            //
            // The whole way of this step counts, and not where it began and
            // ended: a bullet spawned inside and outside again by the time the
            // edges are checked has been inside, and so has one that crossed
            // the whole field between two frames -- looked at from its ends
            // alone, it had never been in, and flew on for ever.
            const Vector2 before = Storage::previous_position(object);
            const Vector2 back{ before.x - object.position.x,
                                before.y - object.position.y };
            const std::optional<double> last = last_inside(box, back, area);
            if (last) Storage::set_entered_bounds(object, true);
            if (wholly_outside(box, area) && Storage::entered_bounds(object))
                leave(object, last.value_or(0), back);
            break;
        }
        case Edge::NONE:
        default:
            break;
    }
    if (!finite(object.position)) {
        object.position = was;
        object.velocity = was_moving;
    }
    return false;
}

// ---- THE MAP IS SOLID -------------------------------------------------------
//
// A solid object that moves is stopped by the map's solid cells. Not in the
// collision pass with the objects, and the reason is the classic one: pushing
// a box out of each overlapping cell along its shortest way out makes a player
// running along a floor of tiles catch on the seam between two of them, where
// the shortest way out of the next tile is sideways. So here, during the
// move, EACH AXIS ON ITS OWN, x and then y: running is tested only against
// walls and falling only against floors, and a seam is never a wall.
//
// Fast objects move in steps no longer than half the smallest cell or half
// the object, so a fall faster than a tile per frame lands on the floor
// instead of passing through it. The step that would end inside a solid cell
// is bisected down to the contact, and the velocity along that axis becomes
// zero: the landing, or the head on the ceiling.

bool in_map(const Tilemap &map, const Object &object) {
    return map.solid_in(object.world_collider());
}

// An object that is ALREADY inside a solid cell -- spawned in a wall, or
// pushed into the floor by another object in the collision pass -- is moved
// out the shortest way among the four, up to a cell plus its own size. Left
// there, every axis would be blocked from its first step and it would be
// stuck for good. Up wins a tie, which is the right answer for the commonest
// case: something pushed into the floor.
void push_out(Object &object, const Tilemap &map, float cell) {
    const Rectangle box = object.world_collider();
    const std::optional<tilemap::detail::WayOut> way = tilemap::detail::way_out(
        *tilemap::detail::Access::data(map), box, cell + std::max(box.width, box.height));
    if (!way) return;
    const Vector2 start = object.position;
    const auto put = [&](const double distance) {
        object.position = Vector2{ static_cast<float>(start.x + way->x * distance),
                                   static_cast<float>(start.y + way->y * distance) };
        return !in_map(map, object);
    };
    if (!tilemap::detail::go_out(*way, cell, put)) put(0);
}

void move_through_map(Object &object, const Tilemap &map, Vector2 step) {
    const float cell = tilemap::detail::smallest_cell(tilemap::detail::Access::data(map));
    const Rectangle box = object.world_collider();
    if (cell <= 0 || box.width <= 0 || box.height <= 0) {
        object.position.x += step.x;
        object.position.y += step.y;
        return;
    }
    if (in_map(map, object)) push_out(object, map, cell);
    if (in_map(map, object)) {
        // BURIED: no way out within a cell plus its own size, in any of the
        // four directions. It stays where it is and stops. Letting it move
        // freely instead was letting gravity take it down through every solid
        // row of the map -- and a body visibly stuck in a wall is a level bug
        // somebody can see, where one that fell out of the world is a mystery.
        object.velocity = Vector2{};
        return;
    }
    const float limit = std::max(1.0f, std::min({ cell, box.width, box.height }) / 2);

    for (int axis = 0; axis < 2; ++axis) {
        const float travel = axis == 0 ? step.x : step.y;
        if (travel == 0 || !std::isfinite(travel)) continue;
        float &coordinate = axis == 0 ? object.position.x : object.position.y;
        if (rmp::tilemap::detail::move_axis(coordinate, travel, limit,
                                            [&] { return in_map(map, object); })) {
            float &speed = axis == 0 ? object.velocity.x : object.velocity.y;
            speed = 0;
        }
    }
}

// collision_layer is directly writable. Reuse candidates only across consecutive
// plain pickups with no game code between them. Any new callback on that path
// must end the run BEFORE entering the callback. Reports can call a game sink,
// so nearest_offset also verifies the report count before reading a group.
// CRITICAL: what counts as plain decides who may reuse a list of collectors.
// A subclass, edges, `solid` or any second behavior run code of their own, so
// they are not plain. Widen this only with a test that the reuse stays right.
bool plain_magnet([[maybe_unused]] const Object &object) {
#ifdef __cpp_rtti
    return typeid(object) == typeid(Object) && object.edges == Edge::NONE &&
        !object.solid && only_magnet(object);
#else
    return false;
#endif
}

struct MagnetScope {
    MagnetScope() = default;
    MagnetScope(const MagnetScope &) = delete;
    MagnetScope &operator=(const MagnetScope &) = delete;
    MagnetScope(MagnetScope &&) = delete;
    MagnetScope &operator=(MagnetScope &&) = delete;
    ~MagnetScope() {
        pool.magnets.clear();
        pool.magnets.requested = false;
    }
};

// The order a scene is drawn in, back to front: by layer, and by creation in one.
void sort_by_layer(std::vector<Object *> &list) {
    // Stable, so that objects on the same layer keep creation order. That is
    // the documented tie-break and it is the one that makes a scene look the
    // same twice.
    //
    // WARNING -- OPTIMISED, see src/rmp/CLAUDE.md ("The draw order"): the list
    // is built in creation order, so when no layer is out of order it already
    // IS what the stable sort would give, and the sort is skipped. That holds
    // only while `by_layer` is the sort's one comparison and the list is built
    // in creation order: a second key, or another order of building, has to
    // take the check out too. "the draw order is the stable sort by layer"
    // (scene_test.cpp) holds it.
    const auto by_layer = [](const Object *a, const Object *b) {
        return a->layer < b->layer;
    };
    if (!std::ranges::is_sorted(list, by_layer)) std::ranges::stable_sort(list, by_layer);
}

} // namespace

bool has_listeners(const Scene &scene) {
    const auto entry = std::ranges::find(pool.by_scene, &scene, &SceneObjects::scene);
    return entry != pool.by_scene.end() && !entry->listeners.empty();
}

void input(const Scene &scene, const rmp::input::detail::Delivery &turn) {
    const auto entry = std::ranges::find(pool.by_scene, &scene, &SceneObjects::scene);
    if (entry == pool.by_scene.end() || entry->listeners.empty()) return;
    // A list of its own, because _input() is the game's code and may spawn. The
    // objects stay where they are until collect(), at the end of the frame.
    pool.hearing.clear();
    for (const unsigned index : entry->listeners) {
        RMP_INVARIANT(object_at(index), "who listens is there until the frame ends");
        pool.hearing.push_back(pool.slots.at(index).get());
    }
    sort_by_layer(pool.hearing);
    // The one drawn last is in front of the others. Turned round, and not walked with
    // std::views::reverse, which Visual Studio 2019's C++20 leaves out.
    std::ranges::reverse(pool.hearing);
    for (const auto &object : pool.hearing) {
        if (object->alive()) object->_input(turn.event());
        if (turn.consumed()) return;
    }
}

void update(const Scene &scene, float delta) {
    const std::vector<unsigned> *start = indices_for(&scene);
    if (start == nullptr) return;

    // Everything in this pass is about to move, so whatever the collision grid
    // was built from is out of date before the first object runs.
    bump_world_version();

    const MagnetScope scope;
    // A snapshot of the size, so an object spawned during this pass gets its
    // _ready() now and its first _update() next frame.
    const std::size_t count = start->size();
    for (std::size_t i = 0; i < count; ++i) {
        // Looked up again every iteration, and this is not caution for its own
        // sake: _update() is the user's code, it may spawn, and a spawn can
        // grow BOTH vectors underneath -- the list of scenes and the list of
        // indices. A reference taken before the loop is a dangling one by the
        // time the loop uses it.
        const std::vector<unsigned> *indices = indices_for(&scene);
        if (indices == nullptr || i >= indices->size()) break;
        const unsigned index = (*indices)[i];

        const Ref<Object> found = object_at(index);
        if (!found) continue;
        Object *object = &*found;
        RMP_INVARIANT(Storage::slot_index(*object) == index,
                      "an object is in the place it says it is in");
        RMP_INVARIANT(spawned_by(*object, scene), "a scene lists its own objects");
        // Left its bounds, and no collision pass has come since.
        if (Storage::left_at(*object)) finish_leaving(*object);
        if (!object->alive()) continue;

        // Behaviors first, then the object's own _update: the framework's
        // code runs and then yours, so yours has the last word on what the
        // frame leaves behind.
        // CRITICAL (src/rmp/CLAUDE.md, "Collectible's magnets"): nothing but
        // the framework's own code may run from here to the next object's
        // behaviors while a run is open.
        MagnetRun &run = pool.magnets;
        if (run.requested) {
            if (plain_magnet(*object)) {
                run.current = Ref<const Object>(*object);
            } else {
                run.clear();
            }
        }
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): an
        // object with no behavior record has no behavior to walk.
        if (Storage::behavior_slot(*object) >= 0) update_behaviors(*object, delta);
        run.current = {};
        if (!object->alive()) continue;

        object->_update(delta);
        if (!object->alive()) continue; // it may have destroyed itself

        // AFTER _update and before the integration, which is the only place it
        // can go. The user's code is entitled to teleport an object by writing
        // position, and a teleport is not a sweep -- a game that moves
        // something across the map must not collide with everything on the line
        // between. Marking before _update swept the teleport too, and the test
        // named "a teleport is not a sweep" is what said so.
        Storage::remember_position(*object);

        // A frame with no time in it is not integrated AT ALL, and the reason
        // is the accumulator rather than the arithmetic: multiplying by zero
        // changes nothing, but TAKING the force empties it, so a push applied
        // before the first frame is silently spent on a frame that could not
        // use it. The frame time raylib reports is 0 on frame one, which is
        // exactly where an apply_force from _ready lands -- and that is why
        // Pong's and Breakout's ball each sat still. A negative delta is the same
        // refusal for the same money: running the integrator backwards is never
        // what a caller meant.
        if (delta > 0) {
            // Gravity and apply_force land in the same accumulator, so an
            // object with gravity_scale = 1 that you push upwards does what it
            // would do in the world. There is no separate path for gravity.
            const float m = object->mass > 0 ? object->mass : 1.0f;
            const Vector2 force = Storage::take_force(*object);
            Vector2 acceleration{ force.x / m, force.y / m };
            acceleration.x += scene.gravity.x * object->gravity_scale;
            acceleration.y += scene.gravity.y * object->gravity_scale;

            const Vector2 moving{ object->velocity.x + acceleration.x * delta,
                                  object->velocity.y + acceleration.y * delta };
            const Vector2 step{ moving.x * delta, moving.y * delta };
            const Vector2 to{ object->position.x + step.x, object->position.y + step.y };
            if (!finite(moving) || !finite(to)) {
                // A speed, a gravity or a mass that carries it past what a float
                // holds -- or a NaN in any of them. It stops where it is: a NaN
                // velocity kept is a NaN position next frame, and that spreads
                // to whatever it touches.
                refuse_motion("a frame's velocity", moving);
                object->velocity = Vector2{};
            } else {
                object->velocity = moving;
                // Solid and free to move: the map stops it (see
                // move_through_map). Anything else -- a coin, a trigger, a
                // bullet, a platform the game moves by hand -- goes where its
                // velocity says.
                if (object->solid && !object->immovable && scene.map.valid()) {
                    move_through_map(*object, scene.map, step);
                } else {
                    object->position = to;
                }
            }
        }

        // A wrap moves the object by the width of the world, and the swept test
        // reads the distance travelled: without re-marking, an asteroid coming
        // back on the far side is tested against the SEGMENT across the whole
        // level and collides with everything on it. Same argument as the
        // teleport above, one step later in the frame.
        if (scene.map.valid() && Storage::behavior_slot(*object) >= 0)
            stop_at_wall(*object, scene.map);
        if (!object->alive()) continue;
        const auto wall = Storage::left_at(*object);
        if (apply_edges(*object,
                        object->edges == Edge::WRAP && scene_indices(scene).size() > 1))
            Storage::remember_position(*object);
        if (wall && *wall < Storage::left_at(*object).value_or(1.0f))
            Storage::set_left_at(*object, wall);
        if (!object->alive() || Storage::left_at(*object)) continue; // Edge::DESTROY

        // The animation clock, once, after the movement. Here and not in the
        // draw pass, because a scene that is updated but not drawn -- one
        // underneath a pause menu with updates_below on -- still has time
        // passing in it, and an animation that froze there would jump when the
        // menu closed.
        rmp::animation::detail::advance(object->sprite, delta);

        // After everything that moves it: this is where a behavior that
        // corrects the final position gets to run. See _late_update in
        // include/rmp/object.h for why it has to be here and not above.
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): as above.
        if (Storage::behavior_slot(*object) >= 0) late_update_behaviors(*object, delta);
    }
}

void finish_leaving(Object &object) {
    Storage::set_left_at(object, std::nullopt);
    if (!object.alive()) return;
    if (Storage::hit_wall(object)) {
        Storage::hit_wall(object) = false;
        object.destroy();
        return;
    }
    if (object.edges == Edge::WRAP && apply_edges(object, false))
        Storage::remember_position(object);
    if (object.edges != Edge::DESTROY) return;
    if (wholly_outside(object.world_bounds(), edge_area(object))) object.destroy();
}

std::span<const unsigned> scene_indices(const Scene &scene) {
    const std::vector<unsigned> *indices = indices_for(&scene);
    if (indices == nullptr) return {};
    return *indices;
}

Ref<Object> live_object(const unsigned index) { return alive_at(index); }

namespace {

// Only for internal readers that cannot spawn or destroy objects during the walk.
template <class Visit> void visit_live(std::span<const unsigned> indices, Visit visit) {
#if defined(RMP_TEST_SCENE_WALKS)
    ++pool.scene_walks;
#endif
    for (const unsigned index : indices) {
        if (const Ref<Object> object = alive_at(index)) visit(*object);
    }
}

} // namespace

#if defined(RMP_TEST_SCENE_WALKS)
std::size_t scene_walks_for_tests() { return pool.scene_walks; }
#endif

// WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Collectible's magnets"): reads a
// reused list when the run allows it. A new field the magnet should weigh
// (a mask, a distance rule) has to be read on BOTH paths, or the reused one
// answers by the old rule.
std::optional<Vector2> nearest_offset(const Scene &scene, const Object &self,
                                      unsigned layers, float reach) {
    if (layers == 0) return {};
    std::optional<Vector2> result;
    float best = reach;
    const auto consider = [&](const Object &other) {
        if (&other == &self) return;
        const Vector2 offset{ other.position.x - self.position.x,
                              other.position.y - self.position.y };
        const float distance = std::sqrt(offset.x * offset.x + offset.y * offset.y);
        if (distance <= best) {
            best = distance;
            result = offset;
        }
    };

    MagnetRun &run = pool.magnets;
    run.requested = true;
    RMP_INVARIANT(run.used <= run.groups.size(),
                  "a run has as many masks as it has room for");
    Ref<Collectors> fill;
    if (run.can_reuse(self)) {
        std::size_t i = 0;
        while (i < run.used && run.groups[i].mask != layers) ++i;
        if (i < run.used) {
            const Collectors &group = run.groups[i];
            if (group.count <= group.members.size()) {
                for (std::size_t j = 0; j < group.count; ++j) {
                    RMP_INVARIANT(group.members[j]->alive() &&
                                      (group.members[j]->collision_layer & layers) != 0,
                                  "no game code ran since the run found its collectors");
                    consider(*group.members[j]);
                }
                return result;
            }
        } else if (run.used < run.groups.size()) {
            Collectors &group = run.groups[run.used];
            ++run.used;
            group.mask = layers;
            group.count = 0;
            fill = Ref<Collectors>(group);
        }
    }

    // Keep the common fallback loop free of bookkeeping for dense groups.
    if (!fill) {
        visit_live(scene_indices(scene), [&](const Object &other) {
            if ((other.collision_layer & layers) != 0) consider(other);
        });
        return result;
    }

    visit_live(scene_indices(scene), [&](const Object &other) {
        if ((other.collision_layer & layers) == 0) return;
        if (fill) {
            if (fill->count < fill->members.size()) {
                fill->members[fill->count] = Ref<const Object>(other);
                ++fill->count;
            } else {
                ++fill->count; // Mark this mask as too dense for this run.
                fill = {};
            }
        }
        consider(other);
    });
    return result;
}

std::vector<Object *> live_objects(const Scene &scene) {
    // By value and not through the shared scratch, because a raycast can be
    // issued from inside a _collision that is itself walking one of these, and
    // the inner call would otherwise pull the list out from under the outer.
    std::vector<Object *> out;
    const auto indices = scene_indices(scene);
    out.reserve(indices.size());
    visit_live(indices, [&](Object &object) { out.push_back(&object); });
    return out;
}

const std::vector<Object *> &draw_order(const Scene &scene) {
    pool.draw_order.clear();
    const std::vector<unsigned> *indices = indices_for(&scene);
    if (indices == nullptr) return pool.draw_order;

    for (const unsigned index : *indices) {
        const Ref<Object> found = alive_at(index);
        if (!found) continue;
        Object *object = &*found;
        if (object->visible) pool.draw_order.push_back(object);
    }

    sort_by_layer(pool.draw_order);
    return pool.draw_order;
}

void draw(const Scene &scene) {
    // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "The draw order"): the list is
    // TAKEN out of the scratch for the pass and handed back after, where it
    // used to be copied -- every object's pointer, allocated and freed each
    // frame. _draw() is the user's code, and anything that reaches draw_order()
    // from inside one fills a scratch that is no longer this list; the
    // scratch is the empty vector swapped in, and gets its own allocation.
    draw_order(scene);
    std::vector<Object *> order;
    order.swap(pool.draw_order);
    for (Object *object : order) {
        if (!object->alive()) continue; // an earlier _draw() may have killed it
        draw_one(*object);
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): an object
        // with no behavior record has no behavior to draw.
        if (Storage::behavior_slot(*object) >= 0) draw_behaviors(*object);
        // One of them may have destroyed it, and it stops drawing there and then.
        if (object->alive()) object->_draw();
    }
    // The capacity back to the scratch, for the next frame.
    order.clear();
    pool.draw_order.swap(order);
}

// The rectangle the sprite is showing right now: the explicit `source` when there is
// one, the sheet's current frame when there is a sheet, and the whole texture
// otherwise. One place, because the draw pass, world_bounds and rmp::ui::Picture have
// to agree, or a portrait in the HUD is not who is in the world.
Rectangle sprite_source(const Sprite &sprite) {
    if (has_source(sprite)) return sprite.source;
    if (sprite.sheet.valid()) {
        const SheetData &data = sprite.sheet.raw();
        if (data.frame_count() > 0) {
            const int index = sprite.ours.frame < 0
                ? 0
                : (sprite.ours.frame >= data.frame_count() ? data.frame_count() - 1
                                                           : sprite.ours.frame);
            return data.frame(index).source;
        }
    }
    if (sprite.texture.valid()) {
        const Texture2D &tex = sprite.texture;
        return Rectangle{ 0, 0, static_cast<float>(tex.width),
                          static_cast<float>(tex.height) };
    }
    return Rectangle{};
}

void draw_one(const Object &object) {
    // Turned over by its flip or by its scale; by both, it is the way it was.
    const bool mirrored_x = object.flip_x != (object.scale.x < 0);
    const bool mirrored_y = object.flip_y != (object.scale.y < 0);
    if (object.sprite.sheet.valid()) {
        const SheetData &data = object.sprite.sheet.raw();
        Rectangle source = sprite_source(object.sprite);
        if (mirrored_x) source.width = -source.width;
        if (mirrored_y) source.height = -source.height;

        const Vector2 size = sheet_size(object.sprite);
        const Picture picture = picture_of(object, size.x, size.y);
        const Rectangle dest{ object.position.x, object.position.y, picture.size.x,
                              picture.size.y };
        DrawTexturePro(data.texture, source, dest, picture.origin, object.rotation,
                       object.sprite.tint);
        return;
    }
    if (object.sprite.texture.valid()) {
        const Texture2D &tex = object.sprite.texture;
        Rectangle source = object.sprite.source;
        if (source.width <= 0 || source.height <= 0) {
            source = Rectangle{ 0, 0, static_cast<float>(tex.width),
                                static_cast<float>(tex.height) };
        }
        // Flipping is a negative source rectangle, which is raylib's own
        // convention and costs nothing.
        if (mirrored_x) source.width = -source.width;
        if (mirrored_y) source.height = -source.height;

        float w = object.sprite.size.x;
        float h = object.sprite.size.y;
        if (w <= 0 || h <= 0) {
            w = source.width < 0 ? -source.width : source.width;
            h = source.height < 0 ? -source.height : source.height;
        }
        const Picture picture = picture_of(object, w, h);
        const Rectangle dest{ object.position.x, object.position.y, picture.size.x,
                              picture.size.y };
        DrawTexturePro(tex, source, dest, picture.origin, object.rotation,
                       object.sprite.tint);
        return;
    }

    switch (object.shape.kind) {
        case ShapeKind::RECTANGLE: {
            // A size, whatever its sign, as it is for the collider: handed to
            // raylib with one, a quad is wound the other way round and culled.
            const float w = std::fabs(object.shape.size.x * object.scale.x);
            const float h = std::fabs(object.shape.size.y * object.scale.y);
            const Rectangle dest{ object.position.x + object.shape.offset.x,
                                  object.position.y + object.shape.offset.y, w, h };
            // The origin is half the size because position is the centre.
            const Vector2 origin{ w / 2, h / 2 };
            if (object.shape.filled) {
                DrawRectanglePro(dest, origin, object.rotation, object.shape.color);
            } else {
                DrawRectangleLinesEx(
                    Rectangle{ dest.x - origin.x, dest.y - origin.y, w, h },
                    object.shape.thickness, object.shape.color);
            }
            break;
        }
        case ShapeKind::CIRCLE: {
            const Vector2 centre{ object.position.x + object.shape.offset.x,
                                  object.position.y + object.shape.offset.y };
            // The same one axis world_bounds() and the collider use.
            const float r = std::fabs(object.shape.radius) * circle_scale(object.scale);
            if (object.shape.filled) {
                DrawCircleV(centre, r, object.shape.color);
            } else {
                DrawCircleLinesV(centre, r, object.shape.color);
            }
            break;
        }
        case ShapeKind::NONE:
        default:
            break;
    }
}

void begin_spawn_budget(Scene &scene, int left) {
    spawning.budgets.push_back({ Ref<Scene>(scene), left });
}

void end_spawn_budget() {
    if (!spawning.budgets.empty()) spawning.budgets.pop_back();
}

namespace {

// RMP_COVERAGE_OFF(an invariant's: off where the tests are measured)
// Every place a scene lists is taken, and as many listen as there are. Each object is in
// one list, once, so the lists together are no longer than the pool. An invariant's.
[[maybe_unused]] bool lists_are_right() {
    std::size_t listed = 0;
    const auto there = [](const unsigned index) { return pool.slots.taken(index); };
    for (const SceneObjects &entry : pool.by_scene) {
        if (!std::ranges::all_of(entry.indices, there)) return false;
        if (!std::ranges::all_of(entry.listeners, there)) return false;
        if (entry.listeners.size() > entry.indices.size()) return false;
        listed += entry.indices.size();
    }
    return listed <= pool.slots.size();
}
// RMP_COVERAGE_ON

} // namespace

void collect() {
    if (++pool.frame == 0) pool.frame = 1; // 0 is no frame: see FrameStamp
    // The inert ones go with the frame they were handed out in, and what was
    // taken off an object with the frame it was taken off in.
    free_inert();
    free_taken_off();
    if (pool.pending_free.empty()) return;
    // By index: a destructor is the game's code, and may destroy another object.
    pool.freed.clear();
    for (std::size_t i = 0; i < pool.pending_free.size(); ++i) {
        const unsigned index = pool.pending_free[i];
        if (!pool.slots.taken(index)) continue;
        pool.freed.push_back(index);
        // Out of its slot first, which that same code may move. No handle to it
        // finds it from here, whether or not anything ever takes the slot again.
        pool.slots.drop(index).reset();
    }
    pool.pending_free.clear();

    // Take the freed indices out of their scene's list. Done once per frame
    // rather than per destruction, because a wave of bullets dying together is
    // the normal case and one pass is cheaper than fifty erases.
    for (SceneObjects &entry : pool.by_scene) {
        const auto freed = [](unsigned index) { return !pool.slots.taken(index); };
        std::erase_if(entry.indices, freed);
        std::erase_if(entry.listeners, freed);
    }
    // And only now to be used again: an object a destructor spawned into one of
    // them would have been in its scene's list twice.
    RMP_INVARIANT(lists_are_right(),
                  "a scene lists nobody who is gone, and nobody twice");
    for (const unsigned index : pool.freed) pool.slots.give_back(index);
    bump_world_version();
}

void release_scene(Scene &scene) {
    const std::vector<unsigned> *found = indices_for(&scene);
    if (found == nullptr) return;
    // A copy, because _end() is entitled to touch other objects and anything
    // it does can reach back into this list.
    const std::vector<unsigned> indices = *found;
    // Until it is gone from the lists below: the loot an enemy drops as it dies
    // was added to them after the copy above, survived the scene it was in, and
    // held a reference to it.
    spawning.closing.emplace_back(scene);
    for (const unsigned index : indices) {
        if (const Ref<Object> object = live_object(index)) object->destroy();
    }
    collect();
    const auto gone =
        std::ranges::remove_if(pool.by_scene, [&scene](const SceneObjects &entry) {
            return entry.scene == &scene;
        });
    pool.by_scene.erase(gone.begin(), gone.end());
    RMP_INVARIANT(indices_for(&scene) == nullptr, "a scene that closed has no objects");
    RMP_INVARIANT(!spawning.closing.empty() &&
                      spawning.closing.back() == Ref<const Scene>(scene),
                  "scenes close one inside another");
    spawning.closing.pop_back();
    free_inert(); // what a destructor spawned on the way
    bump_world_version();
}

void reset_for_tests() {
    set_test_screen(0, 0);
    free_inert();
    free_taken_off();
    spawning.budgets.clear();
    spawning.closing.clear();
    pool.by_scene.clear();
    pool.pending_free.clear();
    pool.draw_order.clear();
    pool.hearing.clear();
    pool.slots.clear();
    bump_world_version();
}

int live_count() {
    int n = 0;
    for (unsigned i = 0; i < pool.slots.size(); ++i) n += live_object(i) ? 1 : 0;
    return n;
}

int slot_count() { return static_cast<int>(pool.slots.size()); }

int held_count() {
    std::size_t held = 0;
    for (const SceneObjects &entry : pool.by_scene) held += entry.indices.size();
    return static_cast<int>(held);
}

void set_generation_for_tests(unsigned index, unsigned generation) {
    pool.slots.set_generation(index, generation);
}

} // namespace objects::detail

} // namespace rmp
