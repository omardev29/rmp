// The input and clock a game reads: anything at all
_Bool nondet_bool(void); int nondet_int(void); float nondet_float(void);
bool WindowShouldClose(void) { return nondet_bool(); }
bool IsKeyPressed(int key) { (void)key; return nondet_bool(); }
bool IsKeyDown(int key) { (void)key; return nondet_bool(); }
float GetFrameTime(void) { float d = nondet_float(); __ESBMC_assume(d >= 0 && d < 1); return d; }
