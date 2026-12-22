// ===========================================================================
// rmp::ecs -- see include/rmp/ecs.h. Three pieces a game's own ECS uses:
//
// - SpriteBatch, draw_sprites(), draw_rects(): instances drawn with ONE
//   instanced draw call. The vertex shader does on the GPU what
//   DrawTexturePro() does on the CPU for every sprite -- the four corners, the
//   texture coordinates, the flips -- with the same arithmetic in the same
//   order, so an unrotated sprite lands on the same pixels; a rotated one
//   takes the GPU's sine, which may put an edge a pixel apart. Where OpenGL
//   cannot draw instances (ES 2.0, 1.1, raylib's software renderer) the same
//   sprites go one by one through DrawTexturePro() and DrawRectanglePro().
// - Grid: the collision pass's broad phase (src/rmp/scene/collision.cpp) over
//   boxes a game keeps itself: a cell the size of the average box, doubled
//   until the cells fit a budget, a counting sort into them, each pair handed
//   over once by the first cell two boxes share, and the pairs put in (a, b)
//   order by a second counting sort. A copy of the algorithm, not a call into
//   it: that one is fragile and optimised for objects (src/rmp/CLAUDE.md), and
//   "the grid is the O(n^2) loop" holds this one too (tests/ecs_test.cpp,
//   tests/property/ecs_prop.cpp).
// - move_box(): a solid object's move through the map (move_through_map() in
//   src/rmp/scene/object.cpp), on a box: the same steps, bisection and push
//   out, without an object.
// ===========================================================================

#include <rmp/assets.h> // rmp::Shader, make_shader()
#include <rmp/ecs.h>
#include <rmp/tilemap.h> // Tilemap::solid_in()

#include "../internal.h" // window_open(), the clock's seam
#include "../tilemap/tilemap_internal.h" // smallest_cell()
#include "ecs_internal.h"

#include <raylib.h>
#include <raymath.h> // MatrixMultiply()
#include <rlgl.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace rmp::ecs {

// ---------------------------------------------------------------------------
// Drawing
// ---------------------------------------------------------------------------

namespace detail {

// A batch's GPU side: a quad's four corners and the six indices that make its
// two triangles, and two buffers of instances used in turn -- the GPU may
// still be reading the last frame's while this one's is written -- each with
// the vertex array that reads it.
struct BatchBuffers {
    struct Ring {
        unsigned vao = 0;
        unsigned vbo = 0;
        std::size_t capacity = 0; // in sprites
    };
    unsigned corners = 0;
    unsigned indices = 0;
    std::array<Ring, 2> rings{};
    std::size_t next = 0;

    BatchBuffers() = default;
    BatchBuffers(const BatchBuffers &) = delete;
    BatchBuffers &operator=(const BatchBuffers &) = delete;
    BatchBuffers(BatchBuffers &&) = delete;
    BatchBuffers &operator=(BatchBuffers &&) = delete;
    // OpenGL's objects go with their context: after CloseWindow() there is
    // nothing to unload, and calling OpenGL then would be a call through
    // function pointers into a context that is gone.
    ~BatchBuffers() {
        if (!rmp::app::detail::window_open()) return;
        for (const Ring &ring : rings) {
            if (ring.vao != 0) rlUnloadVertexArray(ring.vao);
            if (ring.vbo != 0) rlUnloadVertexBuffer(ring.vbo);
        }
        if (corners != 0) rlUnloadVertexBuffer(corners);
        if (indices != 0) rlUnloadVertexBuffer(indices);
    }
};

} // namespace detail

