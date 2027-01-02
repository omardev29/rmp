// ---------------------------------------------------------------------------
// Arcade collision: shapes, a uniform grid, solid separation, the swept test
// against tunnelling, raycasting, and the pointer.
//
// WHY THIS IS OURS AND NOT BOX2D, because it is the right question. Box2D 3.x
// is plain C with CMake and no dependencies and would compile on all seventeen
// targets without a fight. The problem is not portability, it is that Box2D is
// not a collision library -- it is a model of the world. Bodies, fixtures,
// density, an iterative solver, its own fixed Step, and its own units (metres,
// not pixels, which is the classic first mistake). Adopting it means
// rmp::Object::position stops being where the position lives and becomes a
// mirror of a b2Body transform, and then everything else has to be re-expressed
// in its terms: Edge::CLAMP stops being a comparison and becomes a static body,
// on_drag stops writing position and becomes a mouse joint, velocity stops
// being a field.
//
// And the simple case gets harder, which is the rule that outranks the others
// answering by itself: a Pong ball goes from one line to a dynamic body, a
// circle shape, density, restitution 1, friction 0, linear damping 0 and
// gravity disabled on that body.
//
// So: arcade collision, in this one file, tested without a GPU. The door
// to Box2D stays open in the only way that matters -- position, rotation and
// velocity are public fields, so a game that genuinely needs rigid bodies (a
// tower that collapses, a car, a ragdoll) can link Box2D, Step it in _update
// and write position from the body. rmp::Object does not stand in the way, and
// when a real game asks, it enters as an example and not as a layer.
//
// WHAT IS DELIBERATELY ABSENT: rotation in collision, polygons, friction,
// restitution, joints, and anything else that is the beginning of a physics
// engine.
// ---------------------------------------------------------------------------

// PROVED BY IKOS, in the framework's tests/prove/ikos.txt: boxes_overlap

#include <rmp/app.h>
#include <rmp/behavior.h>
#include <rmp/container.h>
#include <rmp/input.h>
#include <rmp/object.h>
#include <rmp/scene.h>

#include "../container/total.h"
#include "../internal.h"
#include "object_internal.h"
#include "scene_internal.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace rmp {

