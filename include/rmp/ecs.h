#pragma once
// ---------------------------------------------------------------------------
// rmp::ecs — the pieces for a crowd, when rmp::Object is too much for it.
//
// This is NOT an entity-component system. It is what one needs from the
// framework and cannot do fast alone: draw a hundred thousand sprites in one
// call, find which of ten thousand boxes touch, and move a box against the
// map. The ECS is the game's -- Flecs, which `[ecs] flecs = true` in rmp.toml
// builds into the game, EnTT, or plain arrays of its own -- and everything
// here takes spans and values, so it fits any of them.
//
//     rmp::ecs::SpriteBatch crowd;            // a member: it keeps its memory
//
//     crowd.clear();
//     for (std::size_t i = 0; i < count; ++i)
//         crowd.add({ .position = positions[i], .source = frames[i] });
//     crowd.draw(sheet);                      // in _draw(): one draw call
//
// Most games want rmp::Object -- its behaviors, its collisions, its hooks
// cost a microsecond an object a frame, and save a day of work each. Reach
// for this when a profile (`rmp run perf --verbose`) says the objects are the
// frame: thousands of bullets, particles, units of an RTS. The docs' Manual >
// ECS/DoD page says how, and when it is worth it.
// ---------------------------------------------------------------------------

#include <raylib.h> // Vector2, Rectangle, Color, Texture2D
#include <rmp/config.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace rmp {
class Tilemap; // rmp/tilemap.h: move_box() moves a box against its solid cells
} // namespace rmp

namespace rmp::ecs {

// ---------------------------------------------------------------------------
// Drawing many sprites
// ---------------------------------------------------------------------------

// One sprite, as DrawTexturePro() draws it: `source` of the texture, stretched
// to `size`, placed so that `origin` lands on `position`, turned `rotation`
// degrees about it and tinted. A negative size is its size, as raylib has it.
// 48 bytes, sent to the GPU as they are.
//
//     { .position = { 100, 80 } }                         // the whole texture
//     { .position = p, .origin = { 8, 8 }, .rotation = 45,
//       .source = { 16, 0, 16, 16 } }                     // a frame of a sheet
//     { .position = p, .source = { 0, 0, -16, 16 } }      // flipped, as raylib
struct SpriteInstance {
    Vector2 position{}; // where `origin` goes, in the space being drawn
    Vector2 size{}; // {0,0}: the source's own size
    Vector2 origin{}; // from the top left, in pixels: the pivot
    float rotation = 0; // degrees, clockwise
    Rectangle source{}; // texture pixels; no width or height: all of it; negative flips
    Color tint = WHITE; // multiplies the texture's colours, as DrawTexturePro()'s does
};

namespace detail {
struct BatchBuffers; // the GPU side of a SpriteBatch: src/rmp/ecs/ecs.cpp
struct GridData; // a Grid's cells and scratch: src/rmp/ecs/ecs.cpp
} // namespace detail

// Sprites gathered, then drawn in ONE instanced draw call: their 48 bytes each
// go to the GPU in one upload, and the GPU places every corner itself. Keep it
// as a member and clear() it each frame: its memory, here and on the GPU, is
// kept, so a steady crowd allocates nothing.
//
// Where OpenGL cannot draw instances -- OpenGL ES 2.0 (the web, Android's
// ES20, DRM) and raylib's software renderer -- the same sprites are drawn one
// by one through raylib, with the same result on the screen and none of the
// speed. Without a window, draw() does nothing.
class SpriteBatch {
public:
    // An empty batch: nothing is made on the GPU until the first draw().
    SpriteBatch();
    ~SpriteBatch();
    SpriteBatch(SpriteBatch &&other) noexcept;
    SpriteBatch &operator=(SpriteBatch &&other) noexcept;
    SpriteBatch(const SpriteBatch &) = delete;
    SpriteBatch &operator=(const SpriteBatch &) = delete;

    // No sprites, and the memory kept for the next frame's.
    void clear() { _sprites.clear(); }
    // Room for `count` sprites before the batch grows.
    void reserve(std::size_t count) { _sprites.reserve(count); }
    // One sprite more, at the end: drawn over the ones before it.
    void add(const SpriteInstance &sprite) { _sprites.push_back(sprite); }
    // Room for `count` more, at the end, to be written in place: a whole
    // column of a game's arrays copied in one loop, with no check a sprite.
    std::span<SpriteInstance> append(std::size_t count);
    [[nodiscard]] std::span<SpriteInstance> sprites() RMP_LIFETIMEBOUND {
        return _sprites;
    }
    [[nodiscard]] std::span<const SpriteInstance> sprites() const RMP_LIFETIMEBOUND {
        return _sprites;
    }
    [[nodiscard]] std::size_t size() const { return _sprites.size(); }

