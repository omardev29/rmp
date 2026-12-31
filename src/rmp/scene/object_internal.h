#pragma once
// ---------------------------------------------------------------------------
// Private to src/rmp/. The object storage as the scene drives it.
//
// The public surface is include/rmp/object.h. Everything here is the half the
// user never calls: run the objects of one scene, draw them, release what the
// frame destroyed, tear a scene's objects down.
//
// tests/object_test.cpp includes this directly, which is what lets the whole
// life cycle be tested without a window -- update(), collect() and the handle
// arithmetic touch nothing but memory. draw() is the only one that would touch
// the GPU, and the test drives everything except it.
// ---------------------------------------------------------------------------

#include <cmath>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <raylib.h> // Vector2

#include <rmp/config.h>

namespace rmp {

class Object;
class Scene;
struct Sprite;
namespace input::detail {
class Delivery;
} // namespace input::detail
struct RayQuery;
struct RayHit;
template <class T> class Ref;

// The one key into Object's private half, and the reason it is a struct rather
// than friend declarations naming each function: the public header would
// otherwise have to declare every internal entry point just to have a name to
// befriend, which puts the whole of src/rmp/ in front of anyone who includes
// rmp/object.h. One friend, declared here, defined in object.cpp.
struct Storage {
    // The scene that spawned it, or empty -- what Object::scene() answers
    // without saying anything about an object no scene spawned.
    static Ref<Scene> spawned_in(const Object &object);
    static Vector2 take_force(Object &object);
    static Vector2 previous_position(const Object &object);
    static void remember_position(Object &object);
    static void notify_collision(Object &self, Object &other);
    static void notify_click(Object &self);
    static void notify_drag(Object &self, Vector2 moved);
    static bool has_pointer_callback(const Object &object);
    // Which on_drag it has, for as long as it has it; and to have none.
    static std::shared_ptr<void> drag_handler(const Object &object);
    static void drop_drag_handler(Object &object);

    // The behavior engine's index into its own records, kept in the object so
    // that every lookup is one subscript instead of a scan. src/rmp/behavior/behavior.cpp
    // is the only caller of either.
    static int behavior_slot(const Object &object);
    static void set_behavior_slot(Object &object, int slot);

    // Has the object been inside its bounds at least once? Edge::DESTROY only
    // fires afterwards, so something spawned ahead of the camera -- an
    // obstacle in a runner -- lives to enter the view instead of dying at birth.
    static bool entered_bounds(const Object &object);
    static void set_entered_bounds(Object &object, bool entered);

    // A projectile hitting a wall or an object leaving the world is still
    // present up to left_at. finish_leaving resolves its destruction or wrap.
    static bool &hit_wall(Object &object RMP_LIFETIMEBOUND);
    static unsigned slot_index(const Object &object);
    static std::optional<float> left_at(const Object &object);
    static void set_left_at(Object &object, std::optional<float> share);
    static void make_inert(Object &object);
};

// THE one scale a circle has, in the one place all three readers can see it.
// A circle scaled unevenly would be an ellipse and this layer has no ellipses,
// so the larger axis wins -- and it has to win in world_bounds(), in the
// collider and in the drawing alike, or a coin with scale {1, 1.5} draws one
// size, collides at a second and reports a third. It took the larger of the two
// rather than x so that the picture never pokes out of the box that clamps it.
// A scale that is not two numbers is no scale at all, whichever of the two it is:
// compared, a NaN in x lost to y and was a circle all the same.
inline float circle_scale(Vector2 scale) {
    if (!std::isfinite(scale.x) || !std::isfinite(scale.y))
        return std::numeric_limits<float>::quiet_NaN();
    const float x = scale.x < 0 ? -scale.x : scale.x;
    const float y = scale.y < 0 ? -scale.y : scale.y;
    return x > y ? x : y;
}

} // namespace rmp