namespace {

constexpr float NEAR_ZERO = 0.0001f;

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

bool finite(Vector2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

// A box whose four edges are numbers: x, y, its size, and where it ends.
bool finite_box(const Rectangle &r) {
    return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) &&
        std::isfinite(r.height) && std::isfinite(r.x + r.width) &&
        std::isfinite(r.y + r.height);
}

// A shape placed in the world. The collision pass works with this and not with
// the AABB, which is what makes a circle collide as a circle -- the difference
// shows the moment a Pong ball meets the end of a paddle, because the bounce
// normal is the one of the side it actually hit rather than an approximation.
struct Placed {
    ShapeKind kind = ShapeKind::NONE;
    Vector2 centre{};
    Vector2 half{}; // RECTANGLE
    float radius = 0; // CIRCLE
};

Rectangle aabb_of(const Placed &p);

// A shape somewhere no float can say -- a NaN or an infinity in the position,
// the size or the scale, or a box whose edges are past FLT_MAX -- is nowhere,
// and collides with nothing. Left in, a NaN centre overlapped every rectangle
// (each comparison with it is false, and "not outside" read as inside), an
// infinite one pushed whatever it touched to infinity, and its cell in the
// grid was a float-to-int cast of NaN: undefined behaviour, and then a write
// past the grid's arrays.
Placed checked(Placed p) {
    if (!finite_box(aabb_of(p))) p.kind = ShapeKind::NONE;
    return p;
}

Placed placed_of(const Object &object) {
    Placed p;
    const Shape &shape =
        object.collider.kind != ShapeKind::NONE ? object.collider : object.shape;

    if (shape.kind == ShapeKind::CIRCLE) {
        p.kind = ShapeKind::CIRCLE;
        // One axis, because a circle scaled unevenly is an ellipse and this
        // layer does not have ellipses. circle_scale() is that one axis, and it
        // lives in object_internal.h because the drawing and world_bounds() ask
        // the same question and all three have to give the same answer. A
        // negative radius is a disc that size, as a mirrored scale is.
        p.radius = std::fabs(shape.radius) * circle_scale(object.scale);
        p.centre = Vector2{ object.position.x + shape.offset.x,
                            object.position.y + shape.offset.y };
        return checked(p);
    }
    if (shape.kind == ShapeKind::RECTANGLE) {
        p.kind = ShapeKind::RECTANGLE;
        // A mirrored scale, or a negative size, is still a size: the same box.
        // Signed, a half-width of -10 made the box overlap nothing, and its
        // AABB ran backwards -- in no cell of the grid, and in the O(n^2)
        // loop's answer all the same.
        p.half = Vector2{ std::fabs(shape.size.x * object.scale.x) / 2,
                          std::fabs(shape.size.y * object.scale.y) / 2 };
        p.centre = Vector2{ object.position.x + shape.offset.x,
                            object.position.y + shape.offset.y };
        return checked(p);
    }

    // No shape and no collider: fall back to the sprite's frame, which is what
    // world_bounds() already works out. An object with neither is a point, and
    // a point collides with nothing -- it has no area, and saying it collides
    // with whatever it is inside would make every logic object a trigger.
    const Rectangle box = object.world_bounds();
    // Said as what it must be and not as what it must not: a NaN size is
    // neither <= 0 nor > 0, and the box made from it would be NaN.
    const bool has_area = box.width > 0 && box.height > 0;
    if (!has_area) return p; // kind stays NONE
    p.kind = ShapeKind::RECTANGLE;
    p.half = Vector2{ box.width / 2, box.height / 2 };
    p.centre = Vector2{ box.x + box.width / 2, box.y + box.height / 2 };
    return checked(p);
}

Rectangle aabb_of(const Placed &p) {
    if (p.kind == ShapeKind::CIRCLE) {
        return Rectangle{ p.centre.x - p.radius, p.centre.y - p.radius, p.radius * 2,
                          p.radius * 2 };
    }
    return Rectangle{ p.centre.x - p.half.x, p.centre.y - p.half.y, p.half.x * 2,
                      p.half.y * 2 };
}

// The union of two boxes: a moving object's start and end, for the broad phase.
Rectangle merge(const Rectangle &a, const Rectangle &b) {
    const float x0 = a.x < b.x ? a.x : b.x;
    const float y0 = a.y < b.y ? a.y : b.y;
    const float x1 = (a.x + a.width) > (b.x + b.width) ? a.x + a.width : b.x + b.width;
    const float y1 =
        (a.y + a.height) > (b.y + b.height) ? a.y + a.height : b.y + b.height;
    return Rectangle{ x0, y0, x1 - x0, y1 - y0 };
}

bool boxes_overlap(const Rectangle &a, const Rectangle &b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&
        b.y < a.y + a.height;
}

// ---------------------------------------------------------------------------
// The narrow phase. Three pairs and no more, and that is the whole reason there
// are two shapes and not five: these are the three that can be resolved
// honestly. A capsule that drew as a capsule and collided as a box would be a
// lie in the API, and that is the kind of lie that costs an afternoon.
//
// Each returns whether they overlap and, if so, the MINIMUM TRANSLATION VECTOR:
// the shortest push that separates them, pointing from `b` towards `a`.
// ---------------------------------------------------------------------------

bool overlap_rect_rect(const Placed &a, const Placed &b, Vector2 *mtv) {
    const float dx = a.centre.x - b.centre.x;
    const float dy = a.centre.y - b.centre.y;
    const float px = (a.half.x + b.half.x) - (dx < 0 ? -dx : dx);
    const float py = (a.half.y + b.half.y) - (dy < 0 ? -dy : dy);
    if (px <= 0 || py <= 0) return false;

    // The axis of least penetration, which is the one that makes a character
    // land on top of a platform instead of being shoved out sideways.
    if (px < py) {
        *mtv = Vector2{ dx < 0 ? -px : px, 0 };
    } else {
        *mtv = Vector2{ 0, dy < 0 ? -py : py };
    }
    return true;
}

bool overlap_circle_circle(const Placed &a, const Placed &b, Vector2 *mtv) {
    const float dx = a.centre.x - b.centre.x;
    const float dy = a.centre.y - b.centre.y;
    const float sum = a.radius + b.radius;
    const float d2 = dx * dx + dy * dy;
    if (d2 >= sum * sum) return false;

    const float d = std::sqrt(d2);
    if (d < NEAR_ZERO) {
        // Exactly concentric. There is no direction to push in, so one is
        // chosen rather than dividing by zero and producing NaN positions that
        // spread to everything they touch afterwards.
        *mtv = Vector2{ sum, 0 };
        return true;
    }
    const float push = sum - d;
    *mtv = Vector2{ dx / d * push, dy / d * push };
    return true;
}

// `a` is the circle, `b` the rectangle. The MTV still points towards `a`.
bool overlap_circle_rect(const Placed &a, const Placed &b, Vector2 *mtv) {
    const float nearest_x =
        clampf(a.centre.x, b.centre.x - b.half.x, b.centre.x + b.half.x);
    const float nearest_y =
        clampf(a.centre.y, b.centre.y - b.half.y, b.centre.y + b.half.y);
    const float dx = a.centre.x - nearest_x;
    const float dy = a.centre.y - nearest_y;
    const float d2 = dx * dx + dy * dy;

    if (d2 > NEAR_ZERO * NEAR_ZERO) {
        // The centre is outside the rectangle: the nearest point is on an edge
        // or a corner, and the normal runs through it. This is the branch that
        // makes a Pong ball leave the corner of a paddle at the right angle.
        if (d2 >= a.radius * a.radius) return false;
        const float d = std::sqrt(d2);
        const float push = a.radius - d;
        *mtv = Vector2{ dx / d * push, dy / d * push };
        return true;
    }

    // The centre is inside the rectangle. The nearest exit is the nearest face,
    // and it always overlaps.
    const float left = a.centre.x - (b.centre.x - b.half.x);
    const float right = (b.centre.x + b.half.x) - a.centre.x;
    const float up = a.centre.y - (b.centre.y - b.half.y);
    const float down = (b.centre.y + b.half.y) - a.centre.y;
    float best = left;
    Vector2 dir{ -1, 0 };
    if (right < best) {
        best = right;
        dir = Vector2{ 1, 0 };
    }
    if (up < best) {
        best = up;
        dir = Vector2{ 0, -1 };
    }
    if (down < best) {
        best = down;
        dir = Vector2{ 0, 1 };
    }
    const float push = best + a.radius;
    *mtv = Vector2{ dir.x * push, dir.y * push };
    return true;
}

// Dispatch, with the shapes put in the order each test expects.
bool overlap(const Placed &a, const Placed &b, Vector2 *mtv) {
    if (a.kind == ShapeKind::NONE || b.kind == ShapeKind::NONE) return false;
    if (a.kind == ShapeKind::RECTANGLE && b.kind == ShapeKind::RECTANGLE) {
        return overlap_rect_rect(a, b, mtv);
    }
    if (a.kind == ShapeKind::CIRCLE && b.kind == ShapeKind::CIRCLE) {
        return overlap_circle_circle(a, b, mtv);
    }
    if (a.kind == ShapeKind::CIRCLE) return overlap_circle_rect(a, b, mtv);

    // b is the circle: run it the other way and flip the push, so that the MTV
    // still points at `a`.
    Vector2 flipped{};
    if (!overlap_circle_rect(b, a, &flipped)) return false;
    *mtv = Vector2{ -flipped.x, -flipped.y };
    return true;
}

// ---------------------------------------------------------------------------
// Rays
// ---------------------------------------------------------------------------

// The normal of a ray that starts inside what it hits: it crossed no surface, and
// back down the ray is the only answer that is not a lie.
Vector2 back_down(const Vector2 d) {
    const float len = std::sqrt(d.x * d.x + d.y * d.y);
    return len > NEAR_ZERO ? Vector2{ -d.x / len, -d.y / len } : Vector2{ 0, -1 };
}

// Slab method. `t` comes back in [0,1] along from->to, and the normal is the
// face that was entered.
bool ray_rect(Vector2 from, Vector2 to, const Placed &box, float *t, Vector2 *normal) {
    const Vector2 d{ to.x - from.x, to.y - from.y };
    const float min_x = box.centre.x - box.half.x;
    const float max_x = box.centre.x + box.half.x;
    const float min_y = box.centre.y - box.half.y;
    const float max_y = box.centre.y + box.half.y;

    float near = 0;
    float far = 1;
    Vector2 axis{ 0, 0 };

    // x, then y, written out rather than looped: a Vector2 has named members
    // and indexing one through a cast is exactly the sort of cleverness that
    // stops compiling on a target nobody is looking at.
    for (int i = 0; i < 2; ++i) {
        const float origin = i == 0 ? from.x : from.y;
        const float dir = i == 0 ? d.x : d.y;
        const float lo = i == 0 ? min_x : min_y;
        const float hi = i == 0 ? max_x : max_y;

        if (dir > -NEAR_ZERO && dir < NEAR_ZERO) {
            // Parallel to this pair of faces: either inside the slab for the
            // whole ray, or never.
            if (origin < lo || origin > hi) return false;
            continue;
        }
        float t0 = (lo - origin) / dir;
        float t1 = (hi - origin) / dir;
        Vector2 n0 = i == 0 ? Vector2{ -1, 0 } : Vector2{ 0, -1 };
        if (t0 > t1) {
            const float swap = t0;
            t0 = t1;
            t1 = swap;
            n0 = i == 0 ? Vector2{ 1, 0 } : Vector2{ 0, 1 };
        }
        if (t0 > near) {
            near = t0;
            axis = n0;
        }
        if (t1 < far) far = t1;
        if (near > far) return false;
    }

    *t = near;
    // Starting inside gives near == 0 and no face was crossed.
    if (axis.x == 0 && axis.y == 0) axis = back_down(d);
    *normal = axis;
    return true;
}

// In double, from the point of the line nearest the centre. The quadratic in
// float lost both ends of the range a scene can hold: a circle 10^20 units wide
// squared to infinity, inf / inf made t a NaN, and `hit < 0 || hit > 1` let the
// NaN through as a hit (nightly finding #73); and a ray two billion units long
// passing 434 units from a disc 2 units wide came out as a hit, because b * b
// and 4 * a * c agreed to the seven digits a float keeps and their difference
// was noise (#64). From the nearest point, the gap between the radius and the line
// is r^2 - |p|^2 with p about the size of the distance itself, and a float's
// whole range squared is well inside a double's.
bool ray_circle(Vector2 from, Vector2 to, const Placed &circle, float *t,
                Vector2 *normal) {
    const double dx = static_cast<double>(to.x) - from.x;
    const double dy = static_cast<double>(to.y) - from.y;
    const double mx = static_cast<double>(from.x) - circle.centre.x;
    const double my = static_cast<double>(from.y) - circle.centre.y;
    const double a = (dx * dx) + (dy * dy);
    const double radius = circle.radius;
    // From inside, or from the edge, it hits at once, as it does from inside a
    // box: what the ray starts in is the nearest thing there is. Found where the
    // ray leaves instead, a disc somebody stood in was behind everything in it,
    // and one the ray ended in was not there at all.
    if ((mx * mx) + (my * my) <= radius * radius) {
        *t = 0;
        *normal = back_down(Vector2{ to.x - from.x, to.y - from.y });
        return true;
    }
    // Written so a NaN fails each test from here on: `!(x >= 0)`, never `x < 0`.
    if (!(a >= NEAR_ZERO)) return false;

    const double along = -((mx * dx) + (my * dy)) / a; // t of the nearest point
    const double px = mx + (dx * along);
    const double py = my + (dy * along);
    const double gap = (radius * radius) - ((px * px) + (py * py));
    if (!(gap >= 0)) return false;

    // Where it goes in, half a chord before the nearest point, in t. Behind the
    // origin for a disc the ray leaves behind.
    const double hit = along - std::sqrt(gap / a);
    if (!(hit >= 0) || !(hit <= 1)) return false;

    *t = static_cast<float>(hit);
    const double nx = mx + (dx * hit);
    const double ny = my + (dy * hit);
    const double len = std::sqrt((nx * nx) + (ny * ny));
    *normal = len > NEAR_ZERO
        ? Vector2{ static_cast<float>(nx / len), static_cast<float>(ny / len) }
        : Vector2{ 0, -1 };
    return true;
}

bool ray_shape(Vector2 from, Vector2 to, const Placed &shape, float *t, Vector2 *normal) {
    if (shape.kind == ShapeKind::CIRCLE) return ray_circle(from, to, shape, t, normal);
    if (shape.kind == ShapeKind::RECTANGLE) return ray_rect(from, to, shape, t, normal);
    return false;
}

// ---------------------------------------------------------------------------
// The swept test, and the other half of the answer to tunnelling.
//
// [app] max_delta stops a stalled frame teleporting everything. It does not
// help with the second case, which happens at a perfectly normal frame rate: a
// bullet at 900 u/s moves 15 units a frame, and against a wall 10 units thick
// there is no frame on which the two overlap. The overlap test is never true
// and the bullet goes through.
//
// So a fast mover is tested against the SEGMENT it travelled rather than
// against the box it ended in -- the segment as the OTHER one sees it, because
// that one may have moved too. Two that flew side by side never met, however
// long each one's own way was, and two that crossed did, at a moment when
// neither was where it started or where it ended.
//
// Minkowski: add the two shapes up, and one centre against the sum is the two
// shapes against each other. The sum of any two of ours is a box with round
// corners -- no radius for two boxes, no box for two circles -- so this one test
// is exact for all of them.
//
// In double: a way is a difference of two places the size of the world, and
// what is left of it has to say which side of a wall something is on.
// ---------------------------------------------------------------------------

struct Point {
    double x = 0;
    double y = 0;
};

double dot(const Point a, const Point b) { return (a.x * b.x) + (a.y * b.y); }

// Where one centre may not be, seen from the other, if the two are not to touch.
struct Sum {
    double half_x = 0;
    double half_y = 0;
    double radius = 0;
};

void add_to(Sum &sum, const Placed &shape) {
    if (shape.kind == ShapeKind::CIRCLE) {
        sum.radius += shape.radius;
    } else {
        sum.half_x += shape.half.x;
        sum.half_y += shape.half.y;
    }
}

// One centre going past the other in a straight line.
struct Way {
    Point from;
    Point by;
};

// A contact: the share of the way done when it begins, and the way out of it,
// from the second shape towards the first.
struct Contact {
    double at = 0;
    Point normal;
};

// The point of a sum's box nearest to `p`.
Point nearest_of(const Sum &sum, const Point p) {
    return Point{ std::clamp(p.x, -sum.half_x, sum.half_x),
                  std::clamp(p.y, -sum.half_y, sum.half_y) };
}

bool within(const Sum &sum, const Point p) {
    if (std::fabs(p.x) < sum.half_x && std::fabs(p.y) < sum.half_y) return true;
    const Point near = nearest_of(sum, p);
    const Point out{ p.x - near.x, p.y - near.y };
    return dot(out, out) < sum.radius * sum.radius;
}

// The share of the way at which it goes into a box around the origin, if it
// does. Along a face, or up to it and no further, is not into.
std::optional<double> into_box(const Way &way, const double half_x, const double half_y) {
    double in = 0;
    double out = 1;
    const auto crosses = [&in, &out](const double from, const double by,
                                     const double half) {
        if (by == 0) return std::fabs(from) < half;
        const double side = by > 0 ? half : -half;
        in = std::max(in, (-side - from) / by);
        out = std::min(out, (side - from) / by);
        return in < out;
    };
    if (!crosses(way.from.x, way.by.x, half_x)) return std::nullopt;
    if (!crosses(way.from.y, way.by.y, half_y)) return std::nullopt;
    return in;
}

// The same, of a disc.
std::optional<double> into_disc(const Way &way, const Point centre, const double radius) {
    const double length2 = dot(way.by, way.by);
    if (!(length2 > 0)) return std::nullopt;
    const Point from{ way.from.x - centre.x, way.from.y - centre.y };
    const double nearest = -dot(from, way.by) / length2;
    const Point there{ from.x + (way.by.x * nearest), from.y + (way.by.y * nearest) };
    const double gap = (radius * radius) - dot(there, there);
    if (!(gap > 0)) return std::nullopt;
    const double half = std::sqrt(gap / length2);
    if (nearest + half <= 0 || nearest - half >= 1) return std::nullopt;
    return std::max(nearest - half, 0.0);
}

// The same, of a sum. One with round corners is two boxes and a disc in each
// corner, and it is gone into where the first of them is.
std::optional<double> into(const Sum &sum, const Way &way) {
    if (!(sum.radius > 0)) return into_box(way, sum.half_x, sum.half_y);
    std::optional<double> first;
    const auto sooner = [&first](const std::optional<double> at) {
        if (at && (!first || *at < *first)) first = at;
    };
    if (sum.half_y > 0) sooner(into_box(way, sum.half_x + sum.radius, sum.half_y));
    if (sum.half_x > 0) sooner(into_box(way, sum.half_x, sum.half_y + sum.radius));
    for (const double side_x : { 1.0, -1.0 }) {
        for (const double side_y : { 1.0, -1.0 }) {
            sooner(into_disc(way, Point{ side_x * sum.half_x, side_y * sum.half_y },
                             sum.radius));
            if (sum.half_y == 0) break; // both of them are this one
        }
        if (sum.half_x == 0) break;
    }
    return first;
}

// How deep two shapes may be in each other and still be only touching: a
// thousandth of a unit, or what a float loses out where they are. What was put
// back against a wall is against it, on whichever side of the last bit it came
// to rest -- and never more than an eighth of the thinner shape.
double slack_of(const Sum &sum, const Way &way, const double farthest) {
    constexpr double UNIT = 1e-3;
    constexpr double SHARE = 1e-6; // some sixteen of a float's steps
    const double reach = farthest + std::fabs(way.by.x) + std::fabs(way.by.y);
    const double thin = sum.radius > 0 ? sum.radius : std::min(sum.half_x, sum.half_y);
    return std::min(std::max(UNIT, SHARE * reach), thin / 8);
}

// When a centre going `way` past the other brings the two shapes together, and
// which way is out. Nothing for two that are in each other as it begins: what
// is there to say of those is the overlap test's, and stopping one of them where
// it is would hold a bullet in the muzzle it was spawned in for ever. Nothing,
// either, for two that only slide along each other, or meet at an edge and go
// no further.
//
// Two that TOUCH as it begins are not in each other: they meet at once if they
// go on into each other -- a box pushed against a wall it is already against --
// and never if they do not.
std::optional<Contact> meet(const Sum &sum, const Way &way, const double slack) {
    // Into each other is past the slack. The shapes themselves meet a hair
    // sooner, and that is the moment it is about.
    Sum core = sum;
    if (sum.radius > 0) {
        core.radius -= slack;
    } else {
        core.half_x -= slack;
        core.half_y -= slack;
    }
    if (within(core, way.from)) return std::nullopt;
    const std::optional<double> deep = into(core, way);
    if (!deep) return std::nullopt;

    Contact contact;
    if (sum.radius > 0) {
        contact.at = within(sum, way.from) ? 0.0 : into(sum, way).value_or(*deep);
        const Point there{ way.from.x + (way.by.x * contact.at),
                           way.from.y + (way.by.y * contact.at) };
        const Point near = nearest_of(sum, there);
        const Point out{ there.x - near.x, there.y - near.y };
        const double length = std::sqrt(dot(out, out));
        contact.normal =
            length > 0 ? Point{ out.x / length, out.y / length } : Point{ 0, -1 };
        return contact;
    }
    // Two boxes meet at the face the core is gone into by, which is the last of
    // the two to be crossed.
    const auto reached = [](const double from, const double by, const double half) {
        return by == 0 ? -std::numeric_limits<double>::infinity()
                       : ((by > 0 ? -half : half) - from) / by;
    };
    const bool by_x = reached(way.from.x, way.by.x, core.half_x) >=
        reached(way.from.y, way.by.y, core.half_y);
    contact.at = std::max(by_x ? reached(way.from.x, way.by.x, sum.half_x)
                               : reached(way.from.y, way.by.y, sum.half_y),
                          0.0);
    contact.normal = by_x ? Point{ way.by.x > 0 ? -1.0 : 1.0, 0 }
                          : Point{ 0, way.by.y > 0 ? -1.0 : 1.0 };
    return contact;
}

// ---------------------------------------------------------------------------
// The broad phase: a uniform grid.
//
// With three hundred objects the difference against the O(n^2) loop is already
// visible, and the grid is forty lines. It has to be CONSERVATIVE -- every
// pair that really overlaps must reach the narrow phase -- and
// tests/collision_test.cpp proves that the hard way, by running both over a
// thousand random objects and comparing the sets.
// ---------------------------------------------------------------------------

struct Entry {
    Object *object = nullptr;
    Placed shape;
    Rectangle swept; // where it ended, and where it began too in a step that sweeps
    Vector2 from{}; // where its centre was before this frame's integration
    // The share of the step it was there for: less than all of it for one that
    // left its bounds and is discarded for it (Edge::DESTROY).
    float until = 1;
    bool moved_fast = false;
};

struct Pair {
    int a = 0;
    int b = 0;
};

// Which cells a box covers, first to last on each axis.
struct CellSpan {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

// FLAT, and that is the whole of what changed here: it used to be a
// vector-of-vectors, `assign`ed to as many empty vectors as there were cells
// every time it was built -- up to a million of them -- with a heap allocation
// behind the first push_back into each non-empty one. 2 000 small objects
// spread over a level clamp the cell to its floor and ask for a quarter of a
// million buckets: six megabytes of assign and two thousand mallocs before any
// collision work happens, every frame, and again for every single raycast.
//
// Two integer arrays and a counting sort do the same job with no per-cell
// allocation: `starts` holds where each cell's run of items begins (cells + 1
// entries, so a cell's run is starts[c]..starts[c+1]) and `items` holds the
// entry indices, sorted by cell. Both live in the scratch below and are
// cleared rather than freed, so a steady scene allocates nothing at all.
struct Grid {
    float cell = 64;
    int min_x = 0;
    int min_y = 0;
    int cols = 1;
    int rows = 1;
    std::vector<int> starts;
    std::vector<int> items;
    std::vector<CellSpan> spans; // each entry's, while the grid is built

