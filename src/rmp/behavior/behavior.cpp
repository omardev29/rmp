// ---------------------------------------------------------------------------
// The behavior engine: storage, ordering, and the four optional hooks.
//
// The model is in the comment above Object::add in include/rmp/object.h, and
// the whole of it is: a behavior is any struct with
// `void _update(rmp::Object &, float)`. No base class, no virtuals, no
// registration. What lives here is the bookkeeping that makes that possible.
//
// WHERE THE DATA LIVES, and why it is not inside the object.
//
// next_architecture/05-behaviors.md says a behavior that is trivially copyable
// and fits in 64 bytes should live inside the object with no allocation. It is
// not built that way, and the reason is the shape of the objects rather than a
// shortcut: most objects in a 2D game have NO behaviors at all -- bullets,
// coins, particles, pickups, tiles, the walls of a level -- so a fixed arena in
// rmp::Object would make the common object bigger to save a malloc for the
// uncommon one. Behaviors are added in _ready and not per frame, so the
// allocation happens once per object that has one.
//
// What the architecture was really protecting is the CONTRACT, and that is
// kept exactly: add<B>() returns B&, get<B>() an rmp::Ref, and both stay valid
// for as long as the behavior is attached -- the data is heap-allocated and
// never moves, so growing the slot list cannot invalidate a reference the way
// an inline arena in a vector would. If a real game ever measures a reason, the
// inline path goes in behind that unchanged API and nothing above this file
// notices, which is the same argument object.cpp makes about per-type pools.
// ---------------------------------------------------------------------------

#include <rmp/behavior.h>
#include <rmp/object.h>
#include <rmp/scene.h>

#include "../internal.h"
#include "../scene/object_internal.h"
#include "behavior_internal.h"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace rmp {

std::shared_ptr<void> RuleIdentity::of(const Callback<Object &, Vector2> &callback) {
    return callback.identity();
}

std::shared_ptr<void> RuleIdentity::of(const Condition<Object &> &condition) {
    return condition.test().identity();
}

