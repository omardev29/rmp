/* What raylib asks of its caller, asked: the half of [dev] check_raylib that a person wrote.
 * tools/raylib_check.py writes the other, raylib_check.c, which includes this after the names
 * of the modes and of the kinds of resource.
 *
 * Each rule is said once per function, through rmp_raylib_report when somebody set it -- the
 * framework does (src/rmp/app/app.cpp), and then it is a mistake of the game's like any
 * other it reports: in the log, on the screen, the end of a debug build under [dev] strict --
 * and in raylib's own log when nobody did, in a game that is raylib alone. In a build with
 * the sanitizers the stack that got there follows it.
 *
 * What needs the window and is called before there is one is kept, and said when the window
 * opens: a test never opens one, and is not wrong. It is for the thread the window is on, which
 * is the one raylib may be called from. C99, for any compiler. */
#include <stdio.h>
#include <string.h>

void (*rmp_raylib_report)(const char *what) = NULL;

#ifdef RMP_SANITIZE
void __sanitizer_print_stack_trace(void);
#endif

enum { RMP_RL_SLOTS = 1 << 14, RMP_RL_DEPTH = 32, RMP_RL_SAID = 64 };
enum { RMP_RL_NEVER, RMP_RL_OPEN, RMP_RL_CLOSED };
enum { RMP_RL_FREE, RMP_RL_LIVES, RMP_RL_GONE };
enum { RMP_RL_WINDOW_RULE, RMP_RL_FRAME_RULE, RMP_RL_DEVICE_RULE, RMP_RL_USE_RULE, RMP_RL_FREE_RULE };

static struct {
    int window; /* RMP_RL_NEVER, _OPEN or _CLOSED */
    int device; /* whether the audio device is open */
    int open[RMP_RL_DEPTH]; /* the modes that are open, the last one last */
    int depth;
    const char *early; /* the first function that needed the window before there was one */
    int early_calls;
    int bad_pair[RMP_RL_MODES]; /* a mode opened or closed wrong, said already */
    const char *said_of[RMP_RL_SAID];
    int said_rule[RMP_RL_SAID];
    int said;
} rmp_rl;

/* What was made and what was unloaded, by what tells one from another. A place is never given
 * back: raylib's ids and addresses come back themselves, and take their own again. When it is
 * full, what is new is not followed -- a question less, and never a wrong answer. */
static struct {
    uintptr_t id;
    unsigned char kind;
    unsigned char state;
} rmp_rl_slot[RMP_RL_SLOTS];

static int rmp_rl_place(int kind, uintptr_t id) {
    const unsigned start = (unsigned)(id ^ (id >> 14)) + (unsigned)kind * 2654435761U;
    int i;
    for (i = 0; i < RMP_RL_SLOTS; ++i) {
        const int at = (int)((start + (unsigned)i) % RMP_RL_SLOTS);
        if (rmp_rl_slot[at].state == RMP_RL_FREE ||
            (rmp_rl_slot[at].id == id && rmp_rl_slot[at].kind == kind)) {
            return at;
        }
    }
    return -1;
}

static void rmp_rl_say(const char *what) {
    if (rmp_raylib_report != NULL) {
        rmp_raylib_report(what);
    } else {
        TraceLog(LOG_WARNING, "%s", what);
    }
#ifdef RMP_SANITIZE
    __sanitizer_print_stack_trace();
#endif
}

/* Whether this function is told this rule for the first time. */
static int rmp_rl_first(const char *who, int rule) {
    int i;
    for (i = 0; i < rmp_rl.said; ++i) {
        if (rmp_rl.said_rule[i] == rule && strcmp(rmp_rl.said_of[i], who) == 0) return 0;
    }
    if (rmp_rl.said == RMP_RL_SAID) return 0;
    rmp_rl.said_of[rmp_rl.said] = who;
    rmp_rl.said_rule[rmp_rl.said] = rule;
    ++rmp_rl.said;
    return 1;
}

static int rmp_rl_needs_a_window(const char *who) {
    char what[256];
    if (rmp_rl.window == RMP_RL_OPEN) return 1;
    if (rmp_rl.window == RMP_RL_NEVER) {
        if (rmp_rl.early == NULL) rmp_rl.early = who;
        if (rmp_rl.early_calls < 1000000) ++rmp_rl.early_calls;
    } else if (rmp_rl_first(who, RMP_RL_WINDOW_RULE)) {
        snprintf(what, sizeof what,
                 "RAYLIB: %s() was called after CloseWindow(), which took the GPU away with everything "
                 "on it.",
                 who);
        rmp_rl_say(what);
    }
    return 0;
}

static void rmp_rl_needs_a_frame(const char *who) {
    char what[256];
    int i;
    if (!rmp_rl_needs_a_window(who)) return;
    for (i = 0; i < rmp_rl.depth; ++i) {
        if (rmp_rl.open[i] == RMP_RL_DRAWING || rmp_rl.open[i] == RMP_RL_TEXTUREMODE) return;
    }
    if (!rmp_rl_first(who, RMP_RL_FRAME_RULE)) return;
    snprintf(what, sizeof what,
             "RAYLIB: %s() was called outside of BeginDrawing() and EndDrawing(), so it is in no "
             "frame. A scene and an object draw in _draw().",
             who);
    rmp_rl_say(what);
}