    int index_of(int cx, int cy) const { return (cy - min_y) * cols + (cx - min_x); }
    int cell_count() const { return cols * rows; }
    bool empty() const { return starts.empty(); }
    void clear() {
        starts.clear();
        items.clear();
        cols = 0;
        rows = 0;
    }
};

// floor(v / cell) as an int -- or nothing, when it is not one: a NaN, an
// infinity, or a cell past int's range. Casting any of those to int is
// undefined behaviour (UBSan's float-cast-overflow), and the grid did it with
// whatever position an object had: a NaN among finite objects came back as
// INT_MIN on x86, and the cell index made from it wrote outside the grid.
std::optional<int> cell_floor(float v, float cell) {
    const float f = std::floor(v / cell);
    // 2^31 is a float and INT_MAX is not: [-2^31, 2^31) is int's range exactly.
    constexpr float END = 2147483648.0f;
    const bool in_range = f >= -END && f < END; // false for a NaN, too
    if (!in_range) return std::nullopt;
    return static_cast<int>(f);
}

// THE broad-phase index: every object of one scene that has a shape, placed,
// with the grid over them. One per world version, shared by the collision pass
// and by every raycast in it -- which is what rmp/object.h has always said a
// raycast is ("it walks the GRID, not the list ... nearly free precisely
// BECAUSE the grid is already there for the collision pass") and what this file
// did not do: it built a whole new one, from a fresh copy of the object list,
// for every single ray. One ray over a 500-object scene cost as much as the
// entire collision pass, and a platformer issues one per character per frame.
//
// What makes sharing safe is world_version(): the framework bumps it on every
// spawn, every destroy, the collect, a scene release, and at the top of every
// update and collision pass. So the index is rebuilt the moment anything the
// framework can see has changed, and a raycast inside a _collision -- which the
// header promises works -- sees the positions that pass resolved.
//
// What it cannot see is a position written by hand with no pass in between.
// Such a ray answers from the start of the current pass, which is what a
// physics engine with a stepped world does and is the price of the grid being
// shared at all. Any spawn, destroy or frame boundary makes it current again.
//
// =============================================================================
// CRITICAL -- OPTIMISED (src/rmp/CLAUDE.md, "The index and its grid"): the
// ENTRIES are the snapshot, taken at the first index_for() of a version -- at
// the top of the collision pass -- and the rmp/object.h block above RayQuery
// promises a ray exactly that snapshot. The GRID is only a function of the
// entries, so it is built the first time something walks it (built_grid():
// candidate_pairs() when some pair can meet, a raycast) and not before. A
// scene whose layers meet no mask -- ten thousand squares at mask 0 -- never
// builds it at all. Never build the ENTRIES lazily: a ray after the pass
// would see positions written since, which the header says it does not.
// =============================================================================
struct Index {
    const Scene *scene = nullptr;
    unsigned version = 0;
    bool built = false;
    bool grid_built = false; // the grid is of these entries (built_grid())
    // Something moved further than an overlap test can see, or left on its way:
    // the pass has a step to play through (play()), and not only an end to look at.
    bool sweeps = false;
    std::vector<Entry> entries;
    Grid grid;
    std::vector<int> cursor; // the counting sort's write head per cell
};

// The broad phase: the index, and scratch for the two walks over it. Separate
// scratch, because a raycast may be issued from inside a _collision callback
// and the collision pass must not have its own working memory rewritten
// underneath it. The dot at every use says "file state".
struct {
    Index index;
    std::vector<Pair> pairs;
    std::vector<int> candidates;
    std::size_t handed_over = 0; // the pairs candidate_pairs() last gave, for a test
    // candidate_pairs()' scratch: who can meet anybody at all, and the pairs
    // put in order by their first object. See order_pairs().
    std::vector<unsigned char> active;
    std::vector<int> firsts;
    std::vector<Pair> ordered;
} broad;

std::optional<CellSpan> span_of(float left, float top, float right, float bottom,
                                float cell) {
    const std::optional<int> x0 = cell_floor(left, cell);
    const std::optional<int> y0 = cell_floor(top, cell);
    const std::optional<int> x1 = cell_floor(right, cell);
    const std::optional<int> y1 = cell_floor(bottom, cell);
    if (!x0 || !y0 || !x1 || !y1) return std::nullopt;
    return CellSpan{ *x0, *y0, *x1, *y1 };
}

std::optional<CellSpan> span_of(const Rectangle &box, float cell) {
    return span_of(box.x, box.y, box.x + box.width, box.y + box.height, cell);
}

void build_grid(const std::vector<Entry> &entries, Grid *grid, std::vector<int> *cursor) {
    grid->clear();
    if (entries.empty()) return;

    // The cell is the size of the average object, which is the choice that
    // keeps both failure modes away: cells much smaller than the objects put
    // every object in dozens of buckets, and cells much larger put every object
    // in one.
    float total = 0;
    for (const Entry &e : entries) {
        total += (e.swept.width > e.swept.height ? e.swept.width : e.swept.height);
    }
    grid->cell = clampf(total / static_cast<float>(entries.size()), 8.0f, 2048.0f);

    // The grid is sized to the OBJECTS and not to the world. A level four
    // thousand units across with two thousand four-unit objects in it wants a
    // cell of 8 by the rule above, which is 250 000 cells for 2 000 things --
    // and the cost of a cell is paid whether or not anything is in it. Doubling
    // the cell quarters the count, so a few steps bring any world within a
    // budget proportional to what is actually in it, and the broad phase stays
    // a broad phase instead of falling back to the O(n^2) loop on exactly the
    // scenes that need it most.
    //
    // The grid is the span of the entries' own cells, so every entry's cells
    // are inside it by construction: a cell outside would be a write outside.
    // Every entry's shape is a finite box (index_for leaves out the rest), but
    // a swept one can run past FLT_MAX from a previous position near it, and
    // a world can spread past what an int counts in cells even at the largest
    // cell: neither has cells, and the grid cannot describe it.
    const auto budget = static_cast<std::int64_t>(entries.size()) * 4 + 1024;
    std::vector<CellSpan> &spans = grid->spans;
    bool fits = false;
    for (int step = 0; step < 64 && !fits; ++step) {
        spans.clear();
        CellSpan all = { INT_MAX, INT_MAX, INT_MIN, INT_MIN };
        for (const Entry &e : entries) {
            const std::optional<CellSpan> s = span_of(e.swept, grid->cell);
            if (!s) break;
            spans.push_back(*s);
            all = CellSpan{ std::min(all.x0, s->x0), std::min(all.y0, s->y0),
                            std::max(all.x1, s->x1), std::max(all.y1, s->y1) };
        }
        if (spans.size() == entries.size()) {
            const std::int64_t cols = std::int64_t{ all.x1 } - all.x0 + 1;
            const std::int64_t rows = std::int64_t{ all.y1 } - all.y0 + 1;
            // Divided, not multiplied: two counts near 2^32 overflow 64 bits.
            if (cols <= budget && rows <= budget / cols) {
                grid->min_x = all.x0;
                grid->min_y = all.y0;
                grid->cols = static_cast<int>(cols);
                grid->rows = static_cast<int>(rows);
                fits = true;
            }
        }
        if (!fits) grid->cell *= 2;
    }

    // Nothing the doublings could bring within budget: the grid says so by
    // staying empty, and the caller falls back to the loop it is an
    // optimisation of, which is correct however strange the input is.
    if (!fits) {
        grid->clear();
        return;
    }
    const auto total_cells = static_cast<std::int64_t>(grid->cols) * grid->rows;

    // Counting sort, two passes. First how many entries each cell holds...
    const auto cells = static_cast<std::size_t>(total_cells);
    grid->starts.assign(cells + 1, 0);
    std::int64_t total_items = 0;
    for (const CellSpan &s : spans) {
        for (int cy = s.y0; cy <= s.y1; ++cy) {
            for (int cx = s.x0; cx <= s.x1; ++cx) {
                ++grid->starts[static_cast<std::size_t>(grid->index_of(cx, cy)) + 1];
                ++total_items;
            }
        }
    }
    // ...then where each cell's run begins, and then the entries themselves.
    for (std::size_t c = 0; c < cells; ++c) grid->starts[c + 1] += grid->starts[c];
    grid->items.assign(static_cast<std::size_t>(total_items), 0);
    *cursor = grid->starts;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const CellSpan &s = spans[i];
        for (int cy = s.y0; cy <= s.y1; ++cy) {
            for (int cx = s.x0; cx <= s.x1; ++cx) {
                const auto c = static_cast<std::size_t>(grid->index_of(cx, cy));
                grid->items[static_cast<std::size_t>((*cursor)[c])] = static_cast<int>(i);
                ++(*cursor)[c];
            }
        }
    }
    // Each head has come to where the next cell starts, which its own count said.
    RMP_INVARIANT(
        std::equal(cursor->begin(), cursor->end() - 1, grid->starts.begin() + 1),
        "a cell holds as many as were counted for it");
}

// Two objects interact when either one's mask touches the other's layer.
bool layers_interact(const Object &a, const Object &b) {
    return (a.collision_mask & b.collision_layer) != 0 ||
        (b.collision_mask & a.collision_layer) != 0;
}

// =============================================================================
// CRITICAL -- OPTIMISED CODE, READ src/rmp/CLAUDE.md ("The collision pass")
// BEFORE CHANGING ANYTHING FROM HERE TO THE END OF candidate_pairs().
//
// A pair is handed to detect() only when detect() would do something with it:
// would_meet() is EXACTLY the two checks detect()'s loop starts with, in the
// same order, so filtering here changes nothing but how many pairs get sorted.
// With ten thousand objects whose masks are 0 the grid made and sorted every
// pair that shared a cell and detect() threw every one away -- 4 200
// instructions an object a frame, most of rmp's overhead over raylib.
//
// WARNING: if detect() ever acts on a pair before those two checks (counts it,
// reports it, calls anything), would_meet() must stop filtering on what comes
// after that. And it must stay a pure function of the two entries: the grid's
// result has to be the O(n^2) loop's, pair for pair and IN ORDER, which
// "the grid hands the pairs over in the loop's order" (collision_test.cpp) and
// the property "the grid is the O(n^2) loop" hold.
// =============================================================================
bool would_meet(const Entry &a, const Entry &b) {
    return layers_interact(*a.object, *b.object) && boxes_overlap(a.swept, b.swept);
}

// CRITICAL: the order the loop hands the pairs over -- by the first object, then
// by the second -- in O(pairs + objects) instead of a comparison sort's
// O(pairs log pairs): a counting sort on `a`, then each run of one `a` put in
// order by `b` (a few pairs, an object's neighbours). The callbacks run in this
// order, so it is behaviour, not a detail: the result must be EXACTLY what
// std::ranges::sort by (a, b) gives, which is unique because no pair is handed
// over twice (the corner-cell rule above). "the pairs come out in (a, b) order"
// (collision_test.cpp) compares the two on random pair lists.
void order_pairs(std::vector<Pair> &pairs, int objects) {
    if (pairs.size() < 2) return;
    std::vector<int> &firsts = broad.firsts;
    firsts.assign(static_cast<std::size_t>(objects) + 1, 0);
    for (const Pair &p : pairs) ++firsts[static_cast<std::size_t>(p.a) + 1];
    for (std::size_t i = 1; i < firsts.size(); ++i) firsts[i] += firsts[i - 1];
    std::vector<Pair> &ordered = broad.ordered;
    ordered.resize(pairs.size());
    // firsts[a] is the write head of a's run while placing, and the start of
    // a+1's run afterwards: placing walks it forward exactly once per pair.
    for (const Pair &p : pairs) {
        ordered[static_cast<std::size_t>(firsts[static_cast<std::size_t>(p.a)]++)] = p;
    }
    std::size_t from = 0;
    for (int a = 0; a < objects; ++a) {
        const auto to = static_cast<std::size_t>(firsts[static_cast<std::size_t>(a)]);
        if (to - from > 1) {
            std::sort(ordered.begin() + static_cast<std::ptrdiff_t>(from),
                      ordered.begin() + static_cast<std::ptrdiff_t>(to),
                      [](const Pair &x, const Pair &y) { return x.b < y.b; });
        }
        from = to;
    }
    pairs.swap(ordered);
}

// RMP_COVERAGE_OFF(an invariant's: off where the tests are measured)
// Each pair's first before its second, both of them there, and the pairs as a sort by
// (a, b) puts them with none of them twice. An invariant's.
[[maybe_unused]] bool in_order(const std::vector<Pair> &pairs, const int objects) {
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        const Pair &p = pairs[i];
        if (p.a < 0 || p.a >= p.b || p.b >= objects) return false;
        if (i == 0) continue;
        const Pair &before = pairs[i - 1];
        if (before.a > p.a || (before.a == p.a && before.b >= p.b)) return false;
    }
    return true;
}
// RMP_COVERAGE_ON