namespace {

// The corners of one quad: top left, bottom left, bottom right, top right.
// Four and not six: the vertex shader runs once a corner and not once an
// index, a third less of its work a sprite.
constexpr std::array<float, 8> CORNERS{ 0, 0, 0, 1, 1, 1, 1, 0 };
// Its two triangles, as raylib's batch splits it: counter-clockwise on the
// screen, which raylib's culling keeps, and the same diagonal, so they cover
// what DrawTexturePro()'s cover. 16 bits, what rlgl draws indices as.
constexpr std::array<std::uint16_t, 6> INDICES{ 0, 1, 2, 0, 2, 3 };

// The most sprites one draw call takes: 48 MiB of instances, far inside what
// an int counts in bytes. A bigger span is drawn in calls of this many.
constexpr std::size_t MOST_A_CALL = std::size_t{ 1 } << 20;

constexpr int STRIDE = static_cast<int>(sizeof(SpriteInstance));

// The program every batch draws with: made the first time instances are
// drawn, with the window open; empty, and every draw one by one from then on,
// when the driver refuses it.
struct Program {
    rmp::Shader shader;
    int mvp = -1;
    int texture_size = -1;
    int rects = -1;
    bool tried = false;
};

Program &program() {
    static Program made;
    return made;
}

// The buffers draw_sprites() and draw_rects() share.
detail::BatchBuffers &shared_buffers() {
    static detail::BatchBuffers buffers;
    return buffers;
}

// WARNING (src/rmp/CLAUDE.md, "rmp::ecs"): the same arithmetic in the same
// order as DrawTexturePro(), or the pixels differ; ui_render_test holds it.
// What the vertex shader does is DrawTexturePro()'s arithmetic, written the
// same way: a source of no width and height is the whole texture, a negative
// width flips, a negative height flips by moving the source's top, a
// destination of no size is the source's, a negative one is its size, and the
// rotation is only worked out when there is one. `rects` draws the size
// alone, with the default white texture, as DrawRectanglePro() does.
constexpr std::string_view VERTEX = R"(
layout(location = 0) in vec2 corner;
layout(location = 1) in vec4 placement;
layout(location = 2) in vec3 pivot;
layout(location = 3) in vec4 source;
layout(location = 4) in vec4 tint;
uniform mat4 mvp;
uniform vec2 textureSize;
uniform int rects;
out vec2 fragTexCoord;
out vec4 fragColor;
void main()
{
    vec2 size = placement.zw;
    vec2 uv = vec2(0.0);
    if (rects == 0) {
        vec4 src = source;
        if (src.z == 0.0 && src.w == 0.0) src = vec4(0.0, 0.0, textureSize);
        bool flipX = src.z < 0.0;
        float w = abs(src.z);
        float y = src.w < 0.0 ? src.y - src.w : src.y;
        if (size.x == 0.0 && size.y == 0.0) size = vec2(w, abs(src.w));
        float left = flipX ? (src.x + w)/textureSize.x : src.x/textureSize.x;
        float right = flipX ? src.x/textureSize.x : (src.x + w)/textureSize.x;
        uv = vec2(corner.x < 0.5 ? left : right,
                  corner.y < 0.5 ? y/textureSize.y : (y + src.w)/textureSize.y);
    }
    size = abs(size);
    vec2 p;
    if (pivot.z == 0.0) {
        float x = placement.x - pivot.x;
        float y = placement.y - pivot.y;
        p = vec2(corner.x < 0.5 ? x : x + size.x, corner.y < 0.5 ? y : y + size.y);
    } else {
        float a = pivot.z*0.017453292519943295;
        float s = sin(a);
        float c = cos(a);
        float dx = corner.x < 0.5 ? -pivot.x : -pivot.x + size.x;
        float dy = corner.y < 0.5 ? -pivot.y : -pivot.y + size.y;
        p = vec2(placement.x + dx*c - dy*s, placement.y + dx*s + dy*c);
    }
    fragTexCoord = uv;
    fragColor = tint;
    gl_Position = mvp*vec4(p, 0.0, 1.0);
}
)";

// raylib's default fragment shader, whose diffuse colour is white: the texel
// times the vertex colour.
constexpr std::string_view FRAGMENT = R"(
in vec2 fragTexCoord;
in vec4 fragColor;
uniform sampler2D texture0;
out vec4 finalColor;
void main()
{
    finalColor = texture(texture0, fragTexCoord)*fragColor;
}
)";

// draw_one_by_one_for_tests(): the tests' way to the fallback on a GPU.
struct {
    bool one_by_one = false;
} forced;

// Instances need OpenGL 3.3 or ES 3.0. 2.1 and ES 2.0 have them only through
// extensions raylib does not tell us about, and 1.1 and the software renderer
// not at all.
bool instancing() {
    const int version = rlGetVersion();
    return !forced.one_by_one &&
        (version == RL_OPENGL_33 || version == RL_OPENGL_43 ||
         version == RL_OPENGL_ES_30);
}

// RMP_COVERAGE_OFF(OpenGL 3.3 or ES 3.0: the coverage build draws with raylib's software renderer; ui_render_test draws these on Mesa)
// The program, made on first use. False, and said once, when the driver
// refused it: a condition of the machine, so a TraceLog.
bool ready() {
    Program &p = program();
    if (p.tried) return p.shader.valid();
    p.tried = true;
    const bool es = rlGetVersion() == RL_OPENGL_ES_30;
    const std::string head =
        es ? "#version 300 es\nprecision highp float;\n" : "#version 330\n";
    const std::string vertex = head + std::string(VERTEX);
    const std::string fragment =
        (es ? "#version 300 es\nprecision mediump float;\n" : "#version 330\n") +
        std::string(FRAGMENT);
    p.shader = rmp::assets::detail::make_shader(vertex, fragment);
    if (!p.shader.valid()) {
        TraceLog(
            LOG_WARNING,
            "ECS: the instancing shader did not build: sprites are drawn one by one");
        return false;
    }
    p.mvp = GetShaderLocation(p.shader, "mvp");
    p.texture_size = GetShaderLocation(p.shader, "textureSize");
    p.rects = GetShaderLocation(p.shader, "rects");
    return true;
}