namespace rmp::objects::detail {

// One scene's objects: each _update(delta), then the integration of velocity
// (gravity and any accumulated force), then the edge rules. In that order,
// because the edges have to see where the object actually ended up.
// The window, or the design size before there is one. What an empty
// `bounds` used to mean on its own; the camera's view is built from it, and
// so is rmp::app::detail::world_viewport(), the stretch in numbers.
Rectangle view_rect();

// For tests: the screen view_rect() answers with instead of the window -- a
// 1600x900 desktop, or a phone held upright -- with no window at all, so the
// camera's arithmetic under every [window] stretch can be pinned. A width or a
// height that is not a positive, finite number puts the window (or the design
// size) back, and so does reset_for_tests().
void set_test_screen(float width, float height);

void update(const Scene &scene, float delta);

// The end of an object that left its bounds in this step: destroyed, unless it is
// back inside them -- a wall held it, or a _collision() put it there.
void finish_leaving(Object &object);

// Around telling a pass's contacts, so that whoever came to them with a Hitbox
// still had one once it is gone: a bullet that dies of its own hit.
void begin_contacts();
void end_contacts();
// Whether `object` has a Hitbox, or had one when the pass began to tell.
bool came_with_hitbox(const Object &object);

// One press, release or turn of the wheel, to the objects of the scene that
// have an _input() of their own: the one drawn last first, until one consumes
// it. An object spawned from inside hears the next one.
void input(const Scene &scene, const rmp::input::detail::Delivery &turn);
// Is there one? A scene with an object that listens is being played.
bool has_listeners(const Scene &scene);

#if defined(RMP_TEST_SCENE_WALKS)
std::size_t scene_walks_for_tests();
#endif

// One scene's objects, by layer and then by creation order. Calls the sprite or
// shape first and the object's own _draw() after, so an override adds to what
// is already there instead of replacing it.
void draw(const Scene &scene);

// The draw pass minus the drawing: which objects take part, in which order.
// Split out so the ordering can be tested without a GL context -- raylib's
// DrawRectanglePro() reaches into a render batch that InitWindow() creates, and
// calling it before there is one is a segfault, not a failed assertion. This is
// the same seam rmp::ui has for the same reason.
const std::vector<Object *> &draw_order(const Scene &scene);

// What one object looks like. Split out of draw() so a scene that wants to
// place a single object by hand can, and so the draw pass reads as a loop.
void draw_one(const Object &object);

// The part of its texture or of its sheet a sprite shows now.
Rectangle sprite_source(const Sprite &sprite);

// Every live object of one scene, in creation order. By value, because the
// caller may destroy objects while walking it and a raycast can be issued from
// inside a _collision that is itself walking one.
std::vector<Object *> live_objects(const Scene &scene);

// The same list read in place, for a reader that runs none of the game's code
// while it walks -- nothing spawned, destroyed or called back, which is what
// would move it: the scene's slots in creation order, and the live object in
// one (empty when the slot is free or its object destroyed). The collision
// index is built this way (collision.cpp, index_for()).
std::span<const unsigned> scene_indices(const Scene &scene);
Ref<Object> live_object(unsigned index);

// Centre to centre, including objects without colliders. Later objects win ties.
std::optional<Vector2> nearest_offset(const Scene &scene, const Object &self,
                                      unsigned layers, float reach);

// The disc an object collides as, where it is now, or nothing for one that
// collides as a box: what a box around it says of a disc is not so at its corners.
struct Disc {
    Vector2 centre{};
    float radius = 0;
};
std::optional<Disc> disc_of(const Object &object);

// The collision pass: build the grid, find the pairs, separate the solid ones,
// then tell both sides. Runs after the integration, because it has to see where
// the objects actually ended up.
void collide(const Scene &scene);

// The pointer, once a frame and before any scene has its turn: what it came down
// on, of the scenes it reaches, front to back. The scenes are UPDATED back to
// front, and one that asked for itself answered for the object of another: the
// one below cleared what the menu over it held, or dragged it as well.
void aim_pointer(std::span<const Ref<const Scene>> reached);
// Then on_click and on_drag, in the turn of the scene the object is in. Runs
// before the objects' _update, so a press is acted on in the frame it happened.
void pointer(const Scene &scene);

// Whether the press that is down now landed on `object`: what holds it, until the
// button comes up, another press begins or something else takes the pointer.
bool pointer_holds(const Object &object);
// ...and lets go of it, with the button still down: nothing more is told of this
// press to anybody.
void let_pointer_go(const Object &object);

// Whether something solid holds `object` up: under any part of its feet, and no
// more than `reach` below them. Solid for it, by the same rule the collision pass
// goes by: either one's mask meets the other's layer. The map's cells apart.
bool held_up(const Object &object, float reach);

// Whether `other` is what keeps `object` from getting to `where`: solid, standing
// on it, and touching the object.
bool keeps_off(const Object &other, const Object &object, Vector2 where);
// The same of anything in the object's scene.
bool kept_from(const Object &object, Vector2 where);

// The pointer capture is global and outlives a scene, so a test that presses
// and never releases would leak into the next one.
void reset_pointer_for_tests();
// As a press that landed on it, for a test that hands over the drags itself.
void hold_pointer_for_tests(const Object &object);

// The touching pairs detect() found, with the grid or with the O(n^2) loop it
// is an optimisation of, in the order the pass found them.
//
// This exists for one test and it is the most valuable one in the file: with a
// thousand random objects, the grid and the brute-force loop have to produce
// EXACTLY the same set. A broad phase that quietly drops a pair is a bug that
// shows up as "sometimes the bullet goes through" a month later, and no
// hand-written case would ever find it.
std::vector<std::pair<Object *, Object *>> touching_pairs_for_tests(const Scene &scene,
                                                                    bool use_grid);

// How many pairs the broad phase gathered -- and sorted -- in one pass over the
// scene: never more than every pair there is, however the objects share cells.
// The order candidate_pairs() hands its pairs over in (collision.cpp's
// order_pairs()), on a list a test makes: it must be std::ranges::sort's.
std::vector<std::pair<int, int>>
order_pairs_for_tests(const std::vector<std::pair<int, int>> &pairs, int objects);
std::size_t candidates_for_tests(const Scene &scene);

// The hits a ray finds, nearest first, walking the grid -- which is what
// Scene::raycast_all() does -- or testing every object the index holds: the
// raycast's own differential, as touching_pairs_for_tests is the pass's. The
// narrow phase is the same code either way, so the two answers are equal to
// the bit, and a cell the walk skipped is the only way they can differ.
int raycast_for_tests(const Scene &scene, const RayQuery &query, bool use_grid,
                      std::span<RayHit> out);

// ---------------------------------------------------------------------------
// Behaviors. The engine is src/rmp/behavior/behavior.cpp; these are the four points the
// rest of the framework drives it from.
// ---------------------------------------------------------------------------

// In the order they were added, and BEFORE the object's own _update, so that
// the user's code always has the last word over the framework's. That is the
// order people expect and the one that does not need explaining.
void update_behaviors(Object &object, float delta);

// True only for a single active, uncollected magnetic Collectible.
bool only_magnet(const Object &object);

// After the integration and the edge rules, for a behavior whose job is to
// correct where the object ended up rather than to decide where it goes.
void late_update_behaviors(Object &object, float delta);
void draw_behaviors(Object &object);
void collide_behaviors(Object &object, Object &other);

// What a behavior counts by the collision pass -- an Area's contacts -- is
// published the moment a scene's pass ends, so that the next frame starts
// with it: Scene::_update() runs before every object, and read the pass
// before last (issue #89). collide() hands the hook every live object of the
// scene once its pass is over. Empty until a behavior that counts by the pass
// sets it, so a game with none pays nothing for it.
using PassEnded = void (*)(Object &);
void on_pass_ended(PassEnded hook);

// A Spawner's budget while its on_spawn runs (issue #92):
// `left` more objects `scene` may spawn. Past it, Scene::spawn() hands back
// an inert object -- never added, drawn or updated, its _ready() never run,
// alive() false, freed with the frame -- that the callback can still write
// to. A negative `left` is no limit. end_spawn_budget() puts back the one
// before, so a budget opened inside another's call closes on it.
void begin_spawn_budget(Scene &scene, int left);
void end_spawn_budget();

// Each _end, when the object is destroyed. The memory goes with the frame
// (free_taken_off()), as the object's does.
void release_behaviors(Object &object);
// The same for an object whose own memory is going now, and theirs with it.
void free_behaviors(Object &object);
// Lets go of every behavior removed, replaced or released since the last time.
void free_taken_off();

// For tests: how many are attached, and a reset for behaviors whose object was
// a plain stack variable -- which is how a behavior is meant to be tested,
// since it needs no scene and no window.
int behavior_count(const Object &object);
// The hook bits an object's record holds, and the bits its live behaviors
// really have: the first must always contain the second (behavior.cpp, Owner).
unsigned hook_mask_for_tests(const Object &object);
unsigned live_hooks_for_tests(const Object &object);
void reset_behaviors_for_tests();

// A number that changes whenever the framework knows the world may have moved:
// a spawn, a destroy, the collect, a scene released, and once at the top of
// every update pass and every collision pass. src/rmp/scene/collision.cpp caches the
// broad-phase grid against it, which is what makes a raycast cheap -- the grid
// the ray walks is THE grid, built once and shared, exactly as rmp/object.h
// says it is. Anything that moves an object without going through one of those
// points is invisible to it, which is why the bump list is the frame's spine
// and not a set of clever hooks.
unsigned world_version();
void bump_world_version();

// Release everything destroy() marked during the frame. Runs after
// EndDrawing(), with the scene transitions, so nothing is freed while it is on
// the stack of the call that asked for it.
void collect();

// Called by Object::destroy(). Records the slot; the memory goes in collect().
void mark_for_release(unsigned index);

// Destroy every object of a scene that is leaving, running each _end(). Called
// from the scene stack's own teardown, while the window is still open, because
// an object can hold an rmp::Texture and its destructor has to find its slot in
// the resource table still there.
void release_scene(Scene &scene);

// --- the test seam ---------------------------------------------------------
// Global storage means one test leaks into the next unless something resets it,
// and a test suite whose result depends on its own order is worse than no test
// suite. tests/object_test.cpp calls this between cases.
void reset_for_tests();

// Live objects across every scene, and how many slots the storage has ever
// needed. The second one is how the reuse tests prove a slot was reused rather
// than assuming it: if the count did not grow, the new object took the old
// one's place.
int live_count();
int slot_count();
// The objects the scenes hold, in one sum of each scene's list -- the frame
// record's count, a frame at a time, which live_count()'s walk of every slot
// would cost. Destroyed ones not yet freed are still held: freeing is the
// frame's last step.
int held_count();

// Put a slot's generation counter where a test needs it. The only way to reach
// the wrap-around at 2^32 without running for a month: a test pokes the counter
// to the value before the wrap and spawns.
void set_generation_for_tests(unsigned index, unsigned generation);

} // namespace rmp::objects::detail
