/* ---------------------------------------------------------------------------
 * tests/perf/perf_raylib.c
 *
 * The plain-raylib half of the performance suite (tools/perf_check.py): the
 * cases tests/perf/perf_rmp.cpp plays, written the way a raylib game writes
 * them -- arrays and a loop -- so that the framework's overhead is the
 * difference. The same window, the same camera, the same fixed 1/60 s step,
 * the same random numbers. PERF_CASE: static, moving, orbit, bunnymark,
 * churn, map, ui_menu, ui_texts (the framework's other cases are measured against one of
 * these: tools/perf_check.py says which).
 * ------------------------------------------------------------------------- */

#include <raylib.h>
#include <rlgl.h>

#if defined(__has_include) && __has_include(<valgrind/callgrind.h>)
#include <valgrind/callgrind.h>
#define RMP_PERF_TOGGLE() CALLGRIND_TOGGLE_COLLECT
#else
#define RMP_PERF_TOGGLE() ((void)0)
#endif

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static const float WORLD_WIDTH = 800.0f;
static const float WORLD_HEIGHT = 450.0f;
static const float STEP = 1.0f / 60.0f;

/* The most objects and frames a case may ask for: the storage is fixed, so no
 * size read from the environment ever reaches an allocation. */
enum { MAX_OBJECTS = 100000, MAX_THINGS = MAX_OBJECTS * 2 + 64, MAX_FRAMES = 4096 };

typedef struct {
    Vector2 position;
    Vector2 velocity;
    Vector2 point;
    float radius;
    float angle;
    float speed;
    float rotation;
    float left;
    Color colour;
} Thing;

static uint32_t lcg_state = 12345U;
static float next_float(float lo, float hi) {
    lcg_state = lcg_state * 1664525U + 1013904223U;
    return lo + ((float)(lcg_state >> 8) / 16777216.0f) * (hi - lo);
}

/* A whole number from the environment, between 0 and a million, or the
 * fallback for anything else. */
static int env_int(const char *name, int fallback) {
    const char *value = getenv(name);
    if (value == NULL || *value == '\0') return fallback;
    char *end = NULL;
    const long got = strtol(value, &end, 10);
    if (*end != '\0' || got < 0 || got > 1000000) return fallback;
    return (int)got;
}

static Color colour_of(int i) {
    Color c = { (unsigned char)(i * 7), (unsigned char)(i * 13), (unsigned char)(i * 29),
                255 };
    return c;
}

static void bounce(Thing *t, float half_w, float half_h) {
    if (t->position.x - half_w < 0 && t->velocity.x < 0) t->velocity.x = -t->velocity.x;
    if (t->position.x + half_w > WORLD_WIDTH && t->velocity.x > 0)
        t->velocity.x = -t->velocity.x;
    if (t->position.y - half_h < 0 && t->velocity.y < 0) t->velocity.y = -t->velocity.y;
    if (t->position.y + half_h > WORLD_HEIGHT && t->velocity.y > 0)
        t->velocity.y = -t->velocity.y;
}

static int compare_double(const void *a, const void *b) {
    const double x = *(const double *)a;
    const double y = *(const double *)b;
    return (x > y) - (x < y);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

/* map: the tiles the view shows of one layer of n x n, its middle in the middle. */
static void draw_map(int n, Texture2D tiles, const Camera2D *camera) {
    Camera2D view = *camera;
    view.target.x = (float)n * 8 - WORLD_WIDTH / 2;
    view.target.y = (float)n * 8 - WORLD_HEIGHT / 2;
    int x0 = (int)floorf(view.target.x / 16);
    int y0 = (int)floorf(view.target.y / 16);
    int x1 = (int)ceilf((view.target.x + WORLD_WIDTH) / 16);
    int y1 = (int)ceilf((view.target.y + WORLD_HEIGHT) / 16);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > n) x1 = n;
    if (y1 > n) y1 = n;
    BeginMode2D(view);
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            const Rectangle source = { (float)(((x * 7 + y * 13) % 2) * 16), 0, 16, 16 };
            const Vector2 at = { (float)x * 16, (float)y * 16 };
            DrawTextureRec(tiles, source, at, WHITE);
        }
    }
    EndMode2D();
}

