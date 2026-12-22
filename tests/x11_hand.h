#pragma once
// ---------------------------------------------------------------------------
// tests/x11_hand.c: a hand on the keyboard and the mouse of one window, through
// the X server, as fast as the test says. In C and behind five functions,
// because Xlib's names (Font, Window, None) are raylib's and ours too.
// ---------------------------------------------------------------------------

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Find the window with that title. False with no X11, or no such window.
bool x11_hand_open(const char *title);
// One event each, sent when it is called: the window hears it when it next polls.
void x11_hand_key(const char *name,
                  bool down); // Xlib's name for it: "space", "a", "Return"
void x11_hand_button(int button,
                     bool down); // 1 left, 2 middle, 3 right, 4 and 5 the wheel
void x11_hand_move(int x, int y);
void x11_hand_close(void);

#ifdef __cplusplus
}
#endif