// Who can meet anybody at all: an object whose mask touches no layer in the
// scene, and whose layer no mask in it touches, takes part in no pair. The
// unions count each object's own layer and mask too, so they only ever let
// one too many through -- would_meet() still decides every pair. Read from
// the objects as they are NOW, like layers_interact(): the entries are a
// snapshot of where things are, never of their layers.
struct Unions {
    unsigned layers = 0;
    unsigned masks = 0;
    // No layer in the scene is touched by any mask in it: no pair can meet.
    bool none_meet() const { return (layers & masks) == 0; }
};

Unions unions_of(const std::vector<Entry> &entries) {
    Unions u;
    for (const Entry &e : entries) {
        u.layers |= e.object->collision_layer;
        u.masks |= e.object->collision_mask;
    }
    return u;
}

void candidate_pairs(const std::vector<Entry> &entries, const Grid &grid,
                     const Unions &unions, std::vector<Pair> *out) {
    out->clear();
    const int n = static_cast<int>(entries.size());
    const int cells = grid.cell_count();

    // Skipped without looking at its neighbours: see Unions.
    const unsigned any_layer = unions.layers;
    const unsigned any_mask = unions.masks;
    std::vector<unsigned char> &active = broad.active;
    active.assign(entries.size(), 0);
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const Object &o = *entries[i].object;
        active[i] =
            (o.collision_mask & any_layer) != 0 || (o.collision_layer & any_mask) != 0
            ? 1
            : 0;
    }
    const auto meets = [&](int a, int b) {
        return active[static_cast<std::size_t>(a)] != 0 &&
            active[static_cast<std::size_t>(b)] != 0 &&
            would_meet(entries[static_cast<std::size_t>(a)],
                       entries[static_cast<std::size_t>(b)]);
    };

    // What the cells would hand over, each cell's every pair. Many objects
    // sharing many cells -- a volley of bullets whose sweeps cross the whole
    // grid -- made that the number of pairs TIMES the cells they share: 164
    // objects gave 20 million candidates a frame, for 13 366 pairs there are,
    // and the nightly's property sat an hour in one sort. Past every pair, the
    // grid is no optimisation, and the loop it is one of costs less.
    std::int64_t in_cells = 0;
    if (!grid.empty()) {
        for (int c = 0; c < cells; ++c) {
            const std::int64_t k = grid.starts[static_cast<std::size_t>(c) + 1] -
                grid.starts[static_cast<std::size_t>(c)];
            in_cells += k * (k - 1) / 2;
        }
    }
    const std::int64_t every_pair = std::int64_t{ n } * (n - 1) / 2;

    if (grid.empty() || in_cells > every_pair) {
        // No grid: either nothing to do, or a world the cells could not
        // describe -- or one they describe at a greater cost than this. Every
        // pair, which is correct and is what the grid is an optimisation of,
        // and already in the order the grid's are sorted into below.
        for (int i = 0; i < n; ++i) {
            if (active[static_cast<std::size_t>(i)] == 0) continue;
            for (int j = i + 1; j < n; ++j) {
                if (meets(i, j)) out->push_back(Pair{ i, j });
            }
        }
        broad.handed_over = out->size();
        return;
    }
    for (int c = 0; c < cells; ++c) {
        const int cx = grid.min_x + c % grid.cols;
        const int cy = grid.min_y + c / grid.cols;
        const auto from =
            static_cast<std::size_t>(grid.starts[static_cast<std::size_t>(c)]);
        const auto to =
            static_cast<std::size_t>(grid.starts[static_cast<std::size_t>(c) + 1]);
        for (std::size_t i = from; i < to; ++i) {
            if (active[static_cast<std::size_t>(grid.items[i])] == 0) continue;
            for (std::size_t j = i + 1; j < to; ++j) {
                const int a = std::min(grid.items[i], grid.items[j]);
                const int b = std::max(grid.items[i], grid.items[j]);
                // An object spanning several cells meets the same neighbour
                // in each of them. The pair is handed over once, by the first
                // cell the two share: the corner of their spans' overlap.
                const CellSpan &sa = grid.spans[static_cast<std::size_t>(a)];
                const CellSpan &sb = grid.spans[static_cast<std::size_t>(b)];
                if (cx != std::max(sa.x0, sb.x0) || cy != std::max(sa.y0, sb.y0))
                    continue;
                if (!meets(a, b)) continue;
                out->push_back(Pair{ a, b });
            }
        }
    }
    // In order, so the order is the loop's whatever the cells: the differential
    // test compares this against the O(n^2) loop, the callbacks run in this
    // order, and an order made by the cells would move with the cell size.
    order_pairs(*out, n);
    RMP_INVARIANT(in_order(*out, n), "the pairs are in order, and each is there once");
    broad.handed_over = out->size();
}

// What one touching pair amounts to. Detection produces these and changes
// nothing; resolution applies them afterwards.
//
// Splitting the two is not tidiness. Resolving as each pair is found makes the
// result depend on the ORDER the pairs came out in, which is the one thing a
// broad phase is allowed to change -- and then the grid and the O(n^2) loop can
// disagree while both being right, and the differential test in
// tests/collision_test.cpp could not exist. Detecting first makes the pair set
// a pure function of the world.
struct Touch {
    Object *a = nullptr;
    Object *b = nullptr;
    Vector2 mtv{};
    double when = 0; // of the step: what a fast one met first is told first
};

// A fast solid that something stopped, where that left it, and where it was when
// it did, which it may have gone on from along a face.
struct Settled {
    Object *object = nullptr;
    Vector2 position{};
    Vector2 stopped_at{};
};

struct Found {
    std::vector<Touch> touching;
    std::vector<Settled> settled;
};

// The room of the last pass's contacts, for the next one's: a crowd that touches every
// frame asks for no memory in any of them. Nobody reads what is in it, and a pass takes
// it away while it uses it, for the game's code runs in the middle of one.
struct {
    std::vector<Touch> touching;
} spare;

// Build the index for one scene, or hand back the one that is already current.
// Everything that walks the world in this file goes through here. The entries
// only: the grid over them is built_grid()'s (see Index).
const Index &index_for(const Scene &scene) {
    if (broad.index.built && broad.index.scene == &scene &&
        broad.index.version == objects::detail::world_version()) {
        return broad.index;
    }

    broad.index.scene = &scene;
    broad.index.version = objects::detail::world_version();
    broad.index.built = true;
    broad.index.grid_built = false;
    broad.index.sweeps = false;

    std::vector<Entry> &entries = broad.index.entries;
    entries.clear();
    // The scene's own list, read in place: nothing in this loop runs the game's
    // code, spawns or destroys, so nothing can move it underneath. A copy of it
    // (live_objects()) was a vector of every object allocated and freed for each
    // pass.
    for (const unsigned slot : objects::detail::scene_indices(scene)) {
        const Ref<Object> live = objects::detail::live_object(slot);
        if (!live) continue;
        Object &object = *live;
        Entry e;
        e.object = &object;
        e.shape = placed_of(object);
        if (e.shape.kind == ShapeKind::NONE) continue; // nothing to collide with
        // The centre moves with the position, so the old centre is the new one
        // minus however far the position travelled.
        const Vector2 was = Storage::previous_position(object);
        e.from = Vector2{ e.shape.centre.x - (object.position.x - was.x),
                          e.shape.centre.y - (object.position.y - was.y) };
        // From somewhere no float can say -- a NaN position the game has
        // since written over -- is a teleport, and a teleport is not a sweep.
        if (!finite(e.from)) e.from = e.shape.centre;
        const Rectangle now = aabb_of(e.shape);

        // "Fast" is more than half its own smaller dimension in one step, which
        // is exactly the threshold at which an overlap test starts being able
        // to miss.
        const float travel_x = e.shape.centre.x - e.from.x;
        const float travel_y = e.shape.centre.y - e.from.y;
        const float travel2 = travel_x * travel_x + travel_y * travel_y;
        const float smaller = now.width < now.height ? now.width : now.height;
        e.moved_fast = travel2 > (smaller * smaller) / 4;
        if (const std::optional<float> left = Storage::left_at(object)) {
            RMP_INVARIANT(*left >= 0 && *left < 1, "what left did so within the step");
            e.until = *left;
            e.moved_fast = true;
        }
        broad.index.sweeps = broad.index.sweeps || e.moved_fast || e.until < 1;

        e.swept = now;
        entries.push_back(e);
    }
    // WARNING (src/rmp/CLAUDE.md, "The collision pass"): of ALL of them, and not of
    // the fast ones. A step with one of those is played on both ways of a pair, and
    // a slow one looked for where it ended alone was not found by what had just
    // crossed the place it began in.
    if (broad.index.sweeps) {
        for (Entry &e : entries) {
            Placed start = e.shape;
            start.centre = e.from;
            e.swept = merge(e.swept, aabb_of(start));
        }
    }
    return broad.index;
}

// The grid over the current index's entries, built the first time it is asked
// for: a function of the entries alone, so building it later changes nothing
// but whether it is built at all (see Index).
const Grid &built_grid() {
    if (!broad.index.grid_built) {
        build_grid(broad.index.entries, &broad.index.grid, &broad.index.cursor);
        broad.index.grid_built = true;
    }
    return broad.index.grid;
}

// ---------------------------------------------------------------------------
// The step, played through.
//
// Every contact of a fast solid used to work out a stop of its own, on the way
// the mover had MEANT to go, and the last one written won: a box shot at two
// walls came to rest at the far one whenever that was the one spawned last. But
// what is behind the first wall is never reached, so it is no contact at all.
//
// So the contacts of the solids are taken in the order they happen. Whoever goes
// into the soonest one goes on without that part of its motion, and whatever it
// was going to meet later is asked about again, on the way it has left. The part
// ALONG a face stays, as it does for a slow box and for the velocity (collide(),
// below), or a runner would stop at every block of a floor it runs over. A
// corner and a round one have no face to go along: they stop it where it is.
//
// An immovable one is not stopped by anything. What it runs into, it carries.
//
// The way of everything else is straight, so what is not solid is asked about
// last, against the ways as they turned out: a coin behind the wall that stopped
// the player was not picked up.
// ---------------------------------------------------------------------------

