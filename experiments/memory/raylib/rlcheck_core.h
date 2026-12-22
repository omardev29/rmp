#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const char *const KIND_NAME[] = { "audio stream", "music", "render texture", "shader", "sound", "texture" };
static const char *const MODE_NAME[] = { "BeginDrawing", "BeginMode2D", "BeginMode3D", "BeginTextureMode", "BeginShaderMode", "BeginBlendMode", "BeginScissorMode", "BeginVrStereoMode" };
extern void __sanitizer_print_stack_trace(void) __attribute__((weak));
static struct { int window, audio, depth, open[32], said; } rl;
enum { SLOTS = 1 << 16 };
static struct { unsigned long id; unsigned char kind, state; } slot[SLOTS];   // state: 1 alive, 2 gone
static void rl_say(const char *who, const char *what, const char *more, unsigned long id) {
    if (++rl.said > 40) return;
    fprintf(stdout, "RLCHECK %s: %s%s", who, what, more); if (id) fprintf(stdout, " (%lu)", id); fprintf(stdout, "\n"); fflush(stdout);
    if (__sanitizer_print_stack_trace && getenv("RLCHECK_STACK")) __sanitizer_print_stack_trace();
}
static unsigned rl_at(int kind, unsigned long id) {
    unsigned h = (unsigned)((id * 0x9E3779B97F4A7C15ul) >> 40) ^ (unsigned)kind * 7919u;
    for (unsigned i = 0;; ++i) { unsigned k = (h + i) & (SLOTS - 1); if (slot[k].state == 0 || (slot[k].id == id && slot[k].kind == kind)) return k; }
}
static void rl_make(const char *who, int kind, unsigned long id) { (void)who; if (id == 0) return; unsigned k = rl_at(kind, id); slot[k].id = id; slot[k].kind = (unsigned char)kind; slot[k].state = 1; }
static void rl_use(const char *who, int kind, unsigned long id) { if (id && slot[rl_at(kind, id)].state == 2) rl_say(who, "used after it was unloaded: ", KIND_NAME[kind], id); }
static void rl_free(const char *who, int kind, unsigned long id) { if (!id) return; unsigned k = rl_at(kind, id); if (slot[k].state == 2) rl_say(who, "unloaded twice: ", KIND_NAME[kind], id); if (slot[k].state) slot[k].state = 2; }
static void rl_need_window(const char *who) { if (!rl.window) rl_say(who, "called with no window open", "", 0); }
static void rl_need_drawing(const char *who) { rl_need_window(who); for (int i = 0; i < rl.depth; ++i) if (rl.open[i] == M_DRAWING || rl.open[i] == M_TEXTUREMODE) return; rl_say(who, "draws outside BeginDrawing() and BeginTextureMode()", "", 0); }
static void rl_need_audio(const char *who) { if (!rl.audio) rl_say(who, "called with no audio device", "", 0); }
static void rl_open(const char *who, int mode) { for (int i = 0; i < rl.depth; ++i) if (rl.open[i] == mode) rl_say(who, "opened inside itself", "", 0); if (rl.depth < 32) rl.open[rl.depth++] = mode; }
static void rl_close(const char *who, int mode) { if (rl.depth == 0 || rl.open[rl.depth - 1] != mode) { rl_say(who, "closes, and what is open is ", rl.depth ? MODE_NAME[rl.open[rl.depth - 1]] : "nothing", 0); for (int i = rl.depth; i-- > 0;) if (rl.open[i] == mode) { rl.depth = i; break; } } else --rl.depth; }
static void rl_window_opening(void) { rl.window = 1; }
static void rl_window_opened(void) { rl.window = IsWindowReady(); }
static void rl_window_closed(void) {
    rl.window = 0; int left[KIND_COUNT] = { 0 };
    for (int i = 0; i < SLOTS; ++i) if (slot[i].state == 1 && (slot[i].kind == K_TEXTURE || slot[i].kind == K_RENDER_TEXTURE || slot[i].kind == K_SHADER)) ++left[slot[i].kind];
    for (int k = 0; k < KIND_COUNT; ++k) if (left[k]) { char n[32]; snprintf(n, sizeof n, "%d ", left[k]); fprintf(stdout, "RLCHECK CloseWindow: never unloaded: %s%s\n", n, KIND_NAME[k]); }
    fprintf(stdout, "RLCHECK DONE said=%d\n", rl.said);
}
static void rl_audio(int on) { rl.audio = on && IsAudioDeviceReady(); }
