// ---------------------------------------------------------------------------
// The catalogue's second half, what happens between objects: Area, Hitbox,
// Collectible, Shooter, Orbit, Draggable and Animator. The surface is
// include/rmp/behavior.h; the shared arithmetic is src/rmp/behavior/behaviors.cpp's,
// through behavior_internal.h.
//
// Like the first half, ordinary code against the public API, with the same two
// places it reaches past it: the scene's live objects (a Collectible's magnet,
// a Draggable looking for the Area it was let go over) and a sheet's tags (an
// Animator skipping a tag the sheet has not got).
// ---------------------------------------------------------------------------

// PROVED BY IKOS, in the framework's tests/prove/ikos.txt: contains_point, has_box, wholly_within

#include <rmp/behavior.h>

#include <rmp/audio.h>
#include <rmp/input.h>
#include <rmp/tilemap.h>

#include "../assets/animation_internal.h"
#include "behavior_internal.h"
#include "../internal.h"
#include "../scene/object_internal.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Every hook below is one half of an interface: its signature is the
// contract's, and clang-tidy's advice to make one static or const would break
// it (src/rmp/behavior/behaviors.cpp says the same, at more length).
//
// NOLINTBEGIN(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)
namespace rmp::behavior {

namespace {

using detail::finite;
using detail::length_of;
using detail::NEAR_ZERO;
using detail::normalised;
using detail::put;
using detail::say_nan;
using detail::seconds_of;

constexpr float DEGREES = 180.0f / std::numbers::pi_v<float>;

// The most bullets one volley spawns. A count past it is a mistake, said once.
constexpr int MOST_PER_VOLLEY = 256;

// How far a collected pickup rises while it vanishes, and how much it grows.
constexpr float VANISH_RISE = 18;
constexpr float VANISH_GROWTH = 0.6f;

// How fast a rejected Draggable flies back to where it was picked up.
constexpr float RETURN_SPEED = 900;

Vector2 minus(Vector2 a, Vector2 b) { return Vector2{ a.x - b.x, a.y - b.y }; }

Vector2 times(Vector2 v, float k) { return Vector2{ v.x * k, v.y * k }; }

bool has_box(const Rectangle &r) { return r.width > 0 && r.height > 0; }

// Whether `inner` lies wholly within `outer`, edges included.
bool wholly_within(const Rectangle &inner, const Rectangle &outer) {
    if (!has_box(inner) || !has_box(outer)) return false;
    return inner.x >= outer.x && inner.y >= outer.y &&
        inner.x + inner.width <= outer.x + outer.width &&
        inner.y + inner.height <= outer.y + outer.height;
}

bool contains_point(const Rectangle &r, Vector2 p) {
    return has_box(r) && p.x >= r.x && p.y >= r.y && p.x <= r.x + r.width &&
        p.y <= r.y + r.height;
}

// The same two of the colliders themselves: the box around a disc says all there
// is to say of it, but for its corners, where there is no disc.
using objects::detail::Disc;
using objects::detail::disc_of;

bool reaches(const Disc &disc, const double x, const double y, const double more) {
    return std::hypot(x - disc.centre.x, y - disc.centre.y) + more <= disc.radius;
}

bool holds(const Object &area, const Object &other) {
    const Rectangle inner = other.world_collider();
    if (!wholly_within(inner, area.world_collider())) return false;
    const std::optional<Disc> around = disc_of(area);
    if (!around) return true;
    if (const std::optional<Disc> disc = disc_of(other))
        return reaches(*around, disc->centre.x, disc->centre.y, disc->radius);
    // A box is within a disc when its corners are.
    const double right = static_cast<double>(inner.x) + inner.width;
    const double bottom = static_cast<double>(inner.y) + inner.height;
    return reaches(*around, inner.x, inner.y, 0) && reaches(*around, right, inner.y, 0) &&
        reaches(*around, inner.x, bottom, 0) && reaches(*around, right, bottom, 0);
}

bool holds(const Object &area, const Vector2 point) {
    if (!contains_point(area.world_collider(), point)) return false;
    const std::optional<Disc> around = disc_of(area);
    return !around || reaches(*around, point.x, point.y, 0);
}

// ---------------------------------------------------------------------------
// A list of handles in the order they came, and where each one is in it. Who an
// Area touches is asked of three such lists for every contact of every frame, and
// looked for from the first one on, two thousand people in one room were six
// million comparisons a frame. A short list is still walked. `places` is a table
// of the places by handle, open addressing, -1 where there is none: empty while
// the list is short, never more than half full.
// ---------------------------------------------------------------------------
constexpr std::size_t FEW_HANDLES = 16;

#if defined(RMP_TEST_SCENE_WALKS)
struct {
    std::size_t compared = 0;
} looks;
#endif

using HandleList = std::vector<Handle<Object>>;

bool same_handle(const Handle<Object> &a, const Handle<Object> &b) {
#if defined(RMP_TEST_SCENE_WALKS)
    ++looks.compared;
#endif
    return a == b;
}

std::size_t home_of(const Handle<Object> &who, const std::size_t places) {
    static_assert(sizeof(Handle<Object>) == sizeof(std::uint64_t));
    std::uint64_t mixed = 0; // std::bit_cast is not in GCC 10's library
    std::memcpy(&mixed, &who, sizeof mixed);
    mixed *= 0x9E3779B97F4A7C15u;
    return static_cast<std::size_t>(mixed >> 32) & (places - 1);
}

void put_down(const HandleList &list, std::vector<int> &places, const std::size_t at) {
    std::size_t i = home_of(list[at], places.size());
    while (places[i] >= 0) i = (i + 1) & (places.size() - 1);
    places[i] = static_cast<int>(at);
}

void index_all(const HandleList &list, std::vector<int> &places) {
    places.clear();
    if (list.size() <= FEW_HANDLES) return;
    std::size_t size = FEW_HANDLES * 4; // a power of two, for home_of()
    while (size < list.size() * 4) size *= 2;
    places.assign(size, -1);
    for (std::size_t at = 0; at < list.size(); ++at) put_down(list, places, at);
}

void add_to(HandleList &list, std::vector<int> &places, const Handle<Object> &who) {
    list.push_back(who);
    if (places.empty() ? list.size() > FEW_HANDLES : places.size() < list.size() * 2)
        index_all(list, places);
    else if (!places.empty())
        put_down(list, places, list.size() - 1);
}

// Where `who` is in the list, or -1.
std::ptrdiff_t index_of(const HandleList &list, const std::vector<int> &places,
                        const Handle<Object> &who) {
    if (places.empty()) {
        const auto at = std::ranges::find_if(
            list, [&](const Handle<Object> &one) { return same_handle(one, who); });
        return at == list.end() ? -1 : at - list.begin();
    }
    RMP_INVARIANT((places.size() & (places.size() - 1)) == 0 &&
                      places.size() >= list.size() * 2,
                  "a search ends: half the places or more are empty");
    for (std::size_t i = home_of(who, places.size()); places[i] >= 0;
         i = (i + 1) & (places.size() - 1)) {
        const auto at = static_cast<std::size_t>(places[i]);
        // `ours` is public: a list somebody made shorter by hand has fewer.
        if (at < list.size() && same_handle(list[at], who)) return places[i];
    }
    return -1;
}

// The opacity an object is drawn with: its sprite's tint when it has a
// picture, its shape's colour when it has none.
bool draws_a_picture(const Object &self) {
    return self.sprite.sheet.valid() || self.sprite.texture.valid();
}
unsigned char alpha_of(const Object &self) {
    return draws_a_picture(self) ? self.sprite.tint.a : self.shape.color.a;
}
void set_alpha(Object &self, unsigned char alpha) {
    if (draws_a_picture(self)) {
        self.sprite.tint.a = alpha;
    } else {
        self.shape.color.a = alpha;
    }
}

// Whether the sheet on `self` has `tag`. Without a sheet nothing is played,
// and Sprite::play() warns about a tag that is not there -- which, for a tag
// an Animator only tries, is not a mistake.
bool sheet_has(const Object &self, std::string_view tag) {
    if (tag.empty() || !self.sprite.sheet.valid()) return false;
    return rmp::animation::detail::tag_index(self.sprite.sheet.raw(), tag) >= 0;
}

// The way an object faces when nobody said: a TopDown's direction, or right
// unless it is mirrored.
Vector2 facing_of(const Object &self) {
    if (const Ref<TopDown> walk = self.get<TopDown>()) return walk->direction();
    return Vector2{ self.flip_x ? -1.0f : 1.0f, 0 };
}

} // namespace

#if defined(RMP_TEST_SCENE_WALKS)
std::size_t detail::handles_compared_for_tests() { return looks.compared; }
#endif

// ---------------------------------------------------------------------------
// Area
// ---------------------------------------------------------------------------

namespace {

// The moment a scene's collision pass ends (objects::detail::on_pass_ended):
// the pass just counted in `now` becomes `touching`, what overlapping() and
// contains() answer from then on -- Scene::_update() included, which runs
// before every object of the next frame (issue #89) -- and the pass before it
// goes to `before`, for _update() to tell who left.
//
// An Area that was paused before the pass was told of nobody, and keeps what it
// knew, as every paused behavior does. One paused in the middle of it, by its own
// on_enter say, was told of some: they count, and of whoever came after it knows
// what it knew. Thrown away, the one it had just let in was let out and in again
// the day it was resumed, and whatever on_enter gives was given twice.
// NOLINTNEXTLINE(misc-const-correctness): a PassEnded, whose type is its own
void publish_pass(Object &object) {
    const Ref<Area> area = object.get<Area>();
    if (!area) return;
    auto &ours = area->ours;
    RMP_INVARIANT(ours.touching.size() == ours.inside.size() &&
                      ours.before.size() == ours.before_inside.size() &&
                      ours.now.size() == ours.now_inside.size(),
                  "of each one in an Area it is known whether it is inside");
    if (!object.enabled<Area>()) {
        if (ours.now.empty()) return;
        for (std::size_t i = 0; i < ours.touching.size(); ++i) {
            if (index_of(ours.now, ours.now_places, ours.touching[i]) >= 0) continue;
            add_to(ours.now, ours.now_places, ours.touching[i]);
            ours.now_inside.push_back(ours.inside[i]);
        }
    }
    if (ours.before.empty()) {
        ours.before.swap(ours.touching);
        ours.before_inside.swap(ours.inside);
        ours.before_places.swap(ours.touching_places);
    } else {
        // Resumed since its last update, which is what tells who left: nobody was
        // told yet, and those of this pass join them.
        for (std::size_t i = 0; i < ours.touching.size(); ++i) {
            const std::ptrdiff_t at =
                index_of(ours.before, ours.before_places, ours.touching[i]);
            if (at >= 0) {
                ours.before_inside[static_cast<std::size_t>(at)] = ours.inside[i];
                continue;
            }
            add_to(ours.before, ours.before_places, ours.touching[i]);
            ours.before_inside.push_back(ours.inside[i]);
        }
    }
    ours.touching.swap(ours.now);
    ours.inside.swap(ours.now_inside);
    ours.touching_places.swap(ours.now_places);
    ours.now.clear();
    ours.now_inside.clear();
    ours.now_places.clear();
}

} // namespace

bool Area::contains(const Object &other) const {
    return index_of(ours.touching, ours.touching_places, other.handle()) >= 0;
}

void Area::_update(Object &self, float delta) {
    (void)seconds_of(delta);
    rmp::objects::detail::on_pass_ended(&publish_pass);
    // The pass that ended last frame was published when it ended; the one
    // before it is in `before`. Whoever touched in that one and not in the last
    // has left: on_exit is the frame after the first one it no longer touches.
    // One the game destroyed meanwhile is gone, and is told nothing -- there is
    // no object left to hand over.
    for (std::size_t i = 0; i < ours.before.size(); ++i) {
        if (index_of(ours.touching, ours.touching_places, ours.before[i]) >= 0) continue;
        const Ref<Object> gone = ours.before[i].get();
        if (!gone || !gone->alive()) continue;
        if (ours.before_inside[i]) on_outside(self, *gone);
        if (!self.alive()) break;
        on_exit(self, *gone);
        if (!self.alive()) break;
    }
    ours.before.clear();
    ours.before_inside.clear();
    ours.before_places.clear();
}

void Area::_collision(Object &self, Object &other) {
    rmp::objects::detail::on_pass_ended(&publish_pass);
    const Handle<Object> who = other.handle();
    if (index_of(ours.now, ours.now_places, who) >= 0)
        return; // once per pair per frame already
    const bool inside = holds(self, other);
    add_to(ours.now, ours.now_places, who);
    ours.now_inside.push_back(inside);

    bool was = false;
    if (const auto at = index_of(ours.touching, ours.touching_places, who); at >= 0) {
        was = ours.inside[static_cast<std::size_t>(at)];
    } else if (const auto left = index_of(ours.before, ours.before_places, who);
               left >= 0) {
        // Gone and back before anybody was told that it had left.
        was = ours.before_inside[static_cast<std::size_t>(left)];
    } else {
        on_enter(self, other);
        if (inside && self.alive() && other.alive()) on_inside(self, other);
        return;
    }
    on_stay(self, other);
    if (!self.alive() || !other.alive()) return;
    if (inside && !was) on_inside(self, other);
    if (!inside && was) on_outside(self, other);
}

// ---------------------------------------------------------------------------
// Hitbox
// ---------------------------------------------------------------------------

Hitbox Hitbox::from(const MapObject &object) {
    Hitbox made;
    made.damage = object.property_int("damage", made.damage);
    made.knockback = object.property_float("knockback", made.knockback);
    return made;
}

// cppcheck-suppress constParameterReference ; a hook's signature is the API's
void Hitbox::_update(Object &self, float delta) {
    (void)self;
    (void)seconds_of(delta);
    // What it struck and is gone cannot be struck again; the list keeps only
    // the living.
    if (std::erase_if(ours.struck, [](const Handle<Object> &h) { return !h; }) > 0)
        index_all(ours.struck, ours.struck_places);
}

void Hitbox::_collision(Object &self, Object &other) {
    say_nan("Hitbox", { { "knockback", knockback } });
    if ((other.collision_layer & hits) == 0) return;
    const Ref<Health> health = other.get<Health>();
    if (!health) return;
    const Handle<Object> who = other.handle();
    if (once_per_target && index_of(ours.struck, ours.struck_places, who) >= 0) return;

    const Vector2 from = self.position;
    if (health->damage(other, damage)) {
        if (once_per_target) add_to(ours.struck, ours.struck_places, who);
        if (knockback > 0 && std::isfinite(knockback) && other.alive()) {
            Vector2 away = normalised(minus(other.position, from));
            if (away.x == 0 && away.y == 0) away = normalised(self.velocity);
            if (away.x == 0 && away.y == 0) away = Vector2{ 0, -1 };
            other.apply_impulse(times(away, knockback));
        }
        on_hit(self, other);
    }
    if (destroy_on_hit && self.alive()) self.destroy();
}

// ---------------------------------------------------------------------------
// Collectible
// ---------------------------------------------------------------------------

Collectible Collectible::from(const MapObject &object) {
    Collectible made;
    made.magnet = object.property_float("magnet", made.magnet);
    return made;
}

void Collectible::_collision(Object &self, Object &other) {
    if (ours.collected) return;
    if ((other.collision_layer & collected_by) == 0) return;
    ours.collected = true;
    ours.scale = self.scale;
    ours.alpha = alpha_of(self);
    // It collides with nothing from here: picked up once, by one collector.
    self.collision_layer = 0;
    self.collision_mask = 0;
    self.gravity_scale = 0;
    const bool lingers = vanish_seconds > 0 && std::isfinite(vanish_seconds);
    self.velocity = Vector2{};
    if (lingers)
        put(self.velocity, Vector2{ 0, -VANISH_RISE / vanish_seconds }, "Collectible");
    if (!sound.empty()) rmp::audio::play(sound);
    on_collect(self, other);
    if (!lingers && self.alive()) self.destroy();
}

void Collectible::_update(Object &self, float delta) {
    // plain_magnet() in scene/object.cpp shares layer matches across consecutive
    // uncollected pickups. Game code can change collision_layer on ANY object.
    // Before adding a callback or a layer write here, end that run before it
    // happens or exclude the new path from plain_magnet(). Positions are read
    // on every query. Reports can call game code too (see MagnetRun::can_reuse).
    const float seconds = seconds_of(delta);
    say_nan("Collectible",
            { { "magnet", magnet },
              { "magnet_speed", magnet_speed },
              { "vanish_seconds", vanish_seconds } });
    if (ours.collected) {
        ours.vanished += seconds;
        const float t = vanish_seconds > 0
            ? std::clamp(ours.vanished / vanish_seconds, 0.0f, 1.0f)
            : 1.0f;
        put(self.scale, times(ours.scale, 1 + VANISH_GROWTH * t), "Collectible");
        set_alpha(self,
                  static_cast<unsigned char>(static_cast<float>(ours.alpha) * (1 - t)));
        if (t >= 1) self.destroy();
        return;
    }
    if (!(magnet > 0)) return;
    const Ref<Scene> scene = Storage::spawned_in(self);
    if (!scene) return;
    const auto towards =
        objects::detail::nearest_offset(*scene, self, collected_by, magnet);
    if (towards) {
        put(self.velocity, times(normalised(*towards), magnet_speed), "Collectible");
        ours.pulled = true;
    } else if (ours.pulled) {
        self.velocity = Vector2{};
        ours.pulled = false;
    }
}

// ---------------------------------------------------------------------------
// Shooter
// ---------------------------------------------------------------------------

Shooter Shooter::from(const MapObject &object) {
    Shooter made;
    made.every = object.property_float("every", made.every);
    made.speed = object.property_float("speed", made.speed);
    made.count = object.property_int("count", made.count);
    made.spread = object.property_float("spread", made.spread);
    made.rotate_per_shot = object.property_float("rotate", made.rotate_per_shot);
    made.range = object.property_float("range", made.range);
    return made;
}

namespace {

// The bullet a Shooter makes without an on_shoot: a circle with a Hitbox, a
// Projectile and a Lifespan.
void default_bullet(Scene &scene, const Shooter &gun, Vector2 from, Vector2 velocity,
                    unsigned mask) {
    Shape round = rmp::circle(gun.bullet_radius > 0 ? gun.bullet_radius : 1);
    round.color = gun.bullet_color;
    Object &bullet =
        scene.spawn({ .position = from, .shape = round, .velocity = velocity });
    bullet.collision_layer = 0;
    bullet.collision_mask = mask;
    // The Hitbox first: the Projectile's _collision destroys the bullet, and a
    // behavior after it would not be told of the touch at all.
    bullet.add<Hitbox>({ .damage = gun.damage, .hits = mask, .destroy_on_hit = true });
    bullet.add<Projectile>(
        { .speed = 0, .destroy_on_hit = true, .destroy_on_wall = true });
    bullet.add<Lifespan>({ .seconds = gun.bullet_life });
}

} // namespace

// cppcheck-suppress constParameterReference ; the object it fires from, as every hook takes it
bool Shooter::fire(Object &self) {
    say_nan("Shooter",
            { { "every", every },
              { "speed", speed },
              { "spread", spread },
              { "rotate_per_shot", rotate_per_shot } });
    if (ours.cooldown > 0) return false;
    const Ref<Scene> scene = Storage::spawned_in(self);
    if (!scene) return false;

    const Vector2 from{ self.position.x + (self.flip_x ? -offset.x : offset.x),
                        self.position.y + offset.y };
    Vector2 aim = direction;
    if (target != Handle<Object>{}) {
        const Ref<Object> at = target.get();
        if (!at) return false; // set, and gone: nothing to shoot at
        aim = minus(at->position, from);
    } else if (aim.x == 0 && aim.y == 0) {
        aim = facing_of(self);
    }
    aim = normalised(aim);
    if (aim.x == 0 && aim.y == 0) return false;

    if (count > MOST_PER_VOLLEY) {
        RMP_REPORT_ONCE("BEHAVIOR: a Shooter's count is %d; one volley fires %d at most.",
                        count, MOST_PER_VOLLEY);
    }
    const int n = std::clamp(count, 1, MOST_PER_VOLLEY);
    const float arc = std::isfinite(spread) ? std::clamp(spread, 0.0f, 360.0f) : 0.0f;
    float step = 0;
    float first = std::atan2(aim.y, aim.x) * DEGREES + ours.turned;
    if (n > 1 && arc >= 360) {
        step = 360.0f / static_cast<float>(n);
    } else if (n > 1) {
        step = arc / static_cast<float>(n - 1);
        first -= arc / 2;
    }

    const unsigned mask =
        hits != 0 ? hits : (self.collision_mask & ~self.collision_layer);
    for (int i = 0; i < n; ++i) {
        const float radians = (first + step * static_cast<float>(i)) / DEGREES;
        const Vector2 velocity{ std::cos(radians) * speed, std::sin(radians) * speed };
        if (!finite(velocity)) continue;
        if (on_shoot) {
            on_shoot(*scene, from, velocity);
            continue;
        }
        default_bullet(*scene, *this, from, velocity, mask);
    }
    if (std::isfinite(rotate_per_shot)) {
        ours.turned = std::fmod(ours.turned + rotate_per_shot, 360.0f);
    }
    ours.cooldown = every > 0 && std::isfinite(every) ? every : 0;
    ++ours.shots;
    if (!sound.empty()) rmp::audio::play(sound);
    return true;
}

void Shooter::_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    if (ours.cooldown > 0) ours.cooldown -= seconds;
    // A whole number of ticks can leave a fraction of a float ULP.
    if (automatic && seconds > 0 && ours.cooldown > 0 &&
        ours.cooldown <= every * std::numeric_limits<float>::epsilon())
        ours.cooldown = 0;
    bool wants = automatic || (!action.empty() && rmp::input::pressed(action));
    if (wants && range > 0 && target != Handle<Object>{}) {
        const Ref<Object> at = target.get();
        wants = at && length_of(minus(at->position, self.position)) <= range;
    }
    if (wants) (void)fire(self);
}

