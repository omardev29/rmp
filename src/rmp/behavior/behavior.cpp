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

#include "../scene/object_internal.h"

#include <algorithm>
#include <cstddef>
#include <deque>
#include <memory>
#include <vector>

namespace rmp {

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
} owner_pool;

Owner *owner_of(const Object *object) {
    if (object == nullptr) return nullptr;
    const int slot = Storage::behavior_slot(*object);
    if (slot < 0) return nullptr;
    return &owners()[static_cast<std::size_t>(slot)];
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
void rehook(Owner &owner) {
    unsigned hooks = 0;
    for (const Attached &a : owner.list) {
        if (!a.dead) hooks |= hooks_of(*a.ops);
    }
    owner.hooks = hooks;
}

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

namespace detail {

void *attach(Object &self, int type, const BehaviorOps &ops, std::shared_ptr<void> data) {
    // Adding the same behavior twice replaces it rather than stacking two,
    // because two of the same is never what anybody means and the second
    // get<B>() could only return one of them anyway.
    detach(self, type);

    void *raw = data.get();
    Owner &owner = owner_for(&self);
    owner.list.push_back(Attached{ type, std::move(data), &ops, false, false });
    // CRITICAL: before ready() -- its code may start a walk of this object.
    owner.hooks |= hooks_of(ops);
    if (ops.ready != nullptr) ops.ready(raw, self);
    return raw;
}

void *find_behavior(const Object &self, int type) {
    const Owner *owner = owner_of(&self);
    if (owner == nullptr) return nullptr;
    for (const Attached &a : owner->list) {
        if (a.type == type && !a.dead) return a.data.get();
    }
    return nullptr;
}

bool set_enabled(const Object &self, int type, bool on) {
    const int slot = Storage::behavior_slot(self);
    if (slot < 0) return false;
    for (Attached &a : owners()[static_cast<std::size_t>(slot)].list) {
        if (a.type == type && !a.dead) {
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
        if (a.type == type && !a.dead) return !a.paused;
    }
    return false;
}

void detach(Object &self, int type) {
    Owner *owner = owner_of(&self);
    if (owner == nullptr) return;
    for (std::size_t i = 0; i < owner->list.size(); ++i) {
        if (owner->list[i].type != type || owner->list[i].dead) continue;
        const Attached a = std::move(owner->list[i]); // this walk owns it until it goes
        // Out of the list BEFORE _end runs: the user's code is entitled to
        // remove the same behavior again from in there, and finding it gone is
        // better than freeing it twice.
        //
        // MARKED and not erased while a pass is inside the list. Erasing from
        // the middle shifts every later entry down by one and the walk's i++
        // then steps over one of them -- so a behavior that removes itself from
        // its own _update, which is what a one-shot intro or a state-machine
        // step IS, silently cost its neighbour a frame.
        //
        // CRITICAL: a dead entry sets `dirty`, so the walk's end compacts it; an
        // erased one recomputes `hooks`. `hooks` is not cleared while marked: a
        // superset is right, and the walk in progress may still be on its way.
        if (owner->walking > 0) {
            owner->list[i].dead = true;
            owner->list[i].type = 0;
            owner->list[i].data.reset();
            owner->dirty = true;
        } else {
            owner->list.erase(owner->list.begin() + static_cast<std::ptrdiff_t>(i));
            rehook(*owner);
        }
        if (a.ops->end != nullptr) a.ops->end(a.data.get(), self);
        return; // `a` goes out of scope here, and the behavior with it
    }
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
    if ((owner->hooks & HOOK_UPDATE) == 0) return;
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
        if (a.dead || a.paused) continue;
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
    if ((owner->hooks & HOOK_LATE_UPDATE) == 0) return;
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
        if (a.dead || a.paused) continue;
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
    if ((owner->hooks & HOOK_DRAW) == 0) return;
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
        if (a.dead || a.paused) continue;
        if (a.ops->draw != nullptr) a.ops->draw(a.data.get(), object);
    }
    end_walk(object);
}

void collide_behaviors(Object &object, Object &other) {
    Owner *owner = owner_of(&object);
    if (owner == nullptr) return;
    // WARNING: no behavior here has this hook, so the walk would call nothing.
    // Right only while Owner::hooks keeps its invariant (see Owner).
    if ((owner->hooks & HOOK_COLLISION) == 0) return;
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
        if (a.dead || a.paused) continue;
        if (a.ops->collision != nullptr) a.ops->collision(a.data.get(), object, other);
        if (!object.alive() || !other.alive()) break;
    }
    end_walk(object);
}

void release_behaviors(Object &object) {
    const int slot = Storage::behavior_slot(object);
    if (slot < 0) return;
    Owner &owner = owners()[static_cast<std::size_t>(slot)];

    // The object lets go of the record FIRST, so anything the _end callbacks do
    // -- including asking this object for a behavior, or destroying it again --
    // finds nothing attached rather than a list being emptied underneath.
    Storage::set_behavior_slot(object, -1);
    const std::vector<Attached> taken = std::move(owner.list);
    owner.list.clear();
    owner.object = nullptr;
    owner.walking = 0;
    owner.hooks = 0;
    owner.dirty = false;
    owner_pool.free_slots.push_back(slot);

    for (const Attached &a : taken) {
        if (a.dead) continue; // detach() already ran its _end and freed it
        if (a.ops->end != nullptr) a.ops->end(a.data.get(), object);
    }
    // `taken` goes out of scope here, and every behavior with it.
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
}

} // namespace objects::detail

} // namespace rmp