// A ring's array of attributes over the corners and its instance buffer, and
// the indices. The vertex array has to be bound while they are set: that is
// what it records, the index buffer too, so that one is made the first time
// here, where an array is bound, and is not unbound before the array is.
void point_attributes(detail::BatchBuffers &buffers, unsigned vao, unsigned vbo) {
    rlEnableVertexArray(vao);
    if (buffers.indices == 0) {
        buffers.indices = rlLoadVertexBufferElement(
            INDICES.data(), static_cast<int>(sizeof(INDICES)), false);
    } else {
        rlEnableVertexBufferElement(buffers.indices);
    }
    rlEnableVertexBuffer(buffers.corners);
    rlSetVertexAttribute(0, 2, RL_FLOAT, false, 0, 0);
    rlEnableVertexAttribute(0);
    rlEnableVertexBuffer(vbo);
    rlSetVertexAttribute(1, 4, RL_FLOAT, false, STRIDE,
                         static_cast<int>(offsetof(SpriteInstance, position)));
    rlSetVertexAttribute(2, 3, RL_FLOAT, false, STRIDE,
                         static_cast<int>(offsetof(SpriteInstance, origin)));
    rlSetVertexAttribute(3, 4, RL_FLOAT, false, STRIDE,
                         static_cast<int>(offsetof(SpriteInstance, source)));
    rlSetVertexAttribute(4, 4, RL_UNSIGNED_BYTE, true, STRIDE,
                         static_cast<int>(offsetof(SpriteInstance, tint)));
    for (unsigned index = 1; index <= 4; ++index) {
        rlEnableVertexAttribute(index);
        rlSetVertexAttributeDivisor(index, 1);
    }
    rlDisableVertexArray();
    rlDisableVertexBuffer();
}

// The next ring, able to hold `count` sprites, with them in it. A ring that
// is too small is made again, twice what it has to hold, so a crowd that
// grows a little each frame is not reloaded each frame.
detail::BatchBuffers::Ring &upload(detail::BatchBuffers &buffers RMP_LIFETIMEBOUND,
                                   std::span<const SpriteInstance> sprites) {
    if (buffers.corners == 0) {
        buffers.corners =
            rlLoadVertexBuffer(CORNERS.data(), static_cast<int>(sizeof(CORNERS)), false);
    }
    detail::BatchBuffers::Ring &ring = buffers.rings[buffers.next];
    buffers.next = (buffers.next + 1) % buffers.rings.size();
    const auto bytes = static_cast<int>(sprites.size_bytes());
    if (ring.capacity < sprites.size()) {
        if (ring.vao != 0) rlUnloadVertexArray(ring.vao);
        if (ring.vbo != 0) rlUnloadVertexBuffer(ring.vbo);
        ring.capacity =
            std::min(MOST_A_CALL, std::max<std::size_t>(sprites.size() * 2, 256));
        ring.vbo =
            rlLoadVertexBuffer(nullptr, static_cast<int>(ring.capacity) * STRIDE, true);
        ring.vao = rlLoadVertexArray();
        point_attributes(buffers, ring.vao, ring.vbo);
    }
    rlUpdateVertexBuffer(ring.vbo, sprites.data(), bytes, 0);
    return ring;
}

void draw_instanced(detail::BatchBuffers &buffers,
                    std::span<const SpriteInstance> sprites, unsigned texture,
                    Vector2 texture_size, bool rects) {
    // What raylib has gathered goes first, so the order on the screen is the
    // order of the calls.
    rlDrawRenderBatchActive();
    const Program &p = program();
    // As DrawMesh() does: the transform of an rlPushMatrix() in force, then
    // the camera's, then the projection.
    const Matrix mvp =
        MatrixMultiply(MatrixMultiply(rlGetMatrixTransform(), rlGetMatrixModelview()),
                       rlGetMatrixProjection());
    const ::Shader &shader = p.shader;
    rlEnableShader(shader.id);
    rlSetUniformMatrix(p.mvp, mvp);
    const std::array<float, 2> size{ texture_size.x, texture_size.y };
    rlSetUniform(p.texture_size, size.data(), RL_SHADER_UNIFORM_VEC2, 1);
    const int mode = rects ? 1 : 0;
    rlSetUniform(p.rects, &mode, RL_SHADER_UNIFORM_INT, 1);
    rlActiveTextureSlot(0);
    rlEnableTexture(texture);
    for (std::size_t from = 0; from < sprites.size(); from += MOST_A_CALL) {
        const std::span<const SpriteInstance> part =
            sprites.subspan(from, std::min(MOST_A_CALL, sprites.size() - from));
        const detail::BatchBuffers::Ring &ring = upload(buffers, part);
        rlEnableVertexArray(ring.vao);
        rlDrawVertexArrayElementsInstanced(0, static_cast<int>(INDICES.size()), nullptr,
                                           static_cast<int>(part.size()));
    }
    rlDisableVertexArray();
    rlDisableTexture();
    rlDisableShader();
}
// RMP_COVERAGE_ON