// ---------------------------------------------------------------------------
// Orbit
// ---------------------------------------------------------------------------

Orbit Orbit::from(const MapObject &object) {
    Orbit made;
    made.radius = object.property_float("radius", made.radius);
    made.degrees_per_second = object.property_float("speed", made.degrees_per_second);
    made.angle = object.property_float("angle", made.angle);
    return made;
}

void Orbit::_late_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    say_nan("Orbit",
            { { "radius", radius },
              { "degrees_per_second", degrees_per_second },
              { "angle", angle } });
    Vector2 around = point;
    if (centre != Handle<Object>{}) {
        const Ref<Object> c = centre.get();
        if (!c) return; // what it circled is gone: it stays where it is
        around = c->position;
    }
    const float turned = angle + degrees_per_second * seconds;
    if (std::isfinite(turned)) angle = std::fmod(turned, 360.0f);
    const float share =
        of > 1 ? 360.0f * static_cast<float>(index) / static_cast<float>(of) : 0;
    const float radians = (angle + share) / DEGREES;
    const Vector2 out{ std::cos(radians), std::sin(radians) };
    put(self.position, Vector2{ around.x + out.x * radius, around.y + out.y * radius },
        "Orbit");
    self.velocity = Vector2{};
    if (face == Face::CENTRE) put(self.rotation, angle + share + 180, "Orbit");
    if (face == Face::OUTWARD) put(self.rotation, angle + share, "Orbit");
}

