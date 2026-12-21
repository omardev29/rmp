/* Why does one instanced draw lose to raylib's batch on some GPUs?
 *
 * The same 100 000 bunnies, the same 48-byte sprites rmp::ecs uploads and
 * the same vertex arithmetic, drawn in several ways; each way's frame, the
 * processor's part of it and the GPU's own time for the draw (a timer query):
 *
 *   batch    raylib's batch: DrawTexture() a sprite, four corners from the CPU
 *   inst6    what rmp::ecs did: one instanced draw, six vertices an instance
 *   index4   what rmp::ecs does since rmp #121: four corners and six indices
 *   strip4   the same instances, a strip of four vertices each
 *   pull6    no instances: 6 n vertices, each reading its sprite from a
 *            buffer texture by gl_VertexID
 *   pull4    the same, four vertices a sprite and one fixed index buffer
 *   orphan6  inst6 with its buffer made new every frame, not written in place
 *
 * PROBE_N (100000), PROBE_FRAMES (200), PROBE_WAYS ("batch inst6 ..."). */
#include "raylib.h"
#include "raymath.h"
#include "rlgl.h"
#include "external/glad.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const float W = 800.0f, H = 450.0f, STEP = 1.0f / 60.0f;
enum { WARM = 40, MAX_FRAMES = 2000, QUERIES = 8 };

typedef struct { /* rmp::ecs::SpriteInstance, byte for byte */
    Vector2 position, size, origin;
    float rotation;
    Rectangle source;
    Color tint;
} Sprite;
_Static_assert(sizeof(Sprite) == 48, "three texels of 16 bytes");

/* The vertex shader of src/rmp/ecs/ecs.cpp, its inputs given by HEAD. */
#define BODY \
    "uniform mat4 mvp;\nuniform vec2 textureSize;\n" \
    "out vec2 fragTexCoord;\nout vec4 fragColor;\n" \
    "void main()\n{\n    FETCH\n" \
    "    vec2 size = placement.zw;\n    vec4 src = source;\n" \
    "    if (src.z == 0.0 && src.w == 0.0) src = vec4(0.0, 0.0, textureSize);\n" \
    "    bool flipX = src.z < 0.0;\n    float w = abs(src.z);\n" \
    "    float y = src.w < 0.0 ? src.y - src.w : src.y;\n" \
    "    if (size.x == 0.0 && size.y == 0.0) size = vec2(w, abs(src.w));\n" \
    "    float left = flipX ? (src.x + w)/textureSize.x : src.x/textureSize.x;\n" \
    "    float right = flipX ? src.x/textureSize.x : (src.x + w)/textureSize.x;\n" \
    "    vec2 uv = vec2(corner.x < 0.5 ? left : right,\n" \
    "              corner.y < 0.5 ? y/textureSize.y : (y + src.w)/textureSize.y);\n" \
    "    size = abs(size);\n    vec2 p;\n" \
    "    if (pivot.z == 0.0) {\n" \
    "        float px = placement.x - pivot.x;\n        float py = placement.y - pivot.y;\n" \
    "        p = vec2(corner.x < 0.5 ? px : px + size.x, corner.y < 0.5 ? py : py + size.y);\n" \
    "    } else {\n" \
    "        float a = pivot.z*0.017453292519943295;\n" \
    "        float s = sin(a);\n        float c = cos(a);\n" \
    "        float dx = corner.x < 0.5 ? -pivot.x : -pivot.x + size.x;\n" \
    "        float dy = corner.y < 0.5 ? -pivot.y : -pivot.y + size.y;\n" \
    "        p = vec2(placement.x + dx*c - dy*s, placement.y + dx*s + dy*c);\n" \
    "    }\n" \
    "    fragTexCoord = uv;\n    fragColor = tint;\n" \
    "    gl_Position = mvp*vec4(p, 0.0, 1.0);\n}\n"