// The rule the shader follows, for the sprites drawn one by one.
Rectangle source_of(const SpriteInstance &sprite, const Texture2D &texture) {
    if (sprite.source.width == 0 && sprite.source.height == 0) {
        return Rectangle{ 0, 0, static_cast<float>(texture.width),
                          static_cast<float>(texture.height) };
    }
    return sprite.source;
}

void sprites_one_by_one(const Texture2D &texture,
                        std::span<const SpriteInstance> sprites) {
    for (const SpriteInstance &sprite : sprites) {
        const Rectangle source = source_of(sprite, texture);
        Vector2 size = sprite.size;
        if (size.x == 0 && size.y == 0)
            size = { std::fabs(source.width), std::fabs(source.height) };
        DrawTexturePro(texture, source,
                       { sprite.position.x, sprite.position.y, size.x, size.y },
                       sprite.origin, sprite.rotation, sprite.tint);
    }
}

void rects_one_by_one(std::span<const SpriteInstance> rects) {
    for (const SpriteInstance &rect : rects) {
        DrawRectanglePro({ rect.position.x, rect.position.y, std::fabs(rect.size.x),
                           std::fabs(rect.size.y) },
                         rect.origin, rect.rotation, rect.tint);
    }
}

void draw_with(detail::BatchBuffers &buffers, const Texture2D &texture,
               std::span<const SpriteInstance> sprites) {
    if (sprites.empty() || texture.id == 0 || !rmp::app::detail::window_open()) return;
    if (instancing() && ready()) {
        draw_instanced(
            buffers, sprites, texture.id,
            { static_cast<float>(texture.width), static_cast<float>(texture.height) },
            false);
        return;
    }
    sprites_one_by_one(texture, sprites);
}

void draw_rects_with(detail::BatchBuffers &buffers,
                     std::span<const SpriteInstance> rects) {
    if (rects.empty() || !rmp::app::detail::window_open()) return;
    if (instancing() && ready()) {
        draw_instanced(buffers, rects, rlGetTextureIdDefault(), { 1, 1 }, true);
        return;
    }
    rects_one_by_one(rects);
}

} // namespace

void detail::draw_one_by_one_for_tests(bool one_by_one) {
    forced.one_by_one = one_by_one;
}

SpriteBatch::SpriteBatch() = default;
SpriteBatch::~SpriteBatch() = default;
SpriteBatch::SpriteBatch(SpriteBatch &&other) noexcept = default;
SpriteBatch &SpriteBatch::operator=(SpriteBatch &&other) noexcept = default;

std::span<SpriteInstance> SpriteBatch::append(std::size_t count) {
    const std::size_t from = _sprites.size();
    _sprites.resize(from + count);
    return std::span<SpriteInstance>(_sprites).subspan(from);
}

void SpriteBatch::draw(const Texture2D &texture) {
    if (_buffers == nullptr) _buffers = std::make_unique<detail::BatchBuffers>();
    draw_with(*_buffers, texture, _sprites);
}

void SpriteBatch::draw() {
    if (_buffers == nullptr) _buffers = std::make_unique<detail::BatchBuffers>();
    draw_rects_with(*_buffers, _sprites);
}

void draw_sprites(const Texture2D &texture, std::span<const SpriteInstance> sprites) {
    draw_with(shared_buffers(), texture, sprites);
}

void draw_rects(std::span<const SpriteInstance> rects) {
    draw_rects_with(shared_buffers(), rects);
}

// ---------------------------------------------------------------------------
// The grid
// ---------------------------------------------------------------------------

namespace detail {

// Which cells a box covers, first to last on each axis.
struct CellSpan {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
};

struct GridData {
    std::vector<Rectangle> boxes;
    std::vector<unsigned> layers; // as long as `boxes` when built with them
    std::vector<unsigned> masks;
    bool filtered = false;

    // The cells, built by build(), so that a query only reads: `starts` holds
    // where each cell's run of boxes begins in `items` (cells + 1 entries); a
    // box with no cells -- one that is not finite -- is in none. `gridded`
    // false: no cells could describe the boxes within the budget, and every
    // walk is the loop over all of them.
    bool gridded = false;
    float cell = 64;
    int min_x = 0;
    int min_y = 0;
    int cols = 0;
    int rows = 0;
    std::vector<std::uint32_t> starts;
    std::vector<std::uint32_t> items;
    std::vector<CellSpan> spans;
    std::vector<unsigned char> placed;
    std::vector<std::uint32_t> cursor;

    // The pairs, found the first time pairs() is asked after build().
    bool paired = false;
    std::vector<Pair> pairs;
    std::vector<unsigned char> active;
    std::vector<std::uint32_t> firsts;
    std::vector<Pair> ordered;
};

} // namespace detail