// ---------------------------------------------------------------------------
// Animator
// ---------------------------------------------------------------------------

void Animator::_late_update(Object &self, float delta) {
    (void)seconds_of(delta);
    say_nan("Animator", { { "moving_at", moving_at } });
    if (flip) {
        if (self.velocity.x < -NEAR_ZERO) self.flip_x = true;
        if (self.velocity.x > NEAR_ZERO) self.flip_x = false;
    }

    std::string_view chosen;
    bool once = false;
    bool again = false;
    const bool attached = !rules.empty() && self.get<Animator>() == Ref<Animator>(*this);
    for (std::size_t i = 0; i < rules.size(); ++i) {
        const auto key = RuleIdentity::of(rules[i].when);
        const bool matches = rules[i].when(self);
        if (!self.alive() || (attached && self.get<Animator>() != Ref<Animator>(*this)))
            return;
        if (!matches) continue;
        const auto selected = std::ranges::find_if(rules, [&](const AnimationRule &rule) {
            return RuleIdentity::of(rule.when) == key;
        });
        if (selected != rules.end() && sheet_has(self, selected->tag)) {
            chosen = selected->tag;
            break;
        }
    }
    if (chosen.empty()) {
        const Ref<Health> health = self.get<Health>();
        // Platformer and Runner have a gravity of their own, and the object's at 0:
        // asked first, that one said that nobody with either of them was ever in the
        // air. Of anybody else a speed along y is a fall where there is gravity, and a
        // way to walk where there is none.
        const bool airborne = [&] {
            if (const Ref<Platformer> p = self.get<Platformer>();
                p && self.enabled<Platformer>())
                return !p->grounded();
            if (const Ref<Runner> r = self.get<Runner>(); r && self.enabled<Runner>())
                return !r->ours.grounded;
            return self.gravity_scale != 0 && std::fabs(self.velocity.y) > moving_at;
        }();
        const bool moving = length_of(self.velocity) > moving_at;
        const bool dead = health && health->dead();
        const std::array<std::string_view, 6> order{
            dead ? std::string_view(die) : std::string_view(),
            health && health->invulnerable() ? std::string_view(hurt)
                                             : std::string_view(),
            airborne && self.velocity.y < 0 ? std::string_view(jump) : std::string_view(),
            airborne && self.velocity.y >= 0 ? std::string_view(fall)
                                             : std::string_view(),
            moving ? std::string_view(run) : std::string_view(),
            std::string_view(idle),
        };
        for (const std::string_view tag : order) {
            if (sheet_has(self, tag)) {
                chosen = tag;
                break;
            }
        }
        once = dead && !chosen.empty() && chosen == die;
        // The tag is the one it plays already, and the way is not: a rule played the
        // death in a loop and is gone, or somebody died of nothing and lives again
        // with one tag for both. play() starts nothing that is already playing.
        again = (once && self.sprite.ours.loop) || (!once && ours.once);
        ours.once = once;
    }
    if (chosen.empty()) {
        ours.chosen.clear();
        return;
    }
    if (again) self.sprite.stop();
    if (again || self.sprite.playing() != chosen) self.sprite.play(chosen, !once);
    // WARNING -- OPTIMISED (src/rmp/CLAUDE.md, "Animator's tag"): no string
    // built a frame; `chosen` must stay the tag play() was handed.
    if (ours.chosen != chosen) ours.chosen.assign(chosen);
}