namespace {

struct Attached {
    int type = 0; // detail::type_id<B>()
    std::shared_ptr<void> data; // owns the behavior; its deleter is B's
    const detail::BehaviorOps *ops = nullptr;
    // Removed while the list was being walked. The entry stays where it is
    // until the walk is over -- see detach() for why erasing there cost the
    // next behavior its frame -- and is taken out by compact() afterwards.
    bool dead = false;
    // Paused by Object::enable<B>(false): kept, and handed no hooks but _end.
    bool paused = false;
    // In the place of another of its type, whose _end is running: it has had no
    // _ready yet, so it has no _end to be told of either.
    bool arriving = false;
    // Added to an object that was gone already. It is there to be written to and
    // looked up, by whoever added it, and is told nothing.
    bool inert = false;
};

// =============================================================================
// CRITICAL -- OPTIMISED CODE, READ src/rmp/CLAUDE.md ("Behavior walks") BEFORE
// CHANGING Owner, attach(), detach(), compact(), end_walk() OR ANY *_behaviors()
// WALK BELOW.
//
// `hooks` lets a walk that would call nothing not happen at all: an Orbit has no
// _collision, so the 110 000 touching pairs a frame of a dense scene walked
// both objects' lists for no call. THE INVARIANT: `hooks` holds AT LEAST every
// hook of every attached behavior that is not dead. More is only slower; LESS IS
// A HOOK SILENTLY NEVER CALLED. So it is only ever ORed into (attach()) or
// recomputed from the list (rehook()), never cleared bit by bit, and pausing a
// behavior leaves it alone. "a behavior's hooks are always in its object's
// mask" (behavior_test.cpp) and the property of the same name hold it after any
// sequence of attach, detach, pause and walk, from inside the hooks too.
//
// `dirty` says a walk left a dead entry behind. compact() runs only then; dead
// entries exist only between a detach() inside a walk and that walk's end.
// =============================================================================
struct Owner {
    Object *object = nullptr; // null when the record is free
    std::vector<Attached> list;
    int walking = 0; // how many passes are inside this list right now
    unsigned hooks = 0; // a superset of the hooks of the list's live behaviors
    bool dirty = false; // a dead entry waits for compact()
};

// One record per object that has ever had a behavior, found by the index the
// object carries. It used to be a vector keyed by the object's ADDRESS, scanned
// linearly, and both halves of that were wrong:
//
//   the SCAN made every lookup O(owners), and there is one per behavior per
//   pass -- so a frame cost O(objects * behaviors * owners) and 2 000 objects
//   with one behavior each took 17 ms, a whole frame, in the engine alone;
//
//   the ADDRESS made a record outlive its object. Nothing released one from
//   ~Object, so the next object the allocator put at that address inherited a
//   dead object's behaviors, state and all.
//
// A deque and not a vector because the records must not move: a pass holds a
// pointer to one across the user's _update, which is entitled to add a behavior
// to another object. Free records are recycled through owner_pool.free_slots.
// Behind a function rather than at file scope because a std::deque allocates in
// its constructor: an exception during static initialisation is one nobody can
// catch, and clang-tidy says so. Built on first use, which is when the first
// behavior is added.
std::deque<Owner> &owners() {
    static std::deque<Owner> table;
    return table;
}
// The records owners() has given back, to be handed out again. The dot at every
// use says "file state".
struct {
    std::vector<int> free_slots;
    // What was taken off an object this frame. The memory goes with the frame, as
    // an object's does (free_taken_off()): whoever took it off may have been
    // called by it -- a Health whose on_damage destroys what was hit still has a
    // line to run after that.
    std::vector<std::shared_ptr<void>> taken_off;
} owner_pool;

// Who has lost a Hitbox while a pass tells its contacts: in the first half of one,
// or in one before it.
struct {
    bool telling = false;
    // Slots cannot be recycled during a pass. No references survive
    // callbacks, and each victim checks its own shot in constant time.
    std::vector<unsigned char> had_hitbox;
} contacts;

// A behavior is going from its object.
void note_gone(const Object &object, const int type) {
    if (!contacts.telling || type != detail::type_id<behavior::Hitbox>()) return;
    const std::size_t slot = Storage::slot_index(object);
    if (slot >= contacts.had_hitbox.size()) contacts.had_hitbox.resize(slot + 1);
    contacts.had_hitbox[slot] = 1;
}

Owner *owner_of(const Object *object) {
    if (object == nullptr) return nullptr;
    const int slot = Storage::behavior_slot(*object);
    if (slot < 0) return nullptr;
    RMP_INVARIANT(static_cast<std::size_t>(slot) < owners().size(),
                  "an object's record is one of the records");
    Owner &found = owners()[static_cast<std::size_t>(slot)];
    RMP_INVARIANT(found.object == object, "a record is of the object that names it");
    RMP_INVARIANT(found.walking > 0 || !found.dirty,
                  "what died in a walk is gone when the walk is");
    return &found;
}

Owner &owner_for(Object *object) {
    if (Owner *found = owner_of(object)) return *found;

    int slot = 0;
    if (!owner_pool.free_slots.empty()) {
        slot = owner_pool.free_slots.back();
        owner_pool.free_slots.pop_back();
    } else {
        slot = static_cast<int>(owners().size());
        owners().emplace_back();
    }

    Owner &owner = owners()[static_cast<std::size_t>(slot)];
    owner.object = object;
    owner.list.clear();
    owner.walking = 0;
    owner.hooks = 0;
    owner.dirty = false;
    Storage::set_behavior_slot(*object, slot);
    return owner;
}

// The hook bits of Owner::hooks.
constexpr unsigned HOOK_UPDATE = 1U << 0;
constexpr unsigned HOOK_LATE_UPDATE = 1U << 1;
constexpr unsigned HOOK_DRAW = 1U << 2;
constexpr unsigned HOOK_COLLISION = 1U << 3;

unsigned hooks_of(const detail::BehaviorOps &ops) {
    return (ops.update != nullptr ? HOOK_UPDATE : 0U) |
        (ops.late_update != nullptr ? HOOK_LATE_UPDATE : 0U) |
        (ops.draw != nullptr ? HOOK_DRAW : 0U) |
        (ops.collision != nullptr ? HOOK_COLLISION : 0U);
}

// CRITICAL: the one place `hooks` may lose a bit -- recomputed from every entry
// that is not dead, after the list itself changed.
unsigned hooks_in(const Owner &owner) {
    unsigned hooks = 0;
    for (const Attached &a : owner.list) {
        if (!a.dead) hooks |= hooks_of(*a.ops);
    }
    return hooks;
}
void rehook(Owner &owner) { owner.hooks = hooks_in(owner); }

// Take out what detach() marked. Only ever called with no pass inside the list.
void compact(Owner &owner) {
    const auto gone =
        std::ranges::remove_if(owner.list, [](const Attached &a) { return a.dead; });
    owner.list.erase(gone.begin(), gone.end());
    owner.dirty = false;
    rehook(owner);
}

// The end of one pass over an object's behaviors. The owner is looked up again
// rather than remembered, because the pass may have destroyed the object -- and
// then the record is free, possibly already somebody else's, and the one thing
// that must not happen is decrementing a counter in it.
void end_walk(const Object &object) {
    Owner *owner = owner_of(&object);
    if (owner == nullptr) return;
    if (owner->walking > 0) --owner->walking;
    // WARNING: only when a walk left a dead entry behind (`dirty`). Anything
    // else that marks an entry dead must set `dirty` too, or it stays forever --
    // and Collectible's magnets, which read the list's size (only_magnet()),
    // quietly stop reusing their candidates.
    if (owner->walking == 0 && owner->dirty) compact(*owner);
}

} // namespace