namespace {

// A box the grid can place: finite numbers, its far corner too, and no
// negative size -- one would overlap in the loop and sit in no cell of the
// grid, and the pairs must not depend on which of the two found them.
bool usable(const Rectangle &box) {
    return std::isfinite(box.x) && std::isfinite(box.y) && std::isfinite(box.width) &&
        std::isfinite(box.height) && std::isfinite(box.x + box.width) &&
        std::isfinite(box.y + box.height) && box.width >= 0 && box.height >= 0;
}

// Overlapping, as objects' boxes do: sharing an edge is not touching.
bool overlap(const Rectangle &a, const Rectangle &b) {
    return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height &&
        b.y < a.y + a.height;
}

// floor(v / cell) as an int, or nothing for a value no int counts.
std::optional<int> cell_floor(float v, float cell) {
    const float f = std::floor(v / cell);
    constexpr float END = 2147483648.0f; // 2^31: [-2^31, 2^31) is int's range
    const bool in_range = f >= -END && f < END;
    if (!in_range) return std::nullopt;
    return static_cast<int>(f);
}

std::optional<detail::CellSpan> span_of(const Rectangle &box, float cell) {
    const std::optional<int> x0 = cell_floor(box.x, cell);
    const std::optional<int> y0 = cell_floor(box.y, cell);
    const std::optional<int> x1 = cell_floor(box.x + box.width, cell);
    const std::optional<int> y1 = cell_floor(box.y + box.height, cell);
    if (!x0 || !y0 || !x1 || !y1) return std::nullopt;
    return detail::CellSpan{ *x0, *y0, *x1, *y1 };
}

// The cells: the average box's size, doubled until the cells the boxes span
// fit a budget proportional to the boxes, then a counting sort of the boxes
// into them. collision.cpp's build_grid(), which says why each step is there.
void build_cells(detail::GridData &g) {
    g.gridded = false;
    g.starts.clear();
    g.items.clear();
    const std::size_t n = g.boxes.size();
    g.placed.assign(n, 0);
    for (std::size_t i = 0; i < n; ++i) g.placed[i] = usable(g.boxes[i]) ? 1 : 0;

    double total = 0;
    std::size_t counted = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (g.placed[i] == 0) continue;
        total += std::max(g.boxes[i].width, g.boxes[i].height);
        ++counted;
    }
    if (counted == 0) return;
    g.cell = std::clamp(static_cast<float>(total / static_cast<double>(counted)), 8.0f,
                        2048.0f);

    const auto budget = static_cast<std::int64_t>(n) * 4 + 1024;
    bool fits = false;
    for (int step = 0; step < 64 && !fits; ++step) {
        g.spans.assign(n, detail::CellSpan{});
        detail::CellSpan all{ INT_MAX, INT_MAX, INT_MIN, INT_MIN };
        bool spanned = true;
        for (std::size_t i = 0; i < n && spanned; ++i) {
            if (g.placed[i] == 0) continue;
            const std::optional<detail::CellSpan> s = span_of(g.boxes[i], g.cell);
            if (!s) {
                spanned = false;
                break;
            }
            g.spans[i] = *s;
            all = detail::CellSpan{ std::min(all.x0, s->x0), std::min(all.y0, s->y0),
                                    std::max(all.x1, s->x1), std::max(all.y1, s->y1) };
        }
        if (spanned) {
            const std::int64_t cols = std::int64_t{ all.x1 } - all.x0 + 1;
            const std::int64_t rows = std::int64_t{ all.y1 } - all.y0 + 1;
            if (cols > 0 && rows > 0 && cols <= budget && rows <= budget / cols) {
                g.min_x = all.x0;
                g.min_y = all.y0;
                g.cols = static_cast<int>(cols);
                g.rows = static_cast<int>(rows);
                fits = true;
            }
        }
        if (!fits) g.cell *= 2;
    }
    if (!fits) return;

    const auto cells =
        static_cast<std::size_t>(g.cols) * static_cast<std::size_t>(g.rows);
    const auto index_of = [&g](int cx, int cy) {
        return static_cast<std::size_t>(cy - g.min_y) * static_cast<std::size_t>(g.cols) +
            static_cast<std::size_t>(cx - g.min_x);
    };
    g.starts.assign(cells + 1, 0);
    std::size_t total_items = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (g.placed[i] == 0) continue;
        const detail::CellSpan &s = g.spans[i];
        for (int cy = s.y0; cy <= s.y1; ++cy) {
            for (int cx = s.x0; cx <= s.x1; ++cx) {
                ++g.starts[index_of(cx, cy) + 1];
                ++total_items;
            }
        }
    }
    for (std::size_t c = 0; c < cells; ++c) g.starts[c + 1] += g.starts[c];
    g.items.assign(total_items, 0);
    g.cursor.assign(g.starts.begin(), g.starts.end() - 1);
    for (std::size_t i = 0; i < n; ++i) {
        if (g.placed[i] == 0) continue;
        const detail::CellSpan &s = g.spans[i];
        for (int cy = s.y0; cy <= s.y1; ++cy) {
            for (int cx = s.x0; cx <= s.x1; ++cx) {
                g.items[g.cursor[index_of(cx, cy)]++] = static_cast<std::uint32_t>(i);
            }
        }
    }
    g.gridded = true;
}

