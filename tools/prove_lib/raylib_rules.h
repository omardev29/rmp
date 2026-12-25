// What raylib asks of its caller, as claims a proof has to meet: the half a person wrote of the
// raylib with nothing in it that tools/raylib_check.py writes for a proof (raylib_stub.h). Its other
// face, cmake/raylib_check_rules.h, asks the same of a running game, one call at a time; here it is
// asked of every run there is.
//
// A resource has a number of its own, which is never another's again, so what was unloaded stays so.
#pragma once

struct RmpRaylib {
    bool window = false;
    bool device = false;
    bool open[RMP_RL_MODES] = {};
    int last[8] = {}; // the modes that are open, in order
    int depth = 0;
    bool made[RMP_RL_KINDS][8] = {}; // the first few of each kind
    bool gone[RMP_RL_KINDS][8] = {};
    int count[RMP_RL_KINDS] = {};
};
inline RmpRaylib rmp_raylib;

#ifdef __IKOS__
#define RMP_RL_CLAIM(what, why) ((what) ? (void)0 : __ikos_assert(0))
#else
#define RMP_RL_CLAIM(what, why) __ESBMC_assert(what, "raylib: " why)
#endif

inline void rmp_rl_needs_a_window(const char *) {
    RMP_RL_CLAIM(rmp_raylib.window, "called with no window open");
}
inline void rmp_rl_needs_a_frame(const char *) {
    RMP_RL_CLAIM(rmp_raylib.window, "called with no window open");
    RMP_RL_CLAIM(rmp_raylib.open[RMP_RL_DRAWING] || rmp_raylib.open[RMP_RL_TEXTUREMODE],
                 "drawn outside of BeginDrawing() and EndDrawing()");
}
inline void rmp_rl_needs_a_device(const char *) {
    RMP_RL_CLAIM(rmp_raylib.device, "called with no audio device open");
}
inline void rmp_rl_window_opened() { rmp_raylib.window = true; }
inline void rmp_rl_window_closing() { rmp_raylib.window = false; }
inline void rmp_rl_device_opened() { rmp_raylib.device = true; }
inline void rmp_rl_device_closed() { rmp_raylib.device = false; }

// The number of one that was just made: 1, 2, 3... of its kind.
inline uintptr_t rmp_rl_made(int kind) {
    const int at = rmp_raylib.count[kind]++;
    RMP_RL_CLAIM(at < 8,
                 "the model is too small for this proof: more than eight of a kind");
    rmp_raylib.made[kind][at] = true;
    return static_cast<uintptr_t>(at) + 1;
}
inline void rmp_rl_uses(const char *, int kind, uintptr_t id) {
    if (id == 0 || id > 8) return;
    RMP_RL_CLAIM(!rmp_raylib.gone[kind][id - 1], "used after it was unloaded");
}
inline void rmp_rl_frees(const char *, int kind, uintptr_t id) {
    if (id == 0 || id > 8) return;
    RMP_RL_CLAIM(!rmp_raylib.gone[kind][id - 1], "unloaded twice");
    rmp_raylib.gone[kind][id - 1] = true;
}
// How many of a kind were made and are not unloaded yet.
inline int rmp_rl_alive(int kind) {
    int alive = 0;
    for (int i = 0; i < 8; ++i)
        alive += rmp_raylib.made[kind][i] && !rmp_raylib.gone[kind][i];
    return alive;
}

inline void rmp_rl_opens(int mode) {
    RMP_RL_CLAIM(!rmp_raylib.open[mode], "opened inside itself");
    RMP_RL_CLAIM(rmp_raylib.depth < 8,
                 "the model is too small for this proof: eight modes open");
    rmp_raylib.open[mode] = true;
    rmp_raylib.last[rmp_raylib.depth++] = mode;
}
inline void rmp_rl_closes(int mode) {
    RMP_RL_CLAIM(rmp_raylib.depth > 0 && rmp_raylib.last[rmp_raylib.depth - 1] == mode,
                 "closed with nothing of its own open, or with something open inside");
    rmp_raylib.open[mode] = false;
    --rmp_raylib.depth;
}