namespace {

// Where the live behavior of a type is in an object's list, or its size.
std::size_t place_of(const Owner &owner, const int type) {
    const auto at = std::ranges::find_if(
        owner.list, [type](const Attached &a) { return a.type == type && !a.dead; });
    return static_cast<std::size_t>(at - owner.list.begin());
}

// One entry out of the list, for the caller to tell and to let go of.
Attached take_out(Owner &owner, const std::size_t i) {
    Attached taken = std::move(owner.list[i]);
    // MARKED and not erased while a pass is inside the list. Erasing from
    // the middle shifts every later entry down by one and the walk's i++
    // then steps over one of them -- so a behavior that removes itself from
    // its own _update, which is what a one-shot intro or a state-machine
    // step IS, silently cost its neighbour a frame.
    //
    // CRITICAL: a dead entry sets `dirty`, so the walk's end compacts it; an
    // erased one recomputes `hooks`. `hooks` is not cleared while marked: a
    // superset is right, and the walk in progress may still be on its way.
    if (owner.walking > 0) {
        owner.list[i].dead = true;
        owner.list[i].type = 0;
        owner.list[i].data.reset();
        owner.dirty = true;
    } else {
        owner.list.erase(owner.list.begin() + static_cast<std::ptrdiff_t>(i));
        rehook(owner);
    }
    return taken;
}

// A behavior that was taken out hears it, and is kept until the frame is over.
void say_goodbye(Object &object, Attached &gone) {
    note_gone(object, gone.type);
    if (!gone.inert && gone.ops->end != nullptr) gone.ops->end(gone.data.get(), object);
    owner_pool.taken_off.push_back(std::move(gone.data));
}

} // namespace

