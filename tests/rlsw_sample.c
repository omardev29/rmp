/* ---------------------------------------------------------------------------
 * raylib's software renderer (thirdparty/raylib/src/external/rlsw.h), reached
 * below its API for tests/rlsw_test.cpp: one texel lookup, and squares drawn
 * on a small framebuffer of its own and read back.
 *
 * rlsw.h is C and does not compile as C++, so the call is made here. It is
 * compiled into this file a second time with every function static (SWAPI), so
 * nothing clashes with the copy inside raylib when raylib is the PLATFORM=Memory
 * build, and its static helpers -- sw_texture_sample_nearest among them -- can
 * be called by name. Built quietly, like raylib itself (CMakeLists.txt).
 *
 * Two of its functions are defined without SWAPI, so SWAPI cannot make them
 * static, and they are renamed here instead: the coverage build links this
 * file with raylib's PLATFORM=Memory archive, which defines both too, and
 * failed with "multiple definition of `swGetIntegerv'" -- the one build of
 * unit_test whose raylib carries the software renderer.
 * ------------------------------------------------------------------------- */

/* rlsw's own knobs, under their own names. */
#define SWAPI static /* NOLINT(readability-identifier-naming): rlsw.h reads SWAPI */
/* NOLINTNEXTLINE(readability-identifier-naming): rlsw.h reads RLSW_IMPLEMENTATION */
#define RLSW_IMPLEMENTATION
/* NOLINTNEXTLINE(readability-identifier-naming): renames rlsw.h's swGetIntegerv */
#define swGetIntegerv rmp_test_sw_get_integerv
/* NOLINTNEXTLINE(readability-identifier-naming): renames rlsw.h's swTexStorage2D */
#define swTexStorage2D rmp_test_sw_tex_storage_2d
#include "external/rlsw.h"

int rmp_test_rlsw_nearest(const unsigned char *rgba, int width, int height, float u,
                          float v, float out[4]);
int rmp_test_rlsw_quads(int width, int height, const unsigned char *texture,
                        int texture_width, int texture_height, const int *scissor,
                        const float *quads, int count, unsigned char *out);

/* The renderer, started once for every helper below -- as raylib starts it:
 * swInit() is what fills the table a byte becomes a channel through -- because
 * it says so on stdout, and a second swInit() would lose the first one's
 * memory; closed at exit -- and its framebuffer made width x height.
 *
 * Not under clang's static analyzer (`__clang_analyzer__`, which only it
 * defines): from here it walks swInit()'s and swResize()'s allocations inside
 * rlsw.h and reports states rlsw never reaches -- a texture with no pixels and
 * a size already recorded, a pool freed twice by an swInit() that failed
 * halfway -- in code that is raylib's and not ours to annotate. Which of them
 * it reports moved with the order of the lines in this file. Our own code
 * below is analysed whole; only these two calls are not followed. */
static int rmp_test_rlsw_frame(int width, int height) {
#ifdef __clang_analyzer__
    (void)width;
    (void)height;
    return 1;
#else
    static int started = 0;
    if (!started) {
        if (!swInit(1, 1)) return 0;
        started = 1;
        atexit(swClose);
    }
    return swResize(width, height);
#endif
}

/* The colour the nearest-texel lookup gives at (u, v) on a width x height RGBA8
 * texture that clamps at its edges, 0..1 a channel; 0 when it could not be made. */
int rmp_test_rlsw_nearest(const unsigned char *rgba, int width, int height, float u,
                          float v, float out[4]) {
    sw_texture_t texture = {
        .minFilter = SW_NEAREST,
        .magFilter = SW_NEAREST,
        .sWrap = SW_CLAMP,
        .tWrap = SW_CLAMP,
    };
    if (!rmp_test_rlsw_frame(1, 1)) return 0;
    const int made =
        sw_texture_alloc(&texture, rgba, width, height, SW_PIXELFORMAT_COLOR_R8G8B8A8);
    if (made) sw_texture_sample_nearest(out, &texture, u, v);
    sw_texture_free(&texture);
    return made;
}

