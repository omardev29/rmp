// See tests/x11_hand.h.
#include "x11_hand.h"

#if defined(RMP_TEST_X11)

#include <string.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>

static struct {
    Display *display;
    Window window;
    // Of each event, later than the last: GLFW takes two key presses of one
    // time for one that the input method sent twice.
    Time time;
    int x, y;
} hand;

bool x11_hand_open(const char *title) {
    hand.display = XOpenDisplay(NULL);
    if (hand.display == NULL) return false;
    Window root = DefaultRootWindow(hand.display);
    Window parent = 0;
    Window *children = NULL;
    unsigned int count = 0;
    if (XQueryTree(hand.display, root, &root, &parent, &children, &count) == 0)
        return false;
    for (unsigned int i = 0; i < count; ++i) {
        char *name = NULL;
        if (XFetchName(hand.display, children[i], &name) != 0 && name != NULL) {
            if (strcmp(name, title) == 0) hand.window = children[i];
            XFree(name);
        }
    }
    if (children != NULL) XFree(children);
    hand.time = 1000;
    return hand.window != 0;
}

// To the client that made the window, whatever it listens to: with no window
// manager nothing has the focus, and none of this waits for one.
static void hand_send(XEvent *event) {
    XSendEvent(hand.display, hand.window, False, NoEventMask, event);
    XSync(hand.display, False);
}

void x11_hand_key(const char *name, bool down) {
    XEvent event = { .xkey = {
                         .type = down ? KeyPress : KeyRelease,
                         .display = hand.display,
                         .window = hand.window,
                         .root = DefaultRootWindow(hand.display),
                         .time = hand.time += 5,
                         .keycode = XKeysymToKeycode(hand.display, XStringToKeysym(name)),
                         .same_screen = True,
                     } };
    hand_send(&event);
}

void x11_hand_button(int button, bool down) {
    XEvent event = { .xbutton = {
                         .type = down ? ButtonPress : ButtonRelease,
                         .display = hand.display,
                         .window = hand.window,
                         .root = DefaultRootWindow(hand.display),
                         .time = hand.time += 5,
                         .x = hand.x,
                         .y = hand.y,
                         .button = (unsigned int)button,
                         .same_screen = True,
                     } };
    hand_send(&event);
}

void x11_hand_move(int x, int y) {
    hand.x = x;
    hand.y = y;
    XEvent event = { .xmotion = {
                         .type = MotionNotify,
                         .display = hand.display,
                         .window = hand.window,
                         .root = DefaultRootWindow(hand.display),
                         .time = hand.time += 5,
                         .x = x,
                         .y = y,
                         .same_screen = True,
                     } };
    hand_send(&event);
}

void x11_hand_close(void) {
    if (hand.display != NULL) XCloseDisplay(hand.display);
    hand.display = NULL;
    hand.window = 0;
}

#else // no X11 here: tests/input_tap_test.cpp says so and passes

bool x11_hand_open(const char *title) {
    (void)title;
    return false;
}
void x11_hand_key(const char *name, bool down) {
    (void)name;
    (void)down;
}
void x11_hand_button(int button, bool down) {
    (void)button;
    (void)down;
}
void x11_hand_move(int x, int y) {
    (void)x;
    (void)y;
}
void x11_hand_close(void) {}

#endif