namespace detail {

void *attach(Object &self, int type, const BehaviorOps &ops, std::shared_ptr<void> data) {
    // Adding the same behavior twice replaces it rather than stacking two,
    // because two of the same is never what anybody means and the second
    // get<B>() could only return one of them anyway.
    //
    // The new one takes the place BEFORE the old one's _end runs. That is the
    // user's code, and may add the same type again: with the place still empty
    // it did, and both of them ran from then on while get<B>() saw one and
    // remove<B>() left the other. What it adds now gives way to the one that is
    // arriving, and is handed that one.
    Owner &owner = owner_for(&self);
    const std::size_t held = place_of(owner, type);
    if (held < owner.list.size() && owner.list[held].arriving)
        return owner.list[held].data.get();
    std::optional<Attached> old;
    if (held < owner.list.size()) old = take_out(owner, held);

    void *const raw = data.get();
    std::shared_ptr<void> kept = data; // whatever the code below does to the object
    // An object that is gone starts nothing: see Attached::inert.
    const bool inert = !self.alive();
    owner.list.push_back(Attached{ .type = type,
                                   .data = std::move(data),
                                   .ops = &ops,
                                   .arriving = true,
                                   .inert = inert });
    // CRITICAL: before ready() -- its code may start a walk of this object.
    owner.hooks |= hooks_of(ops);
    if (old) say_goodbye(self, *old);

    // Looked up again: that was the user's code, and it may have destroyed the
    // object, and the new one with the rest.
    if (const int slot = Storage::behavior_slot(self); slot >= 0) {
        std::vector<Attached> &list = owners()[static_cast<std::size_t>(slot)].list;
        const auto mine = std::ranges::find(list, kept, &Attached::data);
        if (mine != list.end()) {
            mine->arriving = false;
            if (!inert && ops.ready != nullptr) ops.ready(raw, self);
        }
    }
    // Nobody else has it any more. The caller has a reference coming all the same,
    // and it is good for the frame.
    if (kept.use_count() == 1) owner_pool.taken_off.push_back(std::move(kept));
    return raw;
}

// One that is arriving is not there yet, for these three and for detach(): the
// _end of the one it replaces finds itself gone, as it does when it is removed.
void *find_behavior(const Object &self, int type) {
    const Owner *owner = owner_of(&self);
    if (owner == nullptr) return nullptr;
    for (const Attached &a : owner->list) {
        if (a.type == type && !a.dead && !a.arriving) return a.data.get();
    }
    return nullptr;
}

bool set_enabled(const Object &self, int type, bool on) {
    const int slot = Storage::behavior_slot(self);
    if (slot < 0) return false;
    for (Attached &a : owners()[static_cast<std::size_t>(slot)].list) {
        if (a.type == type && !a.dead && !a.arriving) {
            a.paused = !on;
            return true;
        }
    }
    return false;
}

bool is_enabled(const Object &self, int type) {
    const int slot = Storage::behavior_slot(self);
    if (slot < 0) return false;
    for (const Attached &a : owners()[static_cast<std::size_t>(slot)].list) {
        if (a.type == type && !a.dead && !a.arriving) return !a.paused;
    }
    return false;
}

void detach(Object &self, int type) {
    Owner *owner = owner_of(&self);
    if (owner == nullptr) return;
    const std::size_t at = place_of(*owner, type);
    if (at >= owner->list.size() || owner->list[at].arriving) return;
    // Out of the list BEFORE _end runs: the user's code is entitled to
    // remove the same behavior again from in there, and finding it gone is
    // better than freeing it twice.
    Attached a = take_out(*owner, at);
    say_goodbye(self, a);
}

} // namespace detail

namespace objects::detail {

// WARNING -- part of the magnets' reuse (src/rmp/CLAUDE.md, "Collectible's
// magnets"): it reads the list's SIZE, so a dead entry left uncompacted (see
// Owner::dirty) makes every pickup take the full scan.
bool only_magnet(const Object &object) {
    const int slot = Storage::behavior_slot(object);
    if (slot < 0) return false;
    const auto &list = owners()[static_cast<std::size_t>(slot)].list;
    if (list.size() != 1) return false;
    const Attached &a = list.front();
    // Referencing ops_for here would link the collision hook and audio into
    // every game, even one that never attaches a Collectible.
    if (a.dead || a.paused || a.type != rmp::detail::type_id<behavior::Collectible>())
        return false;
    const auto &coin = *static_cast<const behavior::Collectible *>(a.data.get());
    return !coin.collected() && coin.magnet > 0;
}

void update_behaviors(Object &object, float delta) {
    Owner *owner = owner_of(&object);
    if (owner == nullptr) return;
    // WARNING: no behavior here has this hook, so the walk would call nothing.
    // Right only while Owner::hooks keeps its invariant (see Owner).
    if ((owner->hooks & HOOK_UPDATE) == 0) {
        RMP_INVARIANT((hooks_in(*owner) & HOOK_UPDATE) == 0,
                      "a walk that is skipped has no hook to call");
        return;
    }
    const int slot = Storage::behavior_slot(object);

    // A snapshot of the count, so a behavior added from inside an _update gets
    // its _ready now and its first _update next frame. Adding to the list being
    // walked is the classic way to invalidate an iterator, and deferring it is
    // cheaper than explaining when what happens.
    const std::size_t count = owner->list.size();
    ++owner->walking;
    for (std::size_t i = 0; i < count; ++i) {
        // Looked up again every iteration: _update is the user's code, it can
        // add or remove behaviors and it can spawn objects, and any of those
        // moves the vectors underneath.
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): the record
        // this walk started with while the object still names the same slot --
        // owners() is a deque, which never moves a record -- and a lookup only
        // when the slot changed (the object released, its record recycled).
        // Making owners() a container that moves its elements breaks this.
        Owner *live = Storage::behavior_slot(object) == slot ? owner : owner_of(&object);
        if (live == nullptr || i >= live->list.size()) break;
        const Attached a = live->list[i];
        if (a.dead || a.paused || a.inert) continue;
        if (a.ops->update != nullptr) a.ops->update(a.data.get(), object, delta);
        if (!object.alive()) break;
    }
    end_walk(object);
}