static const char *INSTANCED =
    "#version 330\n#define FETCH\n"
    "layout(location = 0) in vec2 corner;\nlayout(location = 1) in vec4 placement;\n"
    "layout(location = 2) in vec3 pivot;\nlayout(location = 3) in vec4 source;\n"
    "layout(location = 4) in vec4 tint;\n" BODY;
/* A sprite is three RGBA32UI texels: integers, so a colour whose bits read as
 * a NaN comes back as it went in. PER is the vertices a sprite has. */
#define PULLED(PER, CORNER) \
    "#version 330\nuniform usamplerBuffer sprites;\n" \
    "const vec2 CORNERS[6] = vec2[6](vec2(0,0), vec2(0,1), vec2(1,1), vec2(0,0), vec2(1,1), vec2(1,0));\n" \
    "#define FETCH int at = gl_VertexID/" PER "*3; int k = gl_VertexID%" PER "; " \
    "uvec4 t0 = texelFetch(sprites, at); uvec4 t1 = texelFetch(sprites, at + 1); " \
    "uvec4 t2 = texelFetch(sprites, at + 2); vec2 corner = " CORNER "; " \
    "vec4 placement = uintBitsToFloat(t0); vec3 pivot = uintBitsToFloat(t1.xyz); " \
    "vec4 source = uintBitsToFloat(uvec4(t1.w, t2.xyz)); " \
    "vec4 tint = vec4((uvec4(t2.w)>>uvec4(0u,8u,16u,24u))&255u)/255.0;\n" BODY