// The pairs in (a, b) order: a counting sort on `a`, then each run of one `a`
// sorted by `b`. collision.cpp's order_pairs().
void order_pairs(detail::GridData &g) {
    std::vector<Pair> &pairs = g.pairs;
    if (pairs.size() < 2) return;
    const std::size_t n = g.boxes.size();
    g.firsts.assign(n + 1, 0);
    for (const Pair &p : pairs) ++g.firsts[p.a + 1];
    for (std::size_t i = 1; i < g.firsts.size(); ++i) g.firsts[i] += g.firsts[i - 1];
    g.ordered.resize(pairs.size());
    for (const Pair &p : pairs) g.ordered[g.firsts[p.a]++] = p;
    std::size_t from = 0;
    for (std::size_t a = 0; a < n; ++a) {
        const std::size_t to = g.firsts[a];
        if (to - from > 1) {
            std::sort(g.ordered.begin() + static_cast<std::ptrdiff_t>(from),
                      g.ordered.begin() + static_cast<std::ptrdiff_t>(to),
                      [](const Pair &x, const Pair &y) { return x.b < y.b; });
        }
        from = to;
    }
    pairs.swap(g.ordered);
}

void find_pairs(detail::GridData &g) {
    g.paired = true;
    g.pairs.clear();
    const std::size_t n = g.boxes.size();
    if (n < 2) return;

    // Who can meet anybody at all, as the collision pass filters before it
    // looks at a pair: with layers, a box whose mask touches no layer here
    // and whose layer no mask touches takes part in no pair.
    g.active.assign(n, 1);
    if (g.filtered) {
        unsigned any_layer = 0;
        unsigned any_mask = 0;
        for (std::size_t i = 0; i < n; ++i) {
            any_layer |= g.layers[i];
            any_mask |= g.masks[i];
        }
        if ((any_layer & any_mask) == 0) return;
        for (std::size_t i = 0; i < n; ++i) {
            g.active[i] =
                (g.masks[i] & any_layer) != 0 || (g.layers[i] & any_mask) != 0 ? 1 : 0;
        }
    }
    const auto meets = [&g](std::size_t a, std::size_t b) {
        if (g.active[a] == 0 || g.active[b] == 0) return false;
        if (g.filtered && (g.masks[a] & g.layers[b]) == 0 &&
            (g.masks[b] & g.layers[a]) == 0)
            return false;
        return usable(g.boxes[a]) && usable(g.boxes[b]) &&
            overlap(g.boxes[a], g.boxes[b]);
    };

    // Past every pair, the cells are no help: the loop costs less.
    std::int64_t in_cells = 0;
    if (g.gridded) {
        for (std::size_t c = 0; c + 1 < g.starts.size(); ++c) {
            const auto k = static_cast<std::int64_t>(g.starts[c + 1] - g.starts[c]);
            in_cells += k * (k - 1) / 2;
        }
    }
    const auto every_pair =
        static_cast<std::int64_t>(n) * static_cast<std::int64_t>(n - 1) / 2;
    if (!g.gridded || in_cells > every_pair) {
        for (std::size_t a = 0; a < n; ++a) {
            if (g.active[a] == 0) continue;
            for (std::size_t b = a + 1; b < n; ++b) {
                if (meets(a, b))
                    g.pairs.push_back(Pair{ static_cast<std::uint32_t>(a),
                                            static_cast<std::uint32_t>(b) });
            }
        }
        return;
    }
    const auto cells =
        static_cast<std::size_t>(g.cols) * static_cast<std::size_t>(g.rows);
    for (std::size_t c = 0; c < cells; ++c) {
        const int cx = g.min_x + static_cast<int>(c % static_cast<std::size_t>(g.cols));
        const int cy = g.min_y + static_cast<int>(c / static_cast<std::size_t>(g.cols));
        for (std::uint32_t i = g.starts[c]; i < g.starts[c + 1]; ++i) {
            if (g.active[g.items[i]] == 0) continue;
            for (std::uint32_t j = i + 1; j < g.starts[c + 1]; ++j) {
                const std::uint32_t a = std::min(g.items[i], g.items[j]);
                const std::uint32_t b = std::max(g.items[i], g.items[j]);
                // WARNING (src/rmp/CLAUDE.md, "rmp::ecs"): once, by the first
                // cell the two share -- the corner of their spans' overlap -- or
                // a pair comes out twice and the order is not the loop's.
                const detail::CellSpan &sa = g.spans[a];
                const detail::CellSpan &sb = g.spans[b];
                if (cx != std::max(sa.x0, sb.x0) || cy != std::max(sa.y0, sb.y0))
                    continue;
                if (meets(a, b)) g.pairs.push_back(Pair{ a, b });
            }
        }
    }
    order_pairs(g);
}