void late_update_behaviors(Object &object, float delta) {
    Owner *owner = owner_of(&object);
    if (owner == nullptr) return;
    // WARNING: no behavior here has this hook, so the walk would call nothing.
    // Right only while Owner::hooks keeps its invariant (see Owner).
    if ((owner->hooks & HOOK_LATE_UPDATE) == 0) {
        RMP_INVARIANT((hooks_in(*owner) & HOOK_LATE_UPDATE) == 0,
                      "a walk that is skipped has no hook to call");
        return;
    }
    const int slot = Storage::behavior_slot(object);
    const std::size_t count = owner->list.size();
    ++owner->walking;
    for (std::size_t i = 0; i < count; ++i) {
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): the record
        // this walk started with while the object still names the same slot --
        // owners() is a deque, which never moves a record -- and a lookup only
        // when the slot changed (the object released, its record recycled).
        // Making owners() a container that moves its elements breaks this.
        Owner *live = Storage::behavior_slot(object) == slot ? owner : owner_of(&object);
        if (live == nullptr || i >= live->list.size()) break;
        const Attached a = live->list[i];
        if (a.dead || a.paused || a.inert) continue;
        if (a.ops->late_update != nullptr)
            a.ops->late_update(a.data.get(), object, delta);
        if (!object.alive()) break;
    }
    end_walk(object);
}

void draw_behaviors(Object &object) {
    Owner *owner = owner_of(&object);
    if (owner == nullptr) return;
    // WARNING: no behavior here has this hook, so the walk would call nothing.
    // Right only while Owner::hooks keeps its invariant (see Owner).
    if ((owner->hooks & HOOK_DRAW) == 0) {
        RMP_INVARIANT((hooks_in(*owner) & HOOK_DRAW) == 0,
                      "a walk that is skipped has no hook to call");
        return;
    }
    const int slot = Storage::behavior_slot(object);
    const std::size_t count = owner->list.size();
    ++owner->walking;
    for (std::size_t i = 0; i < count; ++i) {
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): the record
        // this walk started with while the object still names the same slot --
        // owners() is a deque, which never moves a record -- and a lookup only
        // when the slot changed (the object released, its record recycled).
        // Making owners() a container that moves its elements breaks this.
        Owner *live = Storage::behavior_slot(object) == slot ? owner : owner_of(&object);
        if (live == nullptr || i >= live->list.size()) break;
        const Attached a = live->list[i];
        if (a.dead || a.paused || a.inert) continue;
        if (a.ops->draw != nullptr) a.ops->draw(a.data.get(), object);
        if (!object.alive()) break;
    }
    end_walk(object);
}

void collide_behaviors(Object &object, Object &other) {
    Owner *owner = owner_of(&object);
    if (owner == nullptr) return;
    // WARNING: no behavior here has this hook, so the walk would call nothing.
    // Right only while Owner::hooks keeps its invariant (see Owner).
    if ((owner->hooks & HOOK_COLLISION) == 0) {
        RMP_INVARIANT((hooks_in(*owner) & HOOK_COLLISION) == 0,
                      "a walk that is skipped has no hook to call");
        return;
    }
    const int slot = Storage::behavior_slot(object);
    const std::size_t count = owner->list.size();
    ++owner->walking;
    for (std::size_t i = 0; i < count; ++i) {
        // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Behavior walks"): the record
        // this walk started with while the object still names the same slot --
        // owners() is a deque, which never moves a record -- and a lookup only
        // when the slot changed (the object released, its record recycled).
        // Making owners() a container that moves its elements breaks this.
        Owner *live = Storage::behavior_slot(object) == slot ? owner : owner_of(&object);
        if (live == nullptr || i >= live->list.size()) break;
        const Attached a = live->list[i];
        if (a.dead || a.paused || a.inert) continue;
        if (a.ops->collision != nullptr) a.ops->collision(a.data.get(), object, other);
        // Both sides saw this contact. A projectile can already be gone
        // when this walk starts, but its storage lasts through the pass.
        if (!object.alive()) break;
    }
    end_walk(object);
}