/* Quads drawn on a width x height framebuffer, read back as RGBA8 into `out`
 * (width * height * 4 bytes, the first row the top one); 0 when the renderer
 * could not be sized. As raylib draws in 2D: an orthographic projection in
 * pixels, y down, the standard alpha blend on (raylib's BLEND_ALPHA), and the
 * frame cleared to opaque black first. `texture` (texture_width x
 * texture_height RGBA8, nearest, clamped) is bound when it is not NULL;
 * `scissor` (x, y, width, height, from the bottom left as GL counts) is on
 * when it is not NULL. Each quad is twelve floats: x0 y0 x1 y1, u0 v0 u1 v1,
 * and its colour r g b a, 0..255. */
int rmp_test_rlsw_quads(int width, int height, const unsigned char *texture,
                        int texture_width, int texture_height, const int *scissor,
                        const float *quads, int count, unsigned char *out) {
    if (!rmp_test_rlsw_frame(width, height)) return 0;
    swViewport(0, 0, width, height);
    swMatrixMode(SW_PROJECTION);
    swLoadIdentity();
    /* x from 0 at the left to the width, y from 0 at the top to the height. */
    const double right = width;
    const double bottom = height;
    swOrtho(0, right, bottom, 0, -1, 1);
    swMatrixMode(SW_MODELVIEW);
    swLoadIdentity();
    swDisable(SW_SCISSOR_TEST);
    swClearColor(0, 0, 0, 1);
    swClear(SW_COLOR_BUFFER_BIT);

    /* The texture made as rmp_test_rlsw_nearest() makes it, and bound by
     * hand: the pool behind swGenTextures() is the renderer's to keep. */
    sw_texture_t made = {
        .minFilter = SW_NEAREST,
        .magFilter = SW_NEAREST,
        .sWrap = SW_CLAMP,
        .tWrap = SW_CLAMP,
    };
    if (texture != NULL) {
        if (!sw_texture_alloc(&made, texture, texture_width, texture_height,
                              SW_PIXELFORMAT_COLOR_R8G8B8A8)) {
            return 0;
        }
        RLSW.boundTexture = &made;
        swEnable(SW_TEXTURE_2D);
    } else {
        swDisable(SW_TEXTURE_2D);
    }
    swEnable(SW_BLEND);
    swBlendFunc(SW_SRC_ALPHA, SW_ONE_MINUS_SRC_ALPHA);
    if (scissor != NULL) {
        swEnable(SW_SCISSOR_TEST);
        swScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
    }

    for (size_t i = 0; i < (size_t)count; i++) {
        const float *q = &quads[i * 12];
        swBegin(SW_QUADS);
        swColor4ub((uint8_t)q[8], (uint8_t)q[9], (uint8_t)q[10], (uint8_t)q[11]);
        swTexCoord2f(q[4], q[5]);
        swVertex2f(q[0], q[1]);
        swTexCoord2f(q[4], q[7]);
        swVertex2f(q[0], q[3]);
        swTexCoord2f(q[6], q[7]);
        swVertex2f(q[2], q[3]);
        swTexCoord2f(q[6], q[5]);
        swVertex2f(q[2], q[1]);
        swEnd();
    }

    swDisable(SW_SCISSOR_TEST);
    swReadPixels(0, 0, width, height, SW_RGBA, SW_UNSIGNED_BYTE, out);
    /* rlsw hands its framebuffer over as BGRA (RLSW_FRAMEBUFFER_OUTPUT_BGRA, on
     * by default, for the platform's blit): red and blue back in their places. */
    for (size_t i = 0; i < (size_t)width * (size_t)height; i++) {
        const unsigned char blue = out[i * 4];
        out[i * 4] = out[i * 4 + 2];
        out[i * 4 + 2] = blue;
    }
    if (texture != NULL) {
        swDisable(SW_TEXTURE_2D);
        RLSW.boundTexture = NULL;
        sw_texture_free(&made);
    }
    return 1;
}