static const char *PULL6 = PULLED("6", "CORNERS[k]");
/* 0 top left, 1 bottom left, 2 bottom right, 3 top right, as raylib's quads. */
static const char *PULL4 = PULLED("4", "vec2(k >= 2 ? 1.0 : 0.0, k == 1 || k == 2 ? 1.0 : 0.0)");
static const char *FRAGMENT =
    "#version 330\nin vec2 fragTexCoord;\nin vec4 fragColor;\nuniform sampler2D texture0;\n"
    "out vec4 finalColor;\nvoid main() { finalColor = texture(texture0, fragTexCoord)*fragColor; }\n";

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}
static int ascending(const void *a, const void *b) {
    const double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
static double median(double *v, int n) {
    if (n == 0) return 0;
    qsort(v, (size_t)n, sizeof *v, ascending);
    return v[n / 2];
}
static int number(const char *name, int otherwise) {
    const char *v = getenv(name);
    return v != NULL && *v != 0 ? atoi(v) : otherwise;
}
static uint32_t lcg;
static float next(float lo, float hi) {
    lcg = lcg * 1664525U + 1013904223U;
    return lo + ((float)(lcg >> 8) / 16777216.0f) * (hi - lo);
}
static float whole(float x) { return (float)(int)x; } /* as DrawTexture() is given it */

static void attribute(GLuint index, GLint size, GLenum type, GLboolean unit, size_t at) {
    glVertexAttribPointer(index, size, type, unit, sizeof(Sprite), (const void *)at);
    glEnableVertexAttribArray(index);
    glVertexAttribDivisor(index, 1);
}

typedef struct { double frame, cpu, gpu; uint32_t picture; GLuint64 shaded; } Result;
#ifndef GL_VERTEX_SHADER_INVOCATIONS
#define GL_VERTEX_SHADER_INVOCATIONS 0x82F0 /* ARB_pipeline_statistics_query */
#endif

static Result play(const char *way, int n, int frames, Texture2D bunny) {
    static double frame_ms[MAX_FRAMES], cpu_ms[MAX_FRAMES], gpu_ms[MAX_FRAMES];
    int timed = 0, gpu_timed = 0;
    const int is_batch = strcmp(way, "batch") == 0, is_strip = strcmp(way, "strip4") == 0;
    const int is_pull6 = strcmp(way, "pull6") == 0, is_pull4 = strcmp(way, "pull4") == 0;
    const int is_index4 = strcmp(way, "index4") == 0;
    const int is_orphan = strcmp(way, "orphan6") == 0, is_pull = is_pull6 || is_pull4;
    const GLsizeiptr bytes = (GLsizeiptr)n * (GLsizeiptr)sizeof(Sprite);
    const float half_w = (float)bunny.width / 2, half_h = (float)bunny.height / 2;

    Vector2 *at = malloc(sizeof(Vector2) * (size_t)n), *speed = malloc(sizeof(Vector2) * (size_t)n);
    Sprite *sprites = calloc((size_t)n, sizeof(Sprite));
    lcg = 12345U;
    for (int i = 0; i < n; ++i) {
        at[i].x = next(0, W); at[i].y = next(0, H / 2);
        speed[i].x = next(-250, 250); speed[i].y = next(-250, 250);
    }

    GLuint program = 0, vao[2] = { 0 }, vbo[2] = { 0 }, tbo[2] = { 0 }, corners = 0, indices = 0;
    if (!is_batch) {
        program = rlLoadShaderProgram(is_pull6 ? PULL6 : is_pull4 ? PULL4 : INSTANCED, FRAGMENT);
        if (program == 0) { printf("PROBE_FAIL %s: the shader did not build\n", way); exit(1); }
        const float list[12] = { 0, 0, 0, 1, 1, 1, 0, 0, 1, 1, 1, 0 };
        const float quad4[8] = { 0, 0, 0, 1, 1, 1, 1, 0 };
        const unsigned short two[6] = { 0, 1, 2, 0, 2, 3 };
        const float strip[8] = { 0, 0, 0, 1, 1, 0, 1, 1 };
        glGenVertexArrays(2, vao); glGenBuffers(2, vbo);
        glGenBuffers(1, &corners);
        glBindBuffer(GL_ARRAY_BUFFER, corners);
        glBufferData(GL_ARRAY_BUFFER, is_strip || is_index4 ? (GLsizeiptr)sizeof strip : (GLsizeiptr)sizeof list,
                     is_index4 ? quad4 : is_strip ? strip : list, GL_STATIC_DRAW);
        if (is_pull4) {
            GLuint *ix = malloc(sizeof(GLuint) * 6 * (size_t)n);
            for (GLuint i = 0; i < (GLuint)n; ++i) {
                const GLuint quad[6] = { 0, 1, 2, 0, 2, 3 };
                for (int k = 0; k < 6; ++k) ix[6 * i + (GLuint)k] = 4 * i + quad[k];
            }
            glGenBuffers(1, &indices);
            glBindVertexArray(0);
            glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
            glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(sizeof(GLuint) * 6 * (size_t)n), ix, GL_STATIC_DRAW);
            free(ix);
        }
        if (is_pull) glGenTextures(2, tbo);
        for (int r = 0; r < 2; ++r) {
            glBindVertexArray(vao[r]);
            if (is_index4) {
                if (indices == 0) glGenBuffers(1, &indices);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
                glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof two, two, GL_STATIC_DRAW);
            }
            glBindBuffer(GL_ARRAY_BUFFER, vbo[r]);
            glBufferData(GL_ARRAY_BUFFER, bytes, NULL, GL_DYNAMIC_DRAW);
            if (is_pull) {
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_BUFFER, tbo[r]);
                glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32UI, vbo[r]);
                glActiveTexture(GL_TEXTURE0);
                if (is_pull4) glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indices);
            } else {
                attribute(1, 4, GL_FLOAT, GL_FALSE, offsetof(Sprite, position));
                attribute(2, 3, GL_FLOAT, GL_FALSE, offsetof(Sprite, origin));
                attribute(3, 4, GL_FLOAT, GL_FALSE, offsetof(Sprite, source));
                attribute(4, 4, GL_UNSIGNED_BYTE, GL_TRUE, offsetof(Sprite, tint));
                glBindBuffer(GL_ARRAY_BUFFER, corners);
                glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, NULL);
                glEnableVertexAttribArray(0);
            }
        }
        glBindVertexArray(0);
    }
    GLuint queries[QUERIES];
    glGenQueries(QUERIES, queries);

    Camera2D camera = { 0 };
    camera.zoom = (float)GetScreenWidth() / W;
    double last = now_ms();
    GLuint count_query = 0;
    GLuint64 shaded = 0;
    uint32_t picture = 2166136261U;
    for (int f = 0; f < WARM + frames; ++f) {
        const double start = now_ms();
        if (f > WARM) frame_ms[timed++] = start - last;
        last = start;
        for (int i = 0; i < n; ++i) {
            speed[i].y += 500 * STEP;
            at[i].x += speed[i].x * STEP; at[i].y += speed[i].y * STEP;
            if ((at[i].x - half_w < 0 && speed[i].x < 0) || (at[i].x + half_w > W && speed[i].x > 0)) speed[i].x = -speed[i].x;
            if ((at[i].y - half_h < 0 && speed[i].y < 0) || (at[i].y + half_h > H && speed[i].y > 0)) speed[i].y = -speed[i].y;
        }
        BeginDrawing();
        ClearBackground(BLACK);
        BeginMode2D(camera);
        rlDrawRenderBatchActive();
        /* The query of eight frames ago: ready, so reading it waits for nothing. */
        const GLuint query = queries[f % QUERIES];
        if (f >= WARM + QUERIES) {
            GLuint64 ns = 0;
            glGetQueryObjectui64v(query, GL_QUERY_RESULT, &ns);
            gpu_ms[gpu_timed++] = (double)ns / 1e6;
        }
        glBeginQuery(GL_TIME_ELAPSED, query);
        const int last_frame = f == WARM + frames - 1;
        if (last_frame) { glGenQueries(1, &count_query); glBeginQuery(GL_VERTEX_SHADER_INVOCATIONS, count_query); }
        if (is_batch) {
            for (int i = 0; i < n; ++i)
                DrawTexture(bunny, (int)(at[i].x - half_w), (int)(at[i].y - half_h), WHITE);
            rlDrawRenderBatchActive();
        } else {
            for (int i = 0; i < n; ++i) {
                sprites[i].position.x = whole(at[i].x - half_w);
                sprites[i].position.y = whole(at[i].y - half_h);
                sprites[i].tint = WHITE;
            }
            const int r = f % 2;
            const Matrix mvp = MatrixMultiply(rlGetMatrixModelview(), rlGetMatrixProjection());
            glBindBuffer(GL_ARRAY_BUFFER, vbo[r]);
            if (is_orphan) glBufferData(GL_ARRAY_BUFFER, bytes, NULL, GL_STREAM_DRAW);
            glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, sprites);
            rlEnableShader(program);
            rlSetUniformMatrix(glGetUniformLocation(program, "mvp"), mvp);
            glUniform2f(glGetUniformLocation(program, "textureSize"), (float)bunny.width, (float)bunny.height);
            if (is_pull) {
                glUniform1i(glGetUniformLocation(program, "sprites"), 1);
                glActiveTexture(GL_TEXTURE1);
                glBindTexture(GL_TEXTURE_BUFFER, tbo[r]);
            }
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, bunny.id);
            glBindVertexArray(vao[r]);
            if (is_pull6) glDrawArrays(GL_TRIANGLES, 0, 6 * n);
            else if (is_pull4) glDrawElements(GL_TRIANGLES, 6 * n, GL_UNSIGNED_INT, NULL);
            else if (is_index4) glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL, n);
            else if (is_strip) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n);
            else glDrawArraysInstanced(GL_TRIANGLES, 0, 6, n);
            glBindVertexArray(0);
            glBindTexture(GL_TEXTURE_2D, 0);
            rlDisableShader();
        }
        if (last_frame) glEndQuery(GL_VERTEX_SHADER_INVOCATIONS);
        glEndQuery(GL_TIME_ELAPSED);
        EndMode2D();
        if (f == WARM + frames - 1) {
            rlDrawRenderBatchActive();
            const Image shot = LoadImageFromScreen();
            const unsigned char *px = shot.data;
            for (int i = 0; i < shot.width * shot.height * 4; ++i) picture = (picture ^ px[i]) * 16777619U;
            UnloadImage(shot);
        }
        if (f > WARM) cpu_ms[timed - 1] = now_ms() - start;
        EndDrawing();
    }
    glGetQueryObjectui64v(count_query, GL_QUERY_RESULT, &shaded);
    glDeleteQueries(1, &count_query);
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) { printf("PROBE_FAIL %s: OpenGL error 0x%x\n", way, error); exit(1); }
    glDeleteQueries(QUERIES, queries);
    if (!is_batch) {
        rlUnloadShaderProgram(program);
        glDeleteVertexArrays(2, vao); glDeleteBuffers(2, vbo); glDeleteBuffers(1, &corners);
        if (is_pull) glDeleteTextures(2, tbo);
        if (is_pull4 || is_index4) glDeleteBuffers(1, &indices);
    }
    free(at); free(speed); free(sprites);
    return (Result){ median(frame_ms, timed), median(cpu_ms, timed), median(gpu_ms, gpu_timed), picture, shaded };
}