/* ui_menu: a title and n buttons in a column, each a rounded box over its shadow
 * and its text in the middle, as a game with no interface library writes them. */
static void draw_menu(int n, int width, int height) {
    const int size = 10;
    const float tall = 16;
    const float wide = 90;
    const float gap = 2;
    float y = ((float)height - (float)(n + 1) * (tall + gap)) / 2;
    DrawText("A menu", (width - MeasureText("A menu", size)) / 2, (int)y, size, RAYWHITE);
    for (int i = 0; i < n; ++i) {
        y += tall + gap;
        const Rectangle box = { ((float)width - wide) / 2, y, wide, tall };
        const Rectangle shadow = { box.x, box.y + 2, box.width, box.height };
        DrawRectangleRounded(shadow, 0.4f, 6, Fade(BLACK, 0.4f));
        DrawRectangleRounded(box, 0.4f, 6, DARKBLUE);
        const char *label = TextFormat("Button %d", i);
        DrawText(label, (width - MeasureText(label, size)) / 2, (int)y + 3, size,
                 RAYWHITE);
    }
}

/* ui_texts: n lines of text in a column. */
static void draw_texts(int n, int width, int height) {
    const int size = 10;
    const char *line = "A line of a menu, long enough to read";
    const int tall = 12;
    int y = (height - n * tall) / 2;
    for (int i = 0; i < n; ++i) {
        DrawText(line, (width - MeasureText(line, size)) / 2, y, size, RAYWHITE);
        y += tall;
    }
}