// A straight stretch of a way: at `at` when `since` of the step is gone, going
// `by` in a whole one.
struct Leg {
    double since = 0;
    Point at;
    Point by;
};

// The most turns a way takes in one step. Two faces stop anything and a round one
// stops it alone, so this is for what is carried from one into the next; the last
// is a stop, and what still goes into that is a crush, which the overlap at the
// end of the step shows.
constexpr std::size_t MOST_TURNS = 6;

using Turned = rmp::container::FixedVector<Leg, MOST_TURNS + 1>;

struct Meeting {
    double when = 0;
    Point normal; // the way out, towards the pair's first
    double slack = 0; // how deep is only touching, for this pair
    double tie = 0; // how much later is still the same moment
};

// A pair of solids that can stop one another.
struct Stop {
    std::size_t pair = 0; // its place in `broad.pairs`
    std::optional<Meeting> next; // on the ways as they are now
    std::optional<Meeting> met; // the last time they did
};

struct Coming {
    double when = 0;
    std::size_t stop = 0;
    // How many legs the two ways had: with more by now, this is out of date.
    std::size_t legs = 0;
};

// The step's scratch, as `broad` is the pairs'. Nothing in it outlives detect().
struct {
    std::vector<int> turned; // each entry's place in `ways`, or -1: it went straight
    std::vector<Turned> ways;
    std::vector<Stop> stops; // in the order of their pairs
    std::vector<Coming> coming; // a heap, the soonest on top
    // Whose stops are whose: entry i's are stops_of[firsts[i]] to
    // stops_of[firsts[i + 1]], like the grid's cells.
    std::vector<std::size_t> firsts;
    std::vector<std::size_t> stops_of;
} this_step;

const Entry &entry_at(const std::vector<Entry> &entries RMP_LIFETIMEBOUND, const int i) {
    return entries[static_cast<std::size_t>(i)];
}

bool went_straight(const int i) {
    return this_step.turned[static_cast<std::size_t>(i)] < 0;
}

Turned &way_of(const int i) {
    return this_step
        .ways[static_cast<std::size_t>(this_step.turned[static_cast<std::size_t>(i)])];
}

std::size_t legs_of(const int i) { return went_straight(i) ? 1 : way_of(i).size(); }

Leg leg_of(const std::vector<Entry> &entries, const int i, const std::size_t which) {
    RMP_INVARIANT(which < legs_of(i), "a leg of a way is one it has");
    if (!went_straight(i)) {
        if (const std::optional<Leg> leg = rmp::detail::at_of(way_of(i), which))
            return *leg;
    }
    const Entry &e = entry_at(entries, i);
    const Point from{ e.from.x, e.from.y };
    return Leg{ .since = 0,
                .at = from,
                .by = { e.shape.centre.x - from.x, e.shape.centre.y - from.y } };
}

// The same stretch from a later moment on.
Leg from(const Leg &leg, const double when) {
    const double gone = when - leg.since;
    return Leg{ .since = when,
                .at = { leg.at.x + (leg.by.x * gone), leg.at.y + (leg.by.y * gone) },
                .by = leg.by };
}

Leg leg_at(const std::vector<Entry> &entries, const int i, const double when) {
    return from(leg_of(entries, i, legs_of(i) - 1), when);
}

// How much of the step it was there for. One that something stopped did not leave
// when it was going to: whether it left at all is asked when the pass is over.
double there_until(const std::vector<Entry> &entries, const int i) {
    return went_straight(i) ? entry_at(entries, i).until : 1.0;
}

// The two going straight from `a.since`, which is `b.since`, until `until`.
std::optional<Meeting> meeting_of(const Placed &shape_a, const Placed &shape_b,
                                  const Leg &a, const Leg &b, const double until) {
    const double left = until - a.since;
    if (!(left > 0)) return std::nullopt;
    Sum sum;
    add_to(sum, shape_a);
    add_to(sum, shape_b);
    const Way way{ .from = { a.at.x - b.at.x, a.at.y - b.at.y },
                   .by = { (a.by.x - b.by.x) * left, (a.by.y - b.by.y) * left } };
    const double farthest = std::max(
        { std::fabs(a.at.x), std::fabs(a.at.y), std::fabs(b.at.x), std::fabs(b.at.y) });
    const double slack = slack_of(sum, way, farthest);
    const std::optional<Contact> contact = meet(sum, way, slack);
    if (!contact) return std::nullopt;
    RMP_INVARIANT(contact->at >= 0 && contact->at <= 1,
                  "two meet on the way, and not before it or after");
    return Meeting{ .when = a.since + (contact->at * left),
                    .normal = contact->normal,
                    .slack = slack,
                    .tie = slack * left / std::sqrt(dot(way.by, way.by)) };
}

void expect(const std::vector<Entry> &entries, const std::vector<Pair> &pairs,
            const std::size_t which, const double since) {
    Stop &stop = this_step.stops[which];
    const Pair &pair = pairs[stop.pair];
    stop.next =
        meeting_of(entry_at(entries, pair.a).shape, entry_at(entries, pair.b).shape,
                   leg_at(entries, pair.a, since), leg_at(entries, pair.b, since),
                   std::min(there_until(entries, pair.a), there_until(entries, pair.b)));
    if (!stop.next) return;
    this_step.coming.push_back(Coming{ .when = stop.next->when,
                                       .stop = which,
                                       .legs = legs_of(pair.a) + legs_of(pair.b) });
    // The first pair first at one moment, whatever the heap's own order is.
    std::ranges::push_heap(this_step.coming, [](const Coming &x, const Coming &y) {
        return x.when != y.when ? x.when > y.when : x.stop > y.stop;
    });
}

// An entry goes on from `now` with `pace` along the normal, where it had `along`.
// False when its way has had all the turns there are.
bool turn(const std::vector<Entry> &entries, const int i, const Leg &now,
          const Point normal, const double along, const double pace) {
    if (went_straight(i)) {
        Turned straight;
        (void)straight.try_push_back(leg_of(entries, i, 0));
        this_step.turned[static_cast<std::size_t>(i)] =
            static_cast<int>(this_step.ways.size());
        this_step.ways.push_back(straight);
    }
    Turned &way = way_of(i);
    if (way.full()) return false;
    Leg next = now;
    if (way.size() + 1 == Turned::capacity()) {
        next.by = {};
    } else if (normal.x == 0 || normal.y == 0) {
        next.by = { now.by.x + (normal.x * (pace - along)),
                    now.by.y + (normal.y * (pace - along)) };
    } else {
        next.by = { normal.x * pace, normal.y * pace };
    }
    RMP_INVARIANT(!way.empty(), "a way that turns has begun");
    return way.try_push_back(next);
}

// The two of a stop have met, and whoever goes into the other stops doing so.
void take_away(const std::vector<Entry> &entries, const std::vector<Pair> &pairs,
               const std::size_t which) {
    const std::optional<Meeting> next = this_step.stops[which].next;
    if (!next) return;
    const Meeting now = *next;
    this_step.stops[which].met = now;
    const Pair pair = pairs[this_step.stops[which].pair];
    const Leg a = leg_at(entries, pair.a, now.when);
    const Leg b = leg_at(entries, pair.b, now.when);
    const bool a_stays = entry_at(entries, pair.a).object->immovable;
    const bool b_stays = entry_at(entries, pair.b).object->immovable;

    // How fast each goes along the normal, which points from b towards a, and the
    // pace they are left with: an immovable one's own; the slower one's when one
    // runs after the other; and none when they run into each other.
    const double a_along = dot(a.by, now.normal);
    const double b_along = dot(b.by, now.normal);
    double pace = 0;
    if (a_stays) {
        pace = a_along;
    } else if (b_stays) {
        pace = b_along;
    } else if ((a_along < 0) == (b_along < 0)) {
        pace = a_along < 0 ? std::max(a_along, b_along) : std::min(a_along, b_along);
    }

    const auto goes_on = [&](const int i, const Leg &leg, const double along) {
        if (!turn(entries, i, leg, now.normal, along, pace)) return;
        const auto first = this_step.firsts[static_cast<std::size_t>(i)];
        const auto last = this_step.firsts[static_cast<std::size_t>(i) + 1];
        for (std::size_t k = first; k < last; ++k) {
            Stop &other = this_step.stops[this_step.stops_of[k]];
            // Two walls in one line are both met, and not only the one that was
            // asked about first: it is against the second too, going nowhere.
            if (other.next && other.next->when <= now.when + other.next->tie)
                other.met = other.next;
            expect(entries, pairs, this_step.stops_of[k], now.when);
        }
    };
    if (!a_stays && a_along < pace) goes_on(pair.a, a, a_along);
    if (!b_stays && b_along > pace) goes_on(pair.b, b, b_along);
}

// Whose stops are whose, by a counting sort.
void sort_stops(const std::vector<Pair> &pairs, const std::size_t entries) {
    this_step.firsts.assign(entries + 1, 0);
    for (const Stop &stop : this_step.stops) {
        ++this_step.firsts[static_cast<std::size_t>(pairs[stop.pair].a) + 1];
        ++this_step.firsts[static_cast<std::size_t>(pairs[stop.pair].b) + 1];
    }
    for (std::size_t i = 1; i < this_step.firsts.size(); ++i)
        this_step.firsts[i] += this_step.firsts[i - 1];
    this_step.stops_of.assign(this_step.stops.size() * 2, 0);
    std::vector<std::size_t> head(this_step.firsts.begin(), this_step.firsts.end() - 1);
    for (std::size_t k = 0; k < this_step.stops.size(); ++k) {
        for (const int i :
             { pairs[this_step.stops[k].pair].a, pairs[this_step.stops[k].pair].b }) {
            this_step.stops_of[head[static_cast<std::size_t>(i)]] = k;
            ++head[static_cast<std::size_t>(i)];
        }
    }
}

void play(const std::vector<Entry> &entries, const std::vector<Pair> &pairs) {
    this_step.turned.assign(entries.size(), -1);
    this_step.ways.clear();
    this_step.stops.clear();
    this_step.coming.clear();
    for (std::size_t k = 0; k < pairs.size(); ++k) {
        const Entry &a = entry_at(entries, pairs[k].a);
        const Entry &b = entry_at(entries, pairs[k].b);
        if (!a.object->solid || !b.object->solid) continue;
        if (a.object->immovable && b.object->immovable) continue;
        if (!a.moved_fast && !b.moved_fast) continue;
        if (would_meet(a, b)) this_step.stops.push_back(Stop{ .pair = k });
    }
    if (this_step.stops.empty()) return;
    sort_stops(pairs, entries.size());
    for (std::size_t k = 0; k < this_step.stops.size(); ++k) expect(entries, pairs, k, 0);
    [[maybe_unused]] double reached = 0; // an invariant's
    while (!this_step.coming.empty()) {
        std::ranges::pop_heap(this_step.coming, [](const Coming &x, const Coming &y) {
            return x.when != y.when ? x.when > y.when : x.stop > y.stop;
        });
        const Coming soonest = this_step.coming.back();
        this_step.coming.pop_back();
        RMP_INVARIANT(soonest.when >= reached, "a step is played forwards");
        reached = soonest.when;
        const Pair &pair = pairs[this_step.stops[soonest.stop].pair];
        if (soonest.legs == legs_of(pair.a) + legs_of(pair.b))
            take_away(entries, pairs, soonest.stop);
    }
}