int main(void) {
    const int n = number("PROBE_N", 100000);
    int frames = number("PROBE_FRAMES", 200);
    if (frames < 2 * QUERIES) frames = 2 * QUERIES;
    if (frames > MAX_FRAMES) frames = MAX_FRAMES;
    enum { ROUNDS = 3, WAYS = 12 };
    char names[256];
    const char *asked = getenv("PROBE_WAYS");
    snprintf(names, sizeof names, "%s", asked != NULL && *asked != 0 ? asked : "batch inst6 index4 strip4 pull6 pull4");
    const char *ways[WAYS];
    int count = 0;
    for (char *w = strtok(names, " "); w != NULL && count < WAYS; w = strtok(NULL, " ")) ways[count++] = w;

    SetTraceLogLevel(LOG_WARNING);
    InitWindow(number("PROBE_WIDTH", 1280), number("PROBE_HEIGHT", 720), "crowd_probe");
    if (!IsWindowReady()) { printf("PROBE_FAIL no window\n"); return 1; }
    const Texture2D bunny = LoadTexture(PROBE_BUNNY);
    printf("\n%s\n%s\n%d sprites, %dx%d, %d frames, the median of %d rounds played in turn\n\n",
           (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION), n,
           GetScreenWidth(), GetScreenHeight(), frames, ROUNDS);
    static double frame[WAYS][ROUNDS], cpu[WAYS][ROUNDS], gpu[WAYS][ROUNDS];
    uint32_t picture[WAYS] = { 0 };
    GLuint64 shaded[WAYS] = { 0 };
    for (int r = 0; r < ROUNDS; ++r) {
        for (int w = 0; w < count; ++w) {
            const Result got = play(ways[w], n, frames, bunny);
            frame[w][r] = got.frame; cpu[w][r] = got.cpu; gpu[w][r] = got.gpu;
            picture[w] = got.picture; shaded[w] = got.shaded;
            fprintf(stderr, ".");
        }
    }
    fprintf(stderr, "\n");
    printf("way        frame ms   cpu ms   gpu draw ms   picture    vertices shaded a sprite\n");
    for (int w = 0; w < count; ++w)
        printf("%-9s %9.3f %8.3f %13.3f   %08x   %.2f\n", ways[w], median(frame[w], ROUNDS),
               median(cpu[w], ROUNDS), median(gpu[w], ROUNDS), picture[w], (double)shaded[w] / n);
    UnloadTexture(bunny);
    CloseWindow();
    return 0;
}