namespace {

// Every behavior off an object that is going, each told so. The caller has the
// memory.
std::vector<Attached> take_all(Object &object) {
    const int slot = Storage::behavior_slot(object);
    if (slot < 0) return {};
    Owner &owner = owners()[static_cast<std::size_t>(slot)];

    // The object lets go of the record FIRST, so anything the _end callbacks do
    // -- including asking this object for a behavior, or destroying it again --
    // finds nothing attached rather than a list being emptied underneath.
    Storage::set_behavior_slot(object, -1);
    std::vector<Attached> taken = std::move(owner.list);
    owner.list.clear();
    owner.object = nullptr;
    owner.walking = 0;
    owner.hooks = 0;
    owner.dirty = false;
    owner_pool.free_slots.push_back(slot);

    for (const Attached &a : taken) {
        if (a.dead) continue; // detach() already told it
        note_gone(object, a.type);
        if (a.arriving || a.inert) continue; // never told it was there
        if (a.ops->end != nullptr) a.ops->end(a.data.get(), object);
    }
    return taken;
}

} // namespace

void release_behaviors(Object &object) {
    for (Attached &a : take_all(object)) {
        if (a.data != nullptr) owner_pool.taken_off.push_back(std::move(a.data));
    }
}

void free_behaviors(Object &object) {
    take_all(object);
    // Again: an _end may have added one, which is inert and has no _end to run.
    take_all(object);
}

void free_taken_off() {
    // Out of the list first: what a behavior holds may be the game's, destructor
    // and all, and that one may take another off.
    static_cast<void>(
        std::exchange(owner_pool.taken_off, std::vector<std::shared_ptr<void>>()));
}

void begin_contacts() { contacts.telling = true; }

void end_contacts() {
    contacts.telling = false;
    contacts.had_hitbox.clear();
}

bool came_with_hitbox(const Object &object) {
    const std::size_t slot = Storage::slot_index(object);
    return object.has<behavior::Hitbox>() ||
        (slot < contacts.had_hitbox.size() && contacts.had_hitbox[slot] != 0);
}

unsigned hook_mask_for_tests(const Object &object) {
    const int slot = Storage::behavior_slot(object);
    return slot < 0 ? 0U : owners()[static_cast<std::size_t>(slot)].hooks;
}

unsigned live_hooks_for_tests(const Object &object) {
    const int slot = Storage::behavior_slot(object);
    if (slot < 0) return 0U;
    unsigned hooks = 0;
    for (const Attached &a : owners()[static_cast<std::size_t>(slot)].list) {
        if (!a.dead) hooks |= hooks_of(*a.ops);
    }
    return hooks;
}

int behavior_count(const Object &object) {
    const Owner *owner = owner_of(&object);
    if (owner == nullptr) return 0;
    int n = 0;
    for (const Attached &a : owner->list) {
        if (!a.dead) ++n;
    }
    return n;
}

void reset_behaviors_for_tests() {
    // Whole objects are torn down by reset_for_tests(), which calls
    // release_behaviors for each, and ~Object does it for everything else. This
    // is the belt: it frees whatever is still attached and, crucially, tells
    // each object its record is gone -- a live object left pointing at a record
    // that has been recycled would reach somebody else's behaviors.
    for (Owner &owner : owners()) {
        if (owner.object != nullptr) Storage::set_behavior_slot(*owner.object, -1);
        owner.list.clear(); // and the behaviors with it
        owner.object = nullptr;
        owner.walking = 0;
        owner.hooks = 0;
        owner.dirty = false;
    }
    owners().clear();
    owner_pool.free_slots.clear();
    end_contacts();
    free_taken_off();
}

} // namespace objects::detail

} // namespace rmp