// CRITICAL (src/rmp/CLAUDE.md, "rmp::ecs"): nothing here writes to the grid.
// rmp/ecs.h promises any number of threads may query one grid at once.
// The boxes a query reaches, each once, sorted: through the cells it covers,
// or every box when there are none. It reads the grid and writes only `out`,
// so any number of threads may query one grid at once (rmp/ecs.h): a box that
// spans several of the cells is taken in one of them alone, the first cell
// its span and the area's share -- the corner rule the pairs follow, where a
// stamp per box used to say "seen" and made every query a write.
template <class Hit>
void query_with(const detail::GridData &g, Rectangle area,
                std::vector<std::uint32_t> &out, const Hit &hit) {
    out.clear();
    const std::size_t n = g.boxes.size();
    if (!g.gridded) {
        for (std::size_t i = 0; i < n; ++i) {
            if (usable(g.boxes[i]) && hit(g.boxes[i]))
                out.push_back(static_cast<std::uint32_t>(i));
        }
        return;
    }
    // The cells the area covers, cut to the grid's: an area past int's range
    // of cells still reaches every box. Each corner's cell is the float
    // quotient a box's is (span_of()), compared as a double, which holds both
    // exactly -- and floor(v / cell) only grows with v, so a box the area
    // overlaps always shares a cell with it.
    const auto cells_of = [&g](float from, float to, int first, int count, int &lo,
                               int &hi) {
        const double a = std::floor(from / g.cell);
        const double b = std::floor(to / g.cell);
        const double last = static_cast<double>(first) + count - 1;
        if (b < first || a > last) return false;
        lo = a < first ? first : static_cast<int>(a);
        hi = b > last ? first + count - 1 : static_cast<int>(b);
        return true;
    };
    int x0 = 0;
    int x1 = 0;
    int y0 = 0;
    int y1 = 0;
    if (!cells_of(area.x, area.x + area.width, g.min_x, g.cols, x0, x1) ||
        !cells_of(area.y, area.y + area.height, g.min_y, g.rows, y0, y1))
        return;
    for (int cy = y0; cy <= y1; ++cy) {
        for (int cx = x0; cx <= x1; ++cx) {
            const std::size_t c = static_cast<std::size_t>(cy - g.min_y) *
                    static_cast<std::size_t>(g.cols) +
                static_cast<std::size_t>(cx - g.min_x);
            for (std::uint32_t k = g.starts[c]; k < g.starts[c + 1]; ++k) {
                const std::uint32_t i = g.items[k];
                const detail::CellSpan &s = g.spans[i];
                if (cx != std::max(s.x0, x0) || cy != std::max(s.y0, y0)) continue;
                if (hit(g.boxes[i])) out.push_back(i);
            }
        }
    }
    std::ranges::sort(out);
}

} // namespace

Grid::Grid() : _data(std::make_unique<detail::GridData>()) {}
Grid::~Grid() = default;
Grid::Grid(Grid &&other) noexcept = default;
Grid &Grid::operator=(Grid &&other) noexcept = default;

void Grid::build(std::span<const Rectangle> boxes) {
    if (_data == nullptr) _data = std::make_unique<detail::GridData>();
    detail::GridData &g = *_data;
    g.boxes.assign(boxes.begin(), boxes.end());
    g.layers.clear();
    g.masks.clear();
    g.filtered = false;
    g.paired = false;
    // The cells now, not at the first walk: a query only reads.
    build_cells(g);
}

void Grid::build(std::span<const Rectangle> boxes, std::span<const unsigned> layers,
                 std::span<const unsigned> masks) {
    build(boxes);
    detail::GridData &g = *_data;
    g.filtered = true;
    g.layers.assign(boxes.size(), 0);
    g.masks.assign(boxes.size(), 0);
    std::copy_n(layers.begin(), std::min(layers.size(), boxes.size()), g.layers.begin());
    std::copy_n(masks.begin(), std::min(masks.size(), boxes.size()), g.masks.begin());
}

std::span<const Pair> Grid::pairs() {
    if (_data == nullptr) return {};
    if (!_data->paired) find_pairs(*_data);
    return _data->pairs;
}

void Grid::query(Rectangle area, std::vector<std::uint32_t> &out) const {
    out.clear();
    if (_data == nullptr || !usable(area)) return;
    query_with(*_data, area, out,
               [&area](const Rectangle &box) { return overlap(area, box); });
}