    // Every sprite, from `texture` (an rmp::Texture is one), in the order
    // added: later on top, after everything raylib drew before it. In the
    // space being drawn: an Object's _draw() is under its scene's camera, a
    // Scene's own _draw() is not -- the app closes the camera before it, for
    // the interface -- so a crowd drawn there in world units goes between
    // BeginMode2D(camera.raylib()) and EndMode2D().
    void draw(const Texture2D &texture);
    // Every sprite as a rectangle of its `tint`, `size` big, as
    // DrawRectanglePro() draws it: particles, bullets, debris. `source` is
    // not read.
    void draw();

private:
    std::vector<SpriteInstance> _sprites;
    std::unique_ptr<detail::BatchBuffers> _buffers;
};

// The same, for sprites a game keeps in an array of its own: no copy into a
// batch. The framework keeps one set of GPU buffers for these calls.
void draw_sprites(const Texture2D &texture, std::span<const SpriteInstance> sprites);
void draw_rects(std::span<const SpriteInstance> rects);

// ---------------------------------------------------------------------------
// Who touches whom
// ---------------------------------------------------------------------------

// Two boxes that overlap: their indices in the span build() was given, the
// lower first.
struct Pair {
    std::uint32_t a = 0; // the lower index
    std::uint32_t b = 0; // the higher
};

// A uniform grid over boxes, the broad phase rmp::Object's collisions use,
// for boxes a game keeps itself. Build it once a frame from where things are;
// then ask it for the pairs that touch, or what is in an area.
//
//     grid.build(boxes, layers, masks);
//     for (const rmp::ecs::Pair &p : grid.pairs()) hit(p.a, p.b);
//     grid.query(blast_area, hits);          // the indices inside it
//
// Boxes overlap as objects' do: sharing an edge is not touching. A box with a
// negative size, or a value that is not a finite number, touches nothing.
//
// The indices are positions in the span build() was given, so the order of
// what comes back follows the order the game handed the boxes over in, and
// is as deterministic as that order. Two ECS libraries walk the same entities
// in different orders; sort by an id of the game's first for the same answer
// from both.
//
// Threads: once built, query() writes nothing but its `out`, so any number of
// threads may query one grid at once, each with a vector of its own -- the
// perception of a thousand units, spread over a scheduler's workers. build()
// and pairs() change the grid: one thread, and no query while they run.
class Grid {
public:
    // An empty grid: no pairs and nothing found until build().
    Grid();
    ~Grid();
    Grid(Grid &&other) noexcept;
    Grid &operator=(Grid &&other) noexcept;
    Grid(const Grid &) = delete;
    Grid &operator=(const Grid &) = delete;

    // From these boxes, copied: box i is index i below. Every pair may meet.
    void build(std::span<const Rectangle> boxes);
    // With layers and masks, as rmp::Object has them: two boxes meet when
    // either one's mask has a bit of the other's layer. Three spans of one
    // length; a shorter `layers` or `masks` gives the boxes past it 0.
    void build(std::span<const Rectangle> boxes, std::span<const unsigned> layers,
               std::span<const unsigned> masks);

    // Every two boxes that overlap and may meet, each pair once, in order of
    // `a` and then `b` -- the same whatever the grid's cells -- valid until
    // the next build(). Found the first time it is asked after a build().
    [[nodiscard]] std::span<const Pair> pairs() RMP_LIFETIMEBOUND;
    // The boxes that overlap `area`, or have `point` inside them, in index
    // order, into `out`, which is emptied first. Layers are not read.
    void query(Rectangle area, std::vector<std::uint32_t> &out) const;
    void query(Vector2 point, std::vector<std::uint32_t> &out) const;

private:
    std::unique_ptr<detail::GridData> _data;
};

// ---------------------------------------------------------------------------
// Moving against the map
// ---------------------------------------------------------------------------

// Where move_box() left a box, and what stopped it.
struct Moved {
    Rectangle box{}; // where it ended
    bool left = false; // a solid cell on its left stopped it
    bool right = false; // one on its right
    bool floor = false; // it landed: a solid cell below stopped it
    bool ceiling = false; // it hit its head: a solid cell above stopped it
    bool buried = false; // inside solid cells, with no way out: it did not move
};

// `box` moved by `delta` through `map`'s solid cells as a solid rmp::Object is:
// one axis at a time, x and then y, so running along a floor never catches on
// the seam between two tiles; in steps no longer than half the smaller of a
// cell and the box, so a fast fall still lands on the floor; stopped at the
// contact. A box that starts inside a solid cell is first pushed out the
// shortest way. With no map, the box simply moves. Along an axis whose delta
// is not a number, or would take the box past what a float holds, it does not
// move.
//
// The steps are 4096 at most, so that an absurd delta costs a bounded call:
// past 4096 of those half-steps in one call -- 16384 pixels for an 8 x 8 box
// on 16-pixel cells -- a step is longer than half a cell, and a wall thinner
// than a step can be crossed. A move that long is split into calls.
//
//     const rmp::ecs::Moved moved = rmp::ecs::move_box(map, box, velocity * delta);
//     box = moved.box;
//     if (moved.floor) velocity.y = 0;
Moved move_box(const Tilemap &map, Rectangle box, Vector2 delta);

} // namespace rmp::ecs