// The first time two met on the ways as they turned out.
std::optional<Meeting> first_meeting(const std::vector<Entry> &entries,
                                     const Pair &pair) {
    const double until =
        std::min(there_until(entries, pair.a), there_until(entries, pair.b));
    std::size_t at_a = 0;
    std::size_t at_b = 0;
    double now = 0;
    while (now < until) {
        const auto next_leg = [&](const int i, const std::size_t at) {
            return at + 1 < legs_of(i) ? leg_of(entries, i, at + 1).since : until;
        };
        const double a_turns = next_leg(pair.a, at_a);
        const double b_turns = next_leg(pair.b, at_b);
        const double then = std::min({ a_turns, b_turns, until });
        const std::optional<Meeting> met =
            meeting_of(entry_at(entries, pair.a).shape, entry_at(entries, pair.b).shape,
                       from(leg_of(entries, pair.a, at_a), now),
                       from(leg_of(entries, pair.b, at_b), now), then);
        if (met) return met;
        if (then >= until) break;
        if (a_turns <= then) ++at_a;
        if (b_turns <= then) ++at_b;
        now = then;
    }
    return std::nullopt;
}

// An entry's shape where the step left it.
Placed placed_at_the_end(const std::vector<Entry> &entries, const int i) {
    Placed shape = entry_at(entries, i).shape;
    if (went_straight(i)) return shape;
    const Point end = leg_at(entries, i, 1).at;
    shape.centre = Vector2{ static_cast<float>(end.x), static_cast<float>(end.y) };
    return shape;
}

// A pair of a step that was played through: whether the two touched in it, since
// when, and the way out.
bool touched(const std::vector<Entry> &entries, const Pair &pair,
             const std::optional<Meeting> &stopped, Touch &touch) {
    const bool a_sweeps = entry_at(entries, pair.a).moved_fast || !went_straight(pair.a);
    const bool b_sweeps = entry_at(entries, pair.b).moved_fast || !went_straight(pair.b);
    std::optional<Meeting> met = stopped;
    if (!met && (a_sweeps || b_sweeps)) met = first_meeting(entries, pair);
    touch.when = met ? met->when : 0;

    const bool both_there =
        there_until(entries, pair.a) >= 1 && there_until(entries, pair.b) >= 1;
    if (both_there &&
        overlap(placed_at_the_end(entries, pair.a), placed_at_the_end(entries, pair.b),
                &touch.mtv)) {
        // What a stop left is the last bit of a float, whose shortest way out may
        // be any; the stop knows which way it was. Deeper than that is a crush,
        // or two that were in each other before.
        const float depth =
            std::sqrt(touch.mtv.x * touch.mtv.x + touch.mtv.y * touch.mtv.y);
        if (!stopped || !(depth <= static_cast<float>(stopped->slack))) return true;
    }
    if (!met) return false;
    // Contact with no depth: the way out and nothing to speak of along it.
    touch.mtv = Vector2{ static_cast<float>(met->normal.x) * NEAR_ZERO,
                         static_cast<float>(met->normal.y) * NEAR_ZERO };
    return true;
}

// Where the stopped ones are, as their objects' positions.
std::vector<Settled> settled(const std::vector<Entry> &entries) {
    std::vector<Settled> out;
    for (std::size_t i = 0; i < this_step.turned.size(); ++i) {
        if (this_step.turned[i] < 0) continue;
        const Entry &e = entries[i];
        const auto position = [&e](const Point centre) {
            return Vector2{
                static_cast<float>(e.object->position.x + (centre.x - e.shape.centre.x)),
                static_cast<float>(e.object->position.y + (centre.y - e.shape.centre.y))
            };
        };
        const int entry = static_cast<int>(i);
        const Settled s{ .object = e.object,
                         .position = position(leg_at(entries, entry, 1).at),
                         .stopped_at =
                             position(leg_of(entries, entry, legs_of(entry) - 1).at) };
        if (finite(s.position) && finite(s.stopped_at)) out.push_back(s);
    }
    return out;
}

Found detect(const Scene &scene, bool use_grid) {
    Found found;
    found.touching = std::exchange(spare.touching, {});
    found.touching.clear();

    const Index &index = index_for(scene);
    const std::vector<Entry> &entries = index.entries;
    if (entries.size() < 2) return found;

    std::vector<Pair> &pairs = broad.pairs;
    pairs.clear();
    if (use_grid) {
        // CRITICAL (src/rmp/CLAUDE.md, "The index and its grid"): no layer met
        // by any mask, no pair the loop below would act on -- so no grid, no
        // pairs. Exactly the empty list candidate_pairs() would have handed
        // over, at the cost of one pass over the entries.
        const Unions unions = unions_of(entries);
        if (unions.none_meet()) {
            broad.handed_over = 0;
            return found;
        }
        candidate_pairs(entries, built_grid(), unions, &pairs);
    } else {
        const int n = static_cast<int>(entries.size());
        for (int i = 0; i < n; ++i) {
            for (int j = i + 1; j < n; ++j) pairs.push_back(Pair{ i, j });
        }
    }

    // Nothing moved further than an overlap test can see: where everything ended
    // up says it all. Most frames of most games.
    const bool sweeps = index.sweeps;
    if (sweeps) play(entries, pairs);

    std::size_t stop = 0;
    for (std::size_t k = 0; k < pairs.size(); ++k) {
        const Entry &ea = entry_at(entries, pairs[k].a);
        const Entry &eb = entry_at(entries, pairs[k].b);
        Object &a = *ea.object;
        Object &b = *eb.object;

        if (!layers_interact(a, b)) continue;
        if (!boxes_overlap(ea.swept, eb.swept)) continue;

        Touch touch;
        touch.a = &a;
        touch.b = &b;
        if (!sweeps) {
            if (overlap(ea.shape, eb.shape, &touch.mtv)) found.touching.push_back(touch);
            continue;
        }
        while (stop < this_step.stops.size() && this_step.stops[stop].pair < k) ++stop;
        const bool can_stop =
            stop < this_step.stops.size() && this_step.stops[stop].pair == k;
        if (touched(entries, pairs[k],
                    can_stop ? this_step.stops[stop].met : std::nullopt, touch))
            found.touching.push_back(touch);
    }
    if (sweeps) {
        // What was met first is told first: the enemy in front takes the shot,
        // whichever of the two was spawned before the other. In the pairs' own
        // order where the moment is the same, or is not known.
        std::ranges::stable_sort(found.touching, {}, &Touch::when);
        found.settled = settled(entries);
    }
    return found;
}

} // namespace

// ---------------------------------------------------------------------------
// The public halves
// ---------------------------------------------------------------------------

Rectangle Object::world_collider() const {
    const Placed p = placed_of(*this);
    if (p.kind == ShapeKind::NONE) return Rectangle{ position.x, position.y, 0, 0 };
    return aabb_of(p);
}