static void rmp_rl_needs_a_device(const char *who) {
    char what[256];
    if (rmp_rl.device || !rmp_rl_first(who, RMP_RL_DEVICE_RULE)) return;
    snprintf(what, sizeof what,
             "RAYLIB: %s() was called with no audio device open, so it does nothing: "
             "InitAudioDevice() comes first. rmp::audio opens it by itself.",
             who);
    rmp_rl_say(what);
}

static void rmp_rl_window_opened(void) {
    char what[256];
    if (!IsWindowReady()) return;
    rmp_rl.window = RMP_RL_OPEN;
    if (rmp_rl.early == NULL) return;
    snprintf(what, sizeof what,
             "RAYLIB: %s()%s was called before InitWindow() opened the window, so it did nothing: "
             "what is on the GPU needs one. Load it in a scene's _ready().",
             rmp_rl.early, rmp_rl.early_calls > 1 ? " (and others)" : "");
    rmp_rl.early = NULL;
    rmp_rl_say(what);
}

static void rmp_rl_window_closing(void) {
    if (rmp_rl.window == RMP_RL_OPEN) rmp_rl.window = RMP_RL_CLOSED;
    rmp_rl.depth = 0;
}

static void rmp_rl_device_opened(void) { rmp_rl.device = IsAudioDeviceReady(); }
static void rmp_rl_device_closed(void) { rmp_rl.device = 0; }

static void rmp_rl_makes(int kind, uintptr_t id) {
    const int at = id == 0 ? -1 : rmp_rl_place(kind, id);
    if (at < 0) return;
    rmp_rl_slot[at].id = id;
    rmp_rl_slot[at].kind = (unsigned char)kind;
    rmp_rl_slot[at].state = RMP_RL_LIVES;
}

static void rmp_rl_uses(const char *who, int kind, uintptr_t id) {
    const int at = id == 0 ? -1 : rmp_rl_place(kind, id);
    char what[256];
    if (at < 0 || rmp_rl_slot[at].state != RMP_RL_GONE || !rmp_rl_first(who, RMP_RL_USE_RULE)) return;
    snprintf(what, sizeof what,
             "RAYLIB: %s() was given a %s that has been unloaded: what it uses is another one, or "
             "nothing.",
             who, RMP_RL_KIND[kind]);
    rmp_rl_say(what);
}

static void rmp_rl_frees(const char *who, int kind, uintptr_t id) {
    const int at = id == 0 ? -1 : rmp_rl_place(kind, id);
    char what[256];
    if (at < 0 || rmp_rl_slot[at].state == RMP_RL_FREE) return; /* made where nobody looked */
    if (rmp_rl_slot[at].state == RMP_RL_GONE && rmp_rl_first(who, RMP_RL_FREE_RULE)) {
        snprintf(what, sizeof what,
                 "RAYLIB: %s() unloads a %s for the second time: whoever has its number now loses it.",
                 who, RMP_RL_KIND[kind]);
        rmp_rl_say(what);
    }
    rmp_rl_slot[at].state = RMP_RL_GONE;
}

static void rmp_rl_opens(int mode) {
    char what[256];
    int i;
    for (i = 0; i < rmp_rl.depth; ++i) {
        if (rmp_rl.open[i] != mode || rmp_rl.bad_pair[mode]) continue;
        rmp_rl.bad_pair[mode] = 1;
        snprintf(what, sizeof what, "RAYLIB: Begin%s() was called with a Begin%s() open: End%s() it first.",
                 RMP_RL_MODE[mode], RMP_RL_MODE[mode], RMP_RL_MODE[mode]);
        rmp_rl_say(what);
        break;
    }
    if (rmp_rl.depth < RMP_RL_DEPTH) rmp_rl.open[rmp_rl.depth++] = mode;
}

static void rmp_rl_closes(int mode) {
    char what[256];
    int at = rmp_rl.depth - 1;
    if (at >= 0 && rmp_rl.open[at] == mode) {
        --rmp_rl.depth;
        return;
    }
    while (at >= 0 && rmp_rl.open[at] != mode) --at;
    if (!rmp_rl.bad_pair[mode]) {
        rmp_rl.bad_pair[mode] = 1;
        if (at < 0) {
            snprintf(what, sizeof what, "RAYLIB: End%s() was called with no Begin%s() open.",
                     RMP_RL_MODE[mode], RMP_RL_MODE[mode]);
        } else {
            snprintf(what, sizeof what,
                     "RAYLIB: End%s() was called with a Begin%s() still open inside: End%s() it first.",
                     RMP_RL_MODE[mode], RMP_RL_MODE[rmp_rl.open[rmp_rl.depth - 1]],
                     RMP_RL_MODE[rmp_rl.open[rmp_rl.depth - 1]]);
        }
        rmp_rl_say(what);
    }
    if (at >= 0) rmp_rl.depth = at;
}