// ---------------------------------------------------------------------------
// Draggable
// ---------------------------------------------------------------------------

void Draggable::_ready(Object &self) {
    // The object's on_drag is how the pointer reaches it; what it is handed is
    // kept, and _update does the moving, so the rules -- the bounds, a paused
    // Draggable -- apply in one place.
    self.on_drag([](Object &dragged, Vector2 moved) {
        if (const Ref<Draggable> d = dragged.get<Draggable>()) {
            if (!dragged.enabled<Draggable>()) return;
            d->ours.dragged.x += moved.x;
            d->ours.dragged.y += moved.y;
            d->ours.moved = true;
        }
    });
    ours.handler = Storage::drag_handler(self);
}

// What it gave the object goes with it: left there, the object was one with an
// on_drag, took every press on it, and did nothing with any. One the game gave the
// object since is the game's.
void Draggable::_end(Object &self) {
    if (ours.handler && Storage::drag_handler(self) == ours.handler)
        Storage::drop_drag_handler(self);
    ours.handler = nullptr;
}

void Draggable::_update(Object &self, float delta) {
    const float seconds = seconds_of(delta);
    say_nan("Draggable", { { "friction", friction } });
    if (ours.moved) {
        if (!ours.held) {
            ours.held = true;
            ours.going_back = false;
            ours.picked_at = self.position;
            ours.pace = Vector2{};
            on_pick(self);
        }
        Vector2 to{ self.position.x + ours.dragged.x, self.position.y + ours.dragged.y };
        if (has_box(bounds)) {
            to.x = std::clamp(to.x, bounds.x, bounds.x + bounds.width);
            to.y = std::clamp(to.y, bounds.y, bounds.y + bounds.height);
        }
        if (seconds > 0) {
            // The pointer's pace, smoothed over the last few frames: what a
            // throw keeps.
            const Vector2 now{ (to.x - self.position.x) / seconds,
                               (to.y - self.position.y) / seconds };
            if (finite(now)) {
                ours.pace = Vector2{ ours.pace.x * 0.5f + now.x * 0.5f,
                                     ours.pace.y * 0.5f + now.y * 0.5f };
            }
        }
        put(self.position, to, "Draggable");
        self.velocity = Vector2{};
        ours.dragged = Vector2{};
        ours.moved = false;
        return;
    }
    // The press that picked it up, and not any that is down: let go of and pressed
    // again on something else between two frames, or in a scene over this one, the
    // button is down and holds another.
    if (ours.held && !objects::detail::pointer_holds(self)) {
        drop(self);
        return;
    }
    if (ours.held) {
        self.velocity = Vector2{}; // held still under a pointer that does not move
        ours.pace = Vector2{};
        return;
    }
    if (ours.going_back) {
        const Vector2 to = minus(ours.picked_at, self.position);
        const float d = length_of(to);
        const float step = RETURN_SPEED * seconds;
        if (d <= step || d < NEAR_ZERO) {
            self.position = ours.picked_at;
            self.velocity = Vector2{};
            ours.going_back = false;
        } else {
            put(self.velocity, times(normalised(to), RETURN_SPEED), "Draggable");
        }
        return;
    }
    if (throwable && (self.velocity.x != 0 || self.velocity.y != 0)) {
        // In a frame of no time nothing slows: an infinite friction times 0 is no number.
        const float lost = seconds > 0 ? friction * seconds : 0.0f;
        put(self.velocity, times(self.velocity, std::clamp(1 - lost, 0.0f, 1.0f)),
            "Draggable");
        if (length_of(self.velocity) < 1) self.velocity = Vector2{};
        if (has_box(bounds) && !contains_point(bounds, self.position)) {
            self.position.x =
                std::clamp(self.position.x, bounds.x, bounds.x + bounds.width);
            self.position.y =
                std::clamp(self.position.y, bounds.y, bounds.y + bounds.height);
            self.velocity = Vector2{};
        }
    }
}