namespace objects::detail {

std::optional<Disc> disc_of(const Object &object) {
    const Placed p = placed_of(object);
    if (p.kind != ShapeKind::CIRCLE) return std::nullopt;
    return Disc{ .centre = p.centre, .radius = p.radius };
}

namespace {

// The one hook of on_pass_ended(), or nothing.
struct {
    PassEnded hook = nullptr;
} pass_end;

} // namespace

void on_pass_ended(PassEnded hook) { pass_end.hook = hook; }

void collide(const Scene &scene) {
    // Every object of this scene has just been integrated, one at a time, so
    // whatever the index was built from -- including a ground-check raycast
    // issued halfway through that pass -- is a snapshot of the world partway
    // through it. The collision pass is the one thing that must see where
    // everything actually ended up, so it starts by saying the world moved.
    bump_world_version();

    Found found = detect(scene, true);
    const std::vector<Touch> &touching = found.touching;
    // Copied before any of the game's code runs, which may spawn, and a ray after
    // that builds the index again.
    const bool in_time = broad.index.sweeps;
    std::vector<Object *> leaving;
    if (in_time) {
        for (const Entry &e : broad.index.entries) {
            if (e.until < 1) leaving.push_back(e.object);
        }
    }

    // The fast solids something stopped, first: separation works from where they
    // really are. Only a pair that is `solid` on both sides stops anything, and
    // that is the same rule the separation below follows, because it is the same
    // kind of act: it RESOLVES a contact, and `solid` is the field that says
    // whether a contact resolves. A bullet stopped dead by a coin, a projectile
    // parked inside a trigger dealing damage sixty times a second, is what it was
    // before. The notification still happens, which is the whole point of the
    // swept test for a trigger: you are told it went through, and it goes through.
    //
    // The map outranks where it went on to, as it does a push, below: it was
    // walked along the way the object meant to go, and not along the face, or in
    // front of what carried it.
    for (const Settled &s : found.settled) {
        s.object->position = s.position;
        if (scene.map.valid() && scene.map.solid_in(s.object->world_collider()))
            s.object->position = s.stopped_at;
    }

    // THE MAP OUTRANKS A PUSH. Separation moves objects without looking at
    // the map, so a platform the game moves by hand could shove a player into
    // a wall -- and once it was more than halfway in, the shortest way out
    // was the far side. So whoever separation is about to move is noted with
    // where it was and whether it was clear of the map, and a push that ends
    // inside a solid cell is undone below: the player stays against the wall,
    // overlapping what pushed it, which is a crush to resolve and not a
    // teleport through the level.
    struct Before {
        Object *object;
        Vector2 position;
    };
    std::vector<Before> before;
    if (scene.map.valid()) {
        for (const Touch &touch : touching) {
            if (!touch.a->solid || !touch.b->solid) continue;
            for (Object *o : { touch.a, touch.b }) {
                if (o->immovable || !o->alive()) continue;
                const bool listed = std::ranges::any_of(
                    before, [o](const Before &b) { return b.object == o; });
                if (!listed && !scene.map.solid_in(o->world_collider())) {
                    before.push_back({ o, o->position });
                }
            }
        }
    }

    // Then separation, for the pairs that are both solid. Whoever is pushed is
    // noted with the direction it was pushed in, for the velocity step below.
    struct Pushed {
        Object *object;
        Vector2 out; // unit, the way it was pushed: away from the contact
    };
    std::vector<Pushed> pushed;
    for (const Touch &touch : touching) {
        Object &a = *touch.a;
        Object &b = *touch.b;
        if (!a.alive() || !b.alive()) continue;
        if (!a.solid || !b.solid) continue;
        const float depth =
            std::sqrt(touch.mtv.x * touch.mtv.x + touch.mtv.y * touch.mtv.y);
        // A push too long to square has no direction a float can give: no
        // velocity is taken away for it, below.
        const Vector2 n = depth > 0 && std::isfinite(depth)
            ? Vector2{ touch.mtv.x / depth, touch.mtv.y / depth }
            : Vector2{};
        // And a push that ends where no float can say is not made: two shapes
        // the size of the world, overlapping near FLT_MAX, threw each other to
        // infinity -- and from there every sum is a NaN. Finite in, finite
        // out; the pair is still told it touched, below.
        if (!a.immovable && !b.immovable) {
            const Vector2 to_a{ a.position.x + touch.mtv.x / 2,
                                a.position.y + touch.mtv.y / 2 };
            const Vector2 to_b{ b.position.x - touch.mtv.x / 2,
                                b.position.y - touch.mtv.y / 2 };
            if (!finite(to_a) || !finite(to_b)) continue;
            a.position = to_a;
            b.position = to_b;
            pushed.push_back({ &a, n });
            pushed.push_back({ &b, Vector2{ -n.x, -n.y } });
        } else if (!a.immovable) {
            const Vector2 to{ a.position.x + touch.mtv.x, a.position.y + touch.mtv.y };
            if (!finite(to)) continue;
            a.position = to;
            pushed.push_back({ &a, n });
        } else if (!b.immovable) {
            const Vector2 to{ b.position.x - touch.mtv.x, b.position.y - touch.mtv.y };
            if (!finite(to)) continue;
            b.position = to;
            pushed.push_back({ &b, Vector2{ -n.x, -n.y } });
        }
        // Two immovable objects overlapping is a mistake in the level, not
        // something to solve at runtime. Doing nothing is right: moving one
        // would be inventing an answer.
    }
    for (const Before &b : before) {
        if (scene.map.solid_in(b.object->world_collider()))
            b.object->position = b.position;
    }

    // Notification last, so that by the time the user's code runs, the
    // positions it reads are the resolved ones. The other order hands them an
    // overlap that is about to be undone.
    begin_contacts();
    // Who one of them was the end of, and when in the step: whatever that one was
    // going to meet after that it never got to. A bullet that dies of its first
    // hit used to hit everybody in a line behind it as well.
    // The slot lasts through dispatch. Index the cutoffs lazily, so a
    // crowd of independent impacts never scans a list of earlier hits.
    std::vector<double> ended;
    const auto stop = [&](const Object &object, double when) {
        const std::size_t slot = Storage::slot_index(object);
        if (slot >= ended.size()) ended.resize(slot + 1, 2.0);
        ended[slot] = std::min(ended[slot], when);
    };
    const auto until = [&](const Object &object) {
        const std::size_t slot = Storage::slot_index(object);
        return slot < ended.size() ? ended[slot] : 2.0;
    };
    // Ball is a trigger. Give its bounce the incident face, not the far
    // side of a paddle it crossed. Discard later hits on the abandoned leg.
    const auto land = [&](Object &ball, const Object &paddle, double when) {
        if (!paddle.solid || ball.solid || !ball.enabled<behavior::Ball>()) return;
        // Preserve the usual overlap response on the incident side.
        // Only a crossing needs the swept impact position.
        const Rectangle end = ball.world_collider();
        const Rectangle face = paddle.world_collider();
        const Vector2 from = Storage::previous_position(ball);
        // A ball that starts outside cannot get past the centre of
        // the struck face in less than the sum of the two half extents.
        if (std::fabs(ball.position.x - from.x) < (end.width + face.width) / 2 &&
            std::fabs(ball.position.y - from.y) < (end.height + face.height) / 2)
            return;
        const auto t = static_cast<float>(when);
        ball.position = { std::lerp(from.x, ball.position.x, t),
                          std::lerp(from.y, ball.position.y, t) };
        stop(ball, when);
    };
    for (const Touch &touch : touching) {
        Object &a = *touch.a;
        Object &b = *touch.b;
        // Each side is told while IT is still alive; the other side may already
        // be dying, and it is handed over anyway. It used to stop the moment
        // either died, and that made Projectile's destroy_on_hit -- the
        // default -- cancel the very hit it was reporting: the bullet died in
        // its own _collision and the alien's on_collision and Health never ran.
        // Which of the pair went first was the entry order, so it was a coin
        // flip per pair. Memory is not the question: destruction is deferred
        // to the end of the frame, so `other` is a valid object whose alive()
        // says false. A hook that cares can ask.
        //
        // And each side's hooks run if it was alive when THIS pair started: a
        // Health that kills its object in the behavior step must not swallow
        // the on_collision that reports the killing blow (the shot that killed
        // it is the one a game counts). An object killed by an EARLIER pair
        // this frame gets nothing more.
        const bool a_was = a.alive();
        const bool b_was = b.alive();
        if (!a_was && !b_was) continue;
        constexpr double SAME_MOMENT = 1e-6;
        if (!ended.empty() && std::min(until(a), until(b)) + SAME_MOMENT < touch.when)
            continue;
        if (touch.when > 0 && a_was && b_was) {
            if (until(a) > 1) land(a, b, touch.when);
            if (until(b) > 1) land(b, a, touch.when);
        }
        if (a_was) {
            a._collision(b);
            collide_behaviors(a, b);
        }
        if (b_was) {
            b._collision(a);
            collide_behaviors(b, a);
        }
        if (a_was) Storage::notify_collision(a, b);
        if (b_was) Storage::notify_collision(b, a);
        // With nothing fast in the scene every contact is of one moment.
        if (in_time && a_was && !a.alive()) stop(a, touch.when);
        if (in_time && b_was && !b.alive()) stop(b, touch.when);
    }
    end_contacts();

    // A push takes away the velocity INTO the contact, the way the map does:
    // a box resting on another under gravity is pushed back up every frame,
    // and without this its downward speed grew every frame too, so when the
    // one underneath moved away it dropped at whatever a minute of falling
    // adds up to. Only the part going INTO the contact -- what is moving away
    // keeps moving away, so a jump off a box is a jump.
    //
    // After the notification, so a _collision reads the velocity it hit with:
    // a bounce that flips it (`self.velocity.x = -self.velocity.x`) turns it
    // away from the contact and loses nothing here, and a game that measures
    // the impact gets the impact.
    for (const Pushed &p : pushed) {
        Object &o = *p.object;
        // `into < 0` is false for a NaN. And only what leaves a number is
        // taken away: a speed into the contact past FLT_MAX (an overflow to
        // -inf) makes the velocity infinite or NaN, and so does a finite one
        // taken from a velocity near FLT_MAX across the contact -- (FLT_MAX,
        // -FLT_MAX) pushed out along (3, 4) kept 1.12 FLT_MAX of x.
        const float into = o.velocity.x * p.out.x + o.velocity.y * p.out.y;
        if (into < 0) {
            const Vector2 after{ o.velocity.x - p.out.x * into,
                                 o.velocity.y - p.out.y * into };
            if (finite(after)) o.velocity = after;
        }
    }

    spare.touching = std::move(found.touching);

    // What left its bounds in this step has now met what it met on its way out.
    for (Object *object : leaving) finish_leaving(*object);

    // The pass is over: what counts by it is published, for the next frame.
    if (pass_end.hook != nullptr) {
        for (const auto &each : live_objects(scene)) pass_end.hook(*each);
    }
}

std::vector<std::pair<int, int>>
order_pairs_for_tests(const std::vector<std::pair<int, int>> &pairs, int objects) {
    std::vector<Pair> in;
    in.reserve(pairs.size());
    for (const auto &[a, b] : pairs) in.push_back(Pair{ a, b });
    order_pairs(in, objects);
    std::vector<std::pair<int, int>> out;
    out.reserve(in.size());
    for (const Pair &p : in) out.emplace_back(p.a, p.b);
    return out;
}

std::size_t candidates_for_tests(const Scene &scene) {
    (void)detect(scene, true);
    return broad.handed_over;
}

std::vector<std::pair<Object *, Object *>> touching_pairs_for_tests(const Scene &scene,
                                                                    bool use_grid) {
    std::vector<std::pair<Object *, Object *>> out;
    for (const Touch &touch : detect(scene, use_grid).touching)
        out.emplace_back(touch.a, touch.b);
    return out;
}

// ---------------------------------------------------------------------------
// The pointer
// ---------------------------------------------------------------------------

namespace {
// The object a press landed on, while it is down, and the one whose press came up
// in this frame. Whose they are is the object's own scene: that one's turn, and
// no other's, hands them what they are told.
struct {
    Handle<Object> captured;
    Handle<Object> let_go;
} press;

Placed point_at(const Vector2 at) {
    Placed point;
    point.kind = ShapeKind::CIRCLE;
    point.centre = at;
    point.radius = 0;
    return point;
}

bool is_in(const Handle<Object> &held, const Scene &scene) {
    const Ref<Object> object = held.get();
    if (!object) return false;
    const Ref<Scene> home = Storage::spawned_in(*object);
    return home && &*home == &scene;
}

// The object of a scene that a press at `at` lands on, or none.
Handle<Object> pressed_in(const Scene &scene, const Vector2 at) {
    // Topmost first: the last thing drawn is the first thing clicked, which is
    // the order a player sees. draw_order() is layer then creation, so walking
    // it backwards is exactly that.
    const std::vector<Object *> &order = draw_order(scene);
    for (std::size_t i = order.size(); i > 0; --i) {
        const Object *object = order[i - 1];
        if (!object->alive()) continue;
        if (!Storage::has_pointer_callback(*object)) continue;
        const Placed p = placed_of(*object);
        if (p.kind == ShapeKind::NONE) continue;
        Vector2 ignored{};
        if (overlap(point_at(at), p, &ignored)) return object->handle();
    }
    return {};
}

// The pointer in a scene's WORLD units: the objects live there, and the pointer
// arrives in pixels. Per scene, because each scene has its own camera.
Vector2 pointer_in(const Scene &scene) {
    return scene.camera.to_world(rmp::input::pointer_screen());
}
} // namespace

void aim_pointer(const std::span<const Ref<const Scene>> reached) {
    press.let_go = Handle<Object>();
    // The UI gets first refusal. Without this, a button drawn over the world
    // fires the gun underneath it, which is the single most common complaint
    // about hand-rolled input in a game with a HUD. And what a menu was opened
    // over is held no more: the pointer does not get there.
    const bool taken = rmp::input::consumed_pointer();
    const bool lost = std::ranges::none_of(reached, [](const Ref<const Scene> &scene) {
        return is_in(press.captured, *scene);
    });
    if (taken || lost) press.captured = Handle<Object>();
    if (taken) return;

    // A tap can begin and end inside one frame, and so can the end of one press
    // and the start of the next: both edges are asked, and `down` says which of
    // the two came last.
    const bool down = rmp::input::pointer_down();
    const bool pressed = rmp::input::pointer_pressed();
    const bool released = rmp::input::pointer_released();
    if (released && (down || !pressed))
        press.let_go = std::exchange(press.captured, Handle<Object>());
    if (!pressed) return;
    // A new press holds nothing until it finds something, and clearing it
    // HERE rather than only on release is what makes that true. A release can
    // go missing -- the window loses focus mid-drag, the platform drops the up
    // event, the UI takes the pointer for exactly that frame -- and the old
    // capture then survived a press over empty space and fired on_click on the
    // next release, on an object nobody had pressed.
    press.captured = Handle<Object>();
    // Match the exact pixel edges used by the renderer. Only a new
    // press is clipped, so a drag can still finish outside the viewport.
    const Rectangle screen = view_rect();
    if (const auto clip =
            scenes::detail::world_clip(app::stretch(), { screen.width, screen.height })) {
        const Vector2 pixel = rmp::input::pointer_screen();
        if (pixel.x < static_cast<float>(clip->x) ||
            pixel.y < static_cast<float>(clip->y) ||
            pixel.x >= static_cast<float>(clip->x + clip->width) ||
            pixel.y >= static_cast<float>(clip->y + clip->height))
            return;
    }
    Handle<Object> found;
    for (const Ref<const Scene> &scene : reached) {
        found = pressed_in(*scene, pointer_in(*scene));
        if (found) break;
    }
    (down ? press.captured : press.let_go) = found;
}

void pointer(const Scene &scene) {
    // The pointer came up. A click is a press and a release on the same object,
    // which is what every UI on every platform means by one and what lets a player
    // change their mind by dragging off the thing before letting go.
    if (is_in(press.let_go, scene)) {
        const Ref<Object> object = std::exchange(press.let_go, Handle<Object>()).get();
        const Placed p = placed_of(*object);
        Vector2 ignored{};
        if (p.kind != ShapeKind::NONE &&
            overlap(point_at(pointer_in(scene)), p, &ignored)) {
            Storage::notify_click(*object);
        }
    }
    if (!is_in(press.captured, scene) || !rmp::input::pointer_down() ||
        rmp::input::pointer_pressed()) {
        return;
    }
    // In WORLD units, like the pointer, because what a drag is for is
    // `self.position += moved`: in pixels, a camera zoomed to 2 moved the
    // object twice as far as the finger and it slid out from under it. The
    // difference of two points through the camera, and not the pixels divided
    // by the zoom, so a rotated camera drags the right way too.
    const Vector2 pixels = rmp::input::pointer_delta();
    if (pixels.x == 0 && pixels.y == 0) return;
    const Vector2 screen = rmp::input::pointer_screen();
    const Vector2 at = pointer_in(scene);
    const Vector2 was =
        scene.camera.to_world(Vector2{ screen.x - pixels.x, screen.y - pixels.y });
    Storage::notify_drag(*press.captured.get(), Vector2{ at.x - was.x, at.y - was.y });
}

bool pointer_holds(const Object &object) {
    return press.captured == object.handle() && rmp::input::pointer_down();
}

void hold_pointer_for_tests(const Object &object) { press.captured = object.handle(); }

void let_pointer_go(const Object &object) {
    if (press.captured == object.handle()) press.captured = Handle<Object>();
}

void reset_pointer_for_tests() { press = {}; }

// ---------------------------------------------------------------------------
// What something stands on, and what stands in its way
// ---------------------------------------------------------------------------

namespace {

// How much of a push has to be upwards for what gives it to be the ground: the
// slope of a round top a player still stands on, and does not slide off.
constexpr float STEEPEST = 0.7f;
// How much of the feet has to be over it: less is a wall beside them, and what the
// arithmetic of being pushed out of one leaves.
constexpr float FOOTHOLD = 0.01f;

// Whether `under` holds up `feet`, which is no more than `reach` over it.
bool holds_up(const Placed &under, const Placed &feet, const float reach) {
    const Rectangle mine = aabb_of(feet);
    if (under.kind == ShapeKind::RECTANGLE && feet.kind == ShapeKind::RECTANGLE) {
        const Rectangle top = aabb_of(under);
        const float shared =
            std::min(mine.x + mine.width, top.x + top.width) - std::max(mine.x, top.x);
        const float gap = top.y - (mine.y + mine.height);
        return shared > FOOTHOLD && gap >= -1 && gap <= reach;
    }
    // One of the two is round: where it would be after coming down that much, and
    // which way it would be pushed out from there.
    Placed down = feet;
    down.centre.y += reach;
    Vector2 out{};
    if (!overlap(down, under, &out)) return false;
    const float length = std::sqrt(out.x * out.x + out.y * out.y);
    return length > 0 && -out.y >= STEEPEST * length;
}

} // namespace

bool held_up(const Object &object, const float reach) {
    const Ref<Scene> scene = Storage::spawned_in(object);
    const Placed feet = placed_of(object);
    if (!scene || feet.kind == ShapeKind::NONE) return false;
    // The entries a ray reads, and the grid over them: what the pass saw.
    const std::vector<Entry> &entries = index_for(*scene).entries;
    if (entries.empty()) return false;
    const auto holds = [&](const Entry &e) {
        const Object &other = *e.object;
        return &other != &object && other.alive() && other.solid &&
            layers_interact(object, other) && holds_up(e.shape, feet, reach);
    };
    const Grid &grid = built_grid();
    const Rectangle box = aabb_of(feet);
    const std::optional<CellSpan> cells = grid.empty()
        ? std::nullopt
        : span_of(box.x, box.y + box.height - 1, box.x + box.width,
                  box.y + box.height + reach, grid.cell);
    if (!cells) return std::ranges::any_of(entries, holds);
    const int last_x = std::min(cells->x1, grid.min_x + grid.cols - 1);
    const int last_y = std::min(cells->y1, grid.min_y + grid.rows - 1);
    for (int cy = std::max(cells->y0, grid.min_y); cy <= last_y; ++cy) {
        for (int cx = std::max(cells->x0, grid.min_x); cx <= last_x; ++cx) {
            const auto c = static_cast<std::size_t>(grid.index_of(cx, cy));
            const auto from = static_cast<std::size_t>(grid.starts[c]);
            const auto to = static_cast<std::size_t>(grid.starts[c + 1]);
            for (std::size_t i = from; i < to; ++i) {
                if (holds(entries[static_cast<std::size_t>(grid.items[i])])) return true;
            }
        }
    }
    return false;
}

bool keeps_off(const Object &other, const Object &object, const Vector2 where) {
    if (&other == &object || !other.alive() || !other.solid || !object.solid)
        return false;
    if (!layers_interact(object, other)) return false;
    const Placed there = placed_of(other);
    Placed here = placed_of(object);
    if (there.kind == ShapeKind::NONE || here.kind == ShapeKind::NONE) return false;
    Vector2 ignored{};
    if (!overlap(point_at(where), there, &ignored)) return false;
    // Pushed out of each other the two are edge to edge: a unit more is touching.
    here.half = Vector2{ here.half.x + 1, here.half.y + 1 };
    here.radius += 1;
    return overlap(here, there, &ignored);
}

bool kept_from(const Object &object, const Vector2 where) {
    const Ref<Scene> scene = Storage::spawned_in(object);
    if (!scene) return false;
    return std::ranges::any_of(scene_indices(*scene), [&](const unsigned index) {
        const Ref<Object> other = live_object(index);
        return other && keeps_off(*other, object, where);
    });
}

} // namespace objects::detail