void Grid::query(Vector2 point, std::vector<std::uint32_t> &out) const {
    out.clear();
    if (_data == nullptr || !std::isfinite(point.x) || !std::isfinite(point.y)) return;
    // Inside as raylib's CheckCollisionPointRec() has it: the left and top
    // edges in, the right and bottom out.
    query_with(*_data, Rectangle{ point.x, point.y, 0, 0 }, out,
               [&point](const Rectangle &box) {
                   return point.x >= box.x && point.x < box.x + box.width &&
                       point.y >= box.y && point.y < box.y + box.height;
               });
}

// ---------------------------------------------------------------------------
// Moving against the map: move_through_map() and push_out() in
// src/rmp/scene/object.cpp, which say why each step is there, on a box.
// WARNING (src/rmp/CLAUDE.md, "rmp::ecs"): change the two together.
// ---------------------------------------------------------------------------

namespace {

constexpr int CONTACT_BISECTIONS = 12; // half a cell / 4096: well under a pixel
constexpr float MAX_STEPS = 4096;

// Out of the solid cells the shortest way among the four, up to a cell plus
// its own size, up winning a tie. Unmoved when there is no way out.
void push_out(Rectangle &box, const Tilemap &map, float cell) {
    const float reach = cell + std::max(box.width, box.height);
    constexpr std::array<Vector2, 4> DIRECTIONS{
        { { 0, -1 }, { -1, 0 }, { 1, 0 }, { 0, 1 } }
    };
    float best = 0;
    Vector2 best_direction{};
    const Vector2 start{ box.x, box.y };
    const auto at = [&box, &start](Vector2 d, float distance) {
        box.x = start.x + d.x * distance;
        box.y = start.y + d.y * distance;
    };
    for (const Vector2 &d : DIRECTIONS) {
        float out = 0;
        const int pixels = static_cast<int>(std::min(reach, 4096.0f));
        for (int px = 1; px <= pixels; ++px) {
            at(d, static_cast<float>(px));
            if (!map.solid_in(box)) {
                out = static_cast<float>(px);
                break;
            }
        }
        if (out == 0) continue;
        float lo = out - 1;
        float hi = out;
        for (int i = 0; i < CONTACT_BISECTIONS; ++i) {
            const float mid = (lo + hi) / 2;
            at(d, mid);
            if (map.solid_in(box))
                lo = mid;
            else
                hi = mid;
        }
        if (best == 0 || hi < best) {
            best = hi;
            best_direction = d;
        }
    }
    at(best_direction, best);
}

} // namespace

Moved move_box(const Tilemap &map, Rectangle box, Vector2 delta) {
    Moved moved{ .box = box };
    const float cell = tilemap::detail::smallest_cell(tilemap::detail::Access::data(map));
    // An axis moves only to a place a float holds, as an object's frame
    // refuses a step past float's end.
    const auto goes = [](float from, float travel) {
        return travel != 0 && std::isfinite(travel) && std::isfinite(from + travel);
    };
    if (cell <= 0 || !(box.width > 0) || !(box.height > 0)) {
        if (goes(box.x, delta.x)) moved.box.x += delta.x;
        if (goes(box.y, delta.y)) moved.box.y += delta.y;
        return moved;
    }
    if (map.solid_in(moved.box)) push_out(moved.box, map, cell);
    if (map.solid_in(moved.box)) {
        moved.buried = true;
        return moved;
    }
    const float limit = std::max(1.0f, std::min({ cell, box.width, box.height }) / 2);
    for (int axis = 0; axis < 2; ++axis) {
        const float travel = axis == 0 ? delta.x : delta.y;
        float &coordinate = axis == 0 ? moved.box.x : moved.box.y;
        if (!goes(coordinate, travel)) continue;
        const float wanted = std::ceil(std::fabs(travel) / limit);
        const int steps = static_cast<int>(std::min(wanted, MAX_STEPS));
        const float increment = travel / static_cast<float>(steps);
        for (int i = 0; i < steps; ++i) {
            const float from = coordinate;
            coordinate = from + increment;
            // 4096 steps summed in floats can round past float's end where
            // their sum would not: the last finite place is where it stops.
            if (!std::isfinite(coordinate)) {
                coordinate = from;
                break;
            }
            if (!map.solid_in(moved.box)) continue;
            float lo = 0;
            float hi = 1;
            for (int k = 0; k < CONTACT_BISECTIONS; ++k) {
                const float mid = (lo + hi) / 2;
                coordinate = from + (increment * mid);
                // `coordinate` is a reference into moved.box: every step moves
                // what solid_in() reads.
                if (map.solid_in(moved.box))
                    hi = mid;
                else
                    lo = mid;
            }
            coordinate = from + (increment * lo);
            if (axis == 0) {
                (travel > 0 ? moved.right : moved.left) = true;
            } else {
                (travel > 0 ? moved.floor : moved.ceiling) = true;
            }
            break;
        }
    }
    return moved;
}

} // namespace rmp::ecs