void Draggable::drop(Object &self) {
    // By hand the button is still down, and the pointer moving on would pick it up
    // again with nobody having pressed it.
    objects::detail::let_pointer_go(self);
    ours.held = false;
    ours.moved = false;
    ours.dragged = Vector2{};
    // The Area it was let go over: the one whose collider holds its centre,
    // nearest centre first when two do.
    const std::vector<Object *> everyone = [&] {
        const Ref<Scene> scene = Storage::spawned_in(self);
        return scene ? objects::detail::live_objects(*scene) : std::vector<Object *>{};
    }();
    std::size_t landing = everyone.size();
    float best = 0;
    for (std::size_t i = 0; i < everyone.size(); ++i) {
        const Object &other = *everyone[i];
        if (&other == &self || !other.alive() || !other.has<Area>()) continue;
        if ((other.collision_layer & drop_on) == 0) continue;
        if (!holds(other, self.position)) continue;
        const float d = length_of(minus(other.position, self.position));
        if (landing == everyone.size() || d < best) {
            landing = i;
            best = d;
        }
    }
    if (landing < everyone.size() && (!accepts || accepts(self, *everyone[landing]))) {
        Object &area = *everyone[landing];
        if (centre_on_drop) self.position = area.position;
        self.velocity = Vector2{};
        on_drop(self, area);
        return;
    }
    on_reject(self);
    if (return_if_rejected) {
        ours.going_back = true;
        return;
    }
    if (snap.x > 0 || snap.y > 0) {
        say_nan("Draggable", { { "snap.x", snap.x }, { "snap.y", snap.y } });
        if (snap.x > 0)
            put(self.position.x, std::round(self.position.x / snap.x) * snap.x,
                "Draggable");
        if (snap.y > 0)
            put(self.position.y, std::round(self.position.y / snap.y) * snap.y,
                "Draggable");
        self.velocity = Vector2{};
        return;
    }
    if (throwable) put(self.velocity, ours.pace, "Draggable");
}

} // namespace rmp::behavior
// NOLINTEND(readability-convert-member-functions-to-static,readability-make-member-function-const,readability-named-parameter)
