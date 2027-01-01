/* Standalone queue checks. No connection, drawable or context is opened. */
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <assert.h>

#ifdef NDEBUG
#error "Keyboard checks require assertions"
#endif

static XEvent queue[32];
static KeySym symbols[32];
static unsigned head, tail;

static void enqueue(Window window, KeySym symbol, unsigned state) {
    assert(tail < 32);
    queue[tail].xkey = (XKeyEvent){
        .type = KeyPress, .window = window, .keycode = tail, .state = state
    };
    symbols[tail++] = symbol;
}

static KeySym lookup(XKeyEvent *key, int column) {
    assert(column == 0 && key->keycode < tail);
    return symbols[key->keycode];
}

/* Put Num Lock on Mod3 so the decoder cannot assume a fixed Mod2 mask. */
#define XPending(d) (head < tail)
#define XNextEvent(d,e) (*(e) = queue[head++])
#define XLookupKeysym(key,column) lookup(key,column)
#define XkbKeysymToModifiers(d,sym) ((sym) == XK_Num_Lock ? Mod3Mask : 0u)
#include "../surface.c"

int main(void) {
    const Window parent = 41, child = 42;
    app.token = 7;
    /* get() needs a non-null identity; polling never dereferences it. */
    app.slot[0].ctx = app.slot[1].ctx = (GLXContext)(void *)&app;
    app.slot[0].win = parent;
    app.slot[1].win = child;
    app.slot[0].visible = app.slot[1].visible = 1;
    Event e;

    enqueue(parent, XK_Tab, 0);
    enqueue(child, XK_Return, 0);
    enqueue(child, XK_F12, ControlMask);
    assert(carmine_glx_poll(7,&e) && e.slot == 1 && e.kind == 4 && e.a == 12);
    assert(head == tail);

    enqueue(40, XK_Return, 0); /* retired drawable */
    enqueue(parent, XK_Tab, ShiftMask);
    enqueue(parent, XK_Return, ControlMask);
    enqueue(parent, XK_Return, Mod1Mask);
    enqueue(parent, XK_Tab, Mod2Mask);
    enqueue(parent, XK_Return, Mod3Mask | Mod4Mask);
    enqueue(parent, XK_Tab, Mod5Mask);
    enqueue(parent, XK_ISO_Left_Tab, 0);
    enqueue(parent, XK_space, 0);
    enqueue(parent, XK_Tab, 0);
    enqueue(child, XK_Return, 0);
    enqueue(parent, XK_F1, ShiftMask);
    assert(carmine_glx_poll_navigation(7,&e) && e.slot == 0 && e.kind == 10);
    assert(head == tail - 2);
    assert(carmine_glx_poll_navigation(7,&e) && e.slot == 1 && e.kind == 11);
    assert(carmine_glx_poll_navigation(7,&e) && e.slot == 0 && e.kind == 4 && e.a == 1);

    app.slot[1].visible = 0;
    enqueue(child, XK_Return, 0);
    enqueue(parent, XK_Tab, LockMask | Mod3Mask);
    enqueue(parent, XK_Return, Mod3Mask);
    assert(carmine_glx_poll_navigation(7,&e) && e.slot == 0 && e.kind == 10);
    assert(carmine_glx_poll_navigation(7,&e) && e.slot == 0 && e.kind == 11);
    assert(carmine_glx_poll_navigation(7,&e) && e.kind == 0 && head == tail);
    return 0;
}
