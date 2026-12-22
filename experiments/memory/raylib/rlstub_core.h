// The rules, as assertions a model checker proves. Nothing is drawn; what raylib answers is anything it could answer.
#include <stddef.h>
void __ESBMC_assert(_Bool, const char *); void __ESBMC_assume(_Bool);
unsigned nondet_uint(void); unsigned char nondet_uchar(void);
static struct { int window, audio, depth, open[8]; } rl;
enum { SLOTS = 12 };
static unsigned char alive[SLOTS]; static unsigned rl_next = 1;       // identifiers 1.. in the order they are made
#define rl_any(p, n) ((void)0)                                        /* a local with no value is any value to ESBMC */
static unsigned rl_new(int kind) { (void)kind; if (nondet_uint() & 1) return 0; __ESBMC_assert(rl_next < SLOTS, "rlstub: SLOTS is too small for this program"); alive[rl_next] = 1; return rl_next++; }
static void rl_use(const char *who, int kind, unsigned long id) { (void)who; (void)kind; if (id && id < SLOTS) __ESBMC_assert(alive[id], "raylib: used after it was unloaded"); }
static void rl_free(const char *who, int kind, unsigned long id) { (void)who; (void)kind; if (id && id < SLOTS) { __ESBMC_assert(alive[id], "raylib: unloaded twice"); alive[id] = 0; } }
static void rl_need_window(const char *who) { (void)who; __ESBMC_assert(rl.window, "raylib: called with no window open"); }
static void rl_need_drawing(const char *who) { rl_need_window(who); _Bool in = 0; for (int i = 0; i < rl.depth; ++i) in |= rl.open[i] == M_DRAWING || rl.open[i] == M_TEXTUREMODE; __ESBMC_assert(in, "raylib: draws outside BeginDrawing()"); }
static void rl_need_audio(const char *who) { (void)who; __ESBMC_assert(rl.audio, "raylib: called with no audio device"); }
static void rl_open(const char *who, int mode) { (void)who; for (int i = 0; i < rl.depth; ++i) __ESBMC_assert(rl.open[i] != mode, "raylib: opened inside itself"); __ESBMC_assert(rl.depth < 8, "raylib: too deep"); rl.open[rl.depth++] = mode; }
static void rl_close(const char *who, int mode) { (void)who; __ESBMC_assert(rl.depth > 0 && rl.open[rl.depth - 1] == mode, "raylib: closes what is not open"); --rl.depth; }
static void rl_window_opening(void) {}
static void rl_window_opened(void) { rl.window = 1; }
static void rl_window_closed(void) { __ESBMC_assert(rl.window, "raylib: CloseWindow() with no window"); for (unsigned i = 1; i < SLOTS; ++i) __ESBMC_assert(!alive[i], "raylib: never unloaded"); rl.window = 0; }
static void rl_audio(int on) { rl.audio = on; }