int main(void) {
    const char *name = getenv("PERF_CASE");
    const char *which = name != NULL ? name : "static";
    const int n = env_int("PERF_N", 0);
    const int warm = env_int("PERF_WARM", 10);
    const int frames = env_int("PERF_FRAMES", 30);
    const int width = env_int("PERF_WIDTH", 320);
    const int height = env_int("PERF_HEIGHT", 180);

    /* Bounded before anything is opened or allocated: the counts come from
     * the environment. */
    if (n < 0 || n > MAX_OBJECTS || frames < 1 || frames >= MAX_FRAMES) return 1;

    /* raylib's INFO lines only when tools/perf_check.py asks, to read the
       renderer raylib names when the window opens (`rmp test perf` looking for
       a GPU); nothing is logged in the frames measured either way. */
    const char *info = getenv("PERF_LOG_INFO");
    const char *picture = getenv("PERF_PICTURE");
    SetTraceLogLevel(info != NULL && info[0] == '1' ? LOG_INFO : LOG_WARNING);
    InitWindow(width, height, "perf_raylib");
    Texture2D bunny = LoadTexture(RMP_PERF_RESOURCES "bunny.png");
    Texture2D tiles = LoadTexture(RMP_PERF_RESOURCES "tiles.png");
    Camera2D camera = { 0 };
    camera.zoom = (float)width / WORLD_WIDTH;

    static Thing things[MAX_THINGS];
    const int capacity = n * 2 + 64;
    int count = 0;
    const int is_static = strcmp(which, "static") == 0;
    const int is_moving = strcmp(which, "moving") == 0;
    const int is_orbit = strcmp(which, "orbit") == 0;
    const int is_bunny = strcmp(which, "bunnymark") == 0;
    const int is_churn = strcmp(which, "churn") == 0;
    const int is_map = strcmp(which, "map") == 0;
    const int is_menu = strcmp(which, "ui_menu") == 0;
    const int is_texts = strcmp(which, "ui_texts") == 0;
    if (is_static || is_moving) {
        for (int i = 0; i < n; ++i) {
            Thing *t = &things[count++];
            t->position.x = next_float(0, WORLD_WIDTH);
            t->position.y = next_float(0, WORLD_HEIGHT);
            if (is_moving) {
                t->velocity.x = next_float(-120, 120);
                t->velocity.y = next_float(-120, 120);
            }
            t->colour = colour_of(i);
        }
    } else if (is_orbit) {
        for (int i = 0; i < n; ++i) {
            Thing *t = &things[count++];
            t->point.x = next_float(40, WORLD_WIDTH - 40);
            t->point.y = next_float(40, WORLD_HEIGHT - 40);
            t->radius = (float)(20 + i % 40);
            t->speed = (float)(45 + i % 90) * (i % 2 != 0 ? 1.0f : -1.0f);
            t->angle = (float)(i % 360);
            t->colour = colour_of(i);
        }
    } else if (is_bunny) {
        for (int i = 0; i < n; ++i) {
            Thing *t = &things[count++];
            t->position.x = next_float(0, WORLD_WIDTH);
            t->position.y = next_float(0, WORLD_HEIGHT / 2);
            t->velocity.x = next_float(-250, 250);
            t->velocity.y = next_float(-250, 250);
        }
    }

    static double times[MAX_FRAMES];
    int timed = 0;
    float owed = 0;
    int made = 0;
    double last = now_ms();
    for (int frame = 0; frame <= warm + frames; ++frame) {
        const double at = now_ms();
        if (frame > warm && frame <= warm + frames) times[timed++] = at - last;
        last = at;
        if (frame == warm || frame == warm + frames) {
            RMP_PERF_TOGGLE();
        }
        if (frame == warm + frames) break;

        if (is_churn) {
            owed += (float)n * STEP;
            while (owed >= 1 && count < capacity) {
                owed -= 1;
                Thing *t = &things[count++];
                t->position.x = next_float(0, WORLD_WIDTH);
                t->position.y = next_float(0, WORLD_HEIGHT);
                t->velocity.x = next_float(-60, 60);
                t->velocity.y = next_float(-60, 60);
                t->left = 1;
                t->colour = colour_of(made++);
            }
        }
        for (int i = 0; i < count; ++i) {
            Thing *t = &things[i];
            if (is_moving || is_churn) {
                t->position.x += t->velocity.x * STEP;
                t->position.y += t->velocity.y * STEP;
                bounce(t, 4, 4);
            } else if (is_orbit) {
                t->angle += t->speed * STEP;
                const float a = t->angle * DEG2RAD;
                t->position.x = t->point.x + cosf(a) * t->radius;
                t->position.y = t->point.y + sinf(a) * t->radius;
                t->rotation = t->angle;
            } else if (is_bunny) {
                t->velocity.y += 500 * STEP;
                t->position.x += t->velocity.x * STEP;
                t->position.y += t->velocity.y * STEP;
                bounce(t, (float)bunny.width / 2, (float)bunny.height / 2);
            }
        }
        if (is_churn) {
            for (int i = 0; i < count; ++i) {
                things[i].left -= STEP;
                if (things[i].left <= 0) things[i--] = things[--count];
            }
        }

        BeginDrawing();
        ClearBackground(BLACK);
        if (is_menu) draw_menu(n, width, height);
        if (is_texts) draw_texts(n, width, height);
        if (is_map) draw_map(n, tiles, &camera);
        BeginMode2D(camera);
        for (int i = 0; i < count; ++i) {
            const Thing *t = &things[i];
            if (is_bunny) {
                DrawTexture(bunny, (int)(t->position.x - (float)bunny.width / 2),
                            (int)(t->position.y - (float)bunny.height / 2), WHITE);
            } else {
                const Rectangle r = { t->position.x, t->position.y, 8, 8 };
                const Vector2 origin = { 4, 4 };
                DrawRectanglePro(r, origin, t->rotation, t->colour);
            }
        }
        EndMode2D();
        /* PERF_PICTURE: the last measured frame's pixels, raw RGBA, for the
           check that rmp::ecs's cases draw what this one does. */
        if (picture != NULL && frame == warm + frames - 1) {
            rlDrawRenderBatchActive();
            Image shot = LoadImageFromScreen();
            ExportImage(shot, picture);
            UnloadImage(shot);
        }
        EndDrawing();
    }

    qsort(times, (size_t)timed, sizeof(double), compare_double);
    double sum = 0;
    for (int i = 0; i < timed; ++i) sum += times[i];
    /* The window as it is: see perf_rmp.cpp. */
    printf("PERF_DONE case=%s n=%d frames=%d median_ms=%.5f mean_ms=%.5f window=%dx%d\n",
           which, n, timed, timed > 0 ? times[timed / 2] : 0.0,
           timed > 0 ? sum / timed : 0.0, GetRenderWidth(), GetRenderHeight());
    fflush(stdout);
    UnloadTexture(tiles);
    UnloadTexture(bunny);
    CloseWindow();
    return 0;
}