// ---------------------------------------------------------------------------
// Raycasting
// ---------------------------------------------------------------------------

namespace {

// Everything the ray hits, nearest first. The grid is walked with a DDA so only
// the cells the line crosses are looked at.
int cast(const Scene &scene, const RayQuery &query, std::span<RayHit> out,
         bool use_grid = true) {
    if (out.empty()) return 0;

    // A ray from or to somewhere no float can say, or longer than a float can
    // square, hits nothing. Let through, a NaN end hit the first box it was
    // tested against at t = 0 with a NaN normal, a circle came back at t = NaN,
    // and its cell in the grid was a float-to-int cast of NaN.
    const Vector2 d{ query.to.x - query.from.x, query.to.y - query.from.y };
    if (!finite(query.from) || !finite(query.to) ||
        !std::isfinite((d.x * d.x) + (d.y * d.y))) {
        RMP_REPORT_ONCE("SCENE: a raycast from (%g, %g) to (%g, %g) hits nothing: an end "
                        "is not a number, or the ray is longer than a float can square. "
                        "A NaN here is usually a division by zero.",
                        static_cast<double>(query.from.x),
                        static_cast<double>(query.from.y),
                        static_cast<double>(query.to.x), static_cast<double>(query.to.y));
        return 0;
    }

    // The shared index, built at most once per world version -- not a private
    // copy of the world rebuilt per ray, which is what this used to do and what
    // made one ray as expensive as the entire collision pass.
    //
    // `ignore`, the mask and solid_only are applied to the CANDIDATES rather
    // than to what goes in: the index has to serve every query, and a filter
    // baked into it would be one index per caller. The grid's boxes are the
    // swept ones, which only ever makes a candidate list longer.
    const Index &index = index_for(scene);
    const std::vector<Entry> &entries = index.entries;
    if (entries.empty()) return 0;
    // Built here when the pass did not need it (see Index); the reference
    // test below walks no grid and builds none.
    const Grid &grid = use_grid ? built_grid() : index.grid;

    // The cells the ray starts and ends in, when there is a grid to walk and
    // an int can count them. A ray across more cells than the grid has rows
    // and columns crosses all of it: every object costs what that walk would,
    // and the walk's count of steps is what would overflow. Every object is
    // what the walk is an optimisation of, so the answer is the same.
    std::optional<CellSpan> ends;
    if (!grid.empty() && use_grid) {
        ends = span_of(query.from.x, query.from.y, query.to.x, query.to.y, grid.cell);
    }
    if (ends &&
        std::abs(std::int64_t{ ends->x1 } - ends->x0) +
                std::abs(std::int64_t{ ends->y1 } - ends->y0) >
            std::int64_t{ grid.cols } + grid.rows) {
        ends.reset();
    }

    std::vector<int> &candidates = broad.candidates;
    candidates.clear();
    if (!ends) {
        candidates.reserve(entries.size());
        for (std::size_t i = 0; i < entries.size(); ++i) {
            candidates.push_back(static_cast<int>(i));
        }
    } else {
        // Amanatides-Woo: step cell by cell along the line, taking whichever
        // axis boundary comes first. Only the cells the ray actually crosses.
        // In 64 bits: a walk that overshoots one axis goes on to its limit,
        // and a cell next to INT_MAX plus one is signed overflow.
        const float cell = grid.cell;
        std::int64_t cx = ends->x0;
        std::int64_t cy = ends->y0;
        const std::int64_t cx_end = ends->x1;
        const std::int64_t cy_end = ends->y1;
        const int step_x = d.x > 0 ? 1 : (d.x < 0 ? -1 : 0);
        const int step_y = d.y > 0 ? 1 : (d.y < 0 ? -1 : 0);

        const float big = 1e30f;
        const float t_delta_x = step_x == 0 ? big : cell / (d.x < 0 ? -d.x : d.x);
        const float t_delta_y = step_y == 0 ? big : cell / (d.y < 0 ? -d.y : d.y);
        float t_max_x = big;
        float t_max_y = big;
        if (step_x != 0) {
            const float boundary =
                (static_cast<float>(cx) + (step_x > 0 ? 1.0f : 0.0f)) * cell;
            t_max_x = (boundary - query.from.x) / d.x;
        }
        if (step_y != 0) {
            const float boundary =
                (static_cast<float>(cy) + (step_y > 0 ? 1.0f : 0.0f)) * cell;
            t_max_y = (boundary - query.from.y) / d.y;
        }

        // A bound on the steps, because a NaN or an infinity in the input would
        // otherwise be an infinite loop rather than an empty result.
        //
        // The bound is the RAY's own span and not the grid's size. Using the
        // grid's meant a ray that starts outside it ran out of steps before
        // reaching it: a shot from the origin at a target twenty units wide two
        // hundred units away got six steps to cross nine cells, and came back
        // as a miss. Two raycast tests and the differential caught it.
        const std::int64_t limit = std::abs(cx_end - cx) + std::abs(cy_end - cy) + 2;
        for (std::int64_t step = 0; step <= limit; ++step) {
            if (cx >= grid.min_x && cy >= grid.min_y &&
                cx < std::int64_t{ grid.min_x } + grid.cols &&
                cy < std::int64_t{ grid.min_y } + grid.rows) {
                const auto c = static_cast<std::size_t>(
                    grid.index_of(static_cast<int>(cx), static_cast<int>(cy)));
                candidates.insert(
                    candidates.end(),
                    grid.items.begin() + static_cast<std::ptrdiff_t>(grid.starts[c]),
                    grid.items.begin() + static_cast<std::ptrdiff_t>(grid.starts[c + 1]));
            }
            if (cx == cx_end && cy == cy_end) break;
            if (t_max_x < t_max_y) {
                if (step_x == 0) break;
                t_max_x += t_delta_x;
                cx += step_x;
            } else {
                if (step_y == 0) break;
                t_max_y += t_delta_y;
                cy += step_y;
            }
        }
        std::ranges::sort(candidates);
        const auto dup = std::ranges::unique(candidates);
        candidates.erase(dup.begin(), dup.end());
    }

    // The index alongside the hit, so that two objects at the SAME distance come
    // back in creation order. Sorting by the object pointer instead made the
    // answer depend on where malloc happened to put things, which is not a
    // detail -- a ray starting inside two overlapping objects hits both at
    // distance zero, which is common, and the result then changed depending on
    // what had run earlier in the process. The differential test caught it by
    // passing on its own and failing in the suite.
    struct Ordered {
        RayHit hit;
        int order = 0;
    };
    std::vector<Ordered> hits;
    for (const int i : candidates) {
        const Entry &e = entries[static_cast<std::size_t>(i)];
        const Object *object = e.object;
        if (object->handle() == query.ignore) continue;
        if ((query.mask & object->collision_layer) == 0) continue;
        // solid_only is dropped here rather than after the hit: the caller
        // wants the nearest SOLID thing, so a trigger in front of the floor
        // must not be the answer -- and must not hide the floor behind it
        // either, which is what filtering a single-hit result would do.
        if (query.solid_only && !object->solid) continue;
        float t = 0;
        Vector2 normal{};
        if (!ray_shape(query.from, query.to, e.shape, &t, &normal)) continue;
        RayHit hit;
        hit.object = e.object->handle();
        hit.point = Vector2{ query.from.x + (query.to.x - query.from.x) * t,
                             query.from.y + (query.to.y - query.from.y) * t };
        hit.normal = normal;
        const float dx = hit.point.x - query.from.x;
        const float dy = hit.point.y - query.from.y;
        hit.distance = std::sqrt(dx * dx + dy * dy);
        hits.push_back(Ordered{ hit, i });
    }

    std::ranges::sort(hits, [](const Ordered &x, const Ordered &y) {
        if (x.hit.distance != y.hit.distance) return x.hit.distance < y.hit.distance;
        return x.order < y.order; // creation order, which is stable
    });

    const std::size_t count = hits.size() < out.size() ? hits.size() : out.size();
    for (std::size_t i = 0; i < count; ++i) out[i] = hits[i].hit;
    return static_cast<int>(count);
}

} // namespace

RayHit Scene::raycast(Vector2 from, Vector2 to) const {
    return raycast(RayQuery{ .from = from, .to = to });
}

RayHit Scene::raycast(const RayQuery &query) const {
    RayHit hit;
    cast(*this, query, std::span<RayHit>(&hit, 1));
    return hit;
}

int Scene::raycast_all(const RayQuery &query, std::span<RayHit> out) const {
    return cast(*this, query, out);
}

int objects::detail::raycast_for_tests(const Scene &scene, const RayQuery &query,
                                       bool use_grid, std::span<RayHit> out) {
    return cast(scene, query, out, use_grid);
}

} // namespace rmp
