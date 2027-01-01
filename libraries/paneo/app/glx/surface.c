#include <GL/glx.h>
#include <X11/Xlib-xcb.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>
#include <X11/Xutil.h>
#include <xcb/xcb.h>
#include <cairo/cairo.h>
#include <math.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/* A context stays on its opening thread. No pointer crosses the service ABI. */
typedef struct {
    Window win;
    Colormap map;
    GLXContext ctx;
    int w, h, visible;
    cairo_surface_t *ink;
    unsigned char *rgba;
    size_t length;
    uint64_t swaps;
} Surface;

typedef struct {
    Display *d;
    int isolated;
    Atom protocols, quit;
    Surface slot[2];
    uint64_t token;
} Desktop;

static _Thread_local Desktop app;
static atomic_uint_fast64_t serial = 1;
static Surface *get(uint64_t t, uint32_t i) {
    return t && app.token == t && i < 2 && app.slot[i].ctx ? &app.slot[i] : NULL;
}

static void drop(Surface *s) {
    if (s->ink) cairo_surface_destroy(s->ink);
    free(s->rgba);
    if (s->ctx) {
        if (glXGetCurrentContext() == s->ctx) glXMakeCurrent(app.d, None, NULL);
        glXDestroyContext(app.d, s->ctx);
    }
    if (s->win) XDestroyWindow(app.d, s->win);
    if (s->map) XFreeColormap(app.d, s->map);
    *s = (Surface){0};
}

void carmine_glx_close(uint64_t t) {
    if (!t || t != app.token) return;
    drop(&app.slot[1]);
    drop(&app.slot[0]);
    XCloseDisplay(app.d);
    app = (Desktop){0};
}

static int valid(unsigned w, unsigned h) {
    return w && h && w <= 8192 && h <= 8192 && w*h <= 16777216;
}

static int create(Surface *s, unsigned w, unsigned h) {
    if (!valid(w,h)) return 0;
    Display *d = app.d;
    int x = 0;
    if (s != app.slot) {
        XWindowAttributes parent;
        if (!XGetWindowAttributes(d,app.slot[0].win,&parent)) return 0;
        x = parent.x + parent.width + 8;
    }
    int attr[] = {GLX_RGBA, GLX_DOUBLEBUFFER, GLX_RED_SIZE, 8,
                  GLX_GREEN_SIZE, 8, GLX_BLUE_SIZE, 8, None};
    XVisualInfo *v = glXChooseVisual(d, DefaultScreen(d), attr);
    if (!v) return 0;
    Window root = RootWindow(d, v->screen);
    s->map = XCreateColormap(d, root, v->visual, AllocNone);
    XSetWindowAttributes a = {.colormap = s->map, .border_pixel = 0,
        .event_mask = StructureNotifyMask | ExposureMask | FocusChangeMask |
                      KeyPressMask | PointerMotionMask | ButtonPressMask | ButtonReleaseMask};
    s->win = XCreateWindow(d, root, x, 0, w, h, 0, v->depth, InputOutput,
                           v->visual, CWColormap | CWBorderPixel | CWEventMask, &a);
    s->ctx = glXCreateContext(d, v, NULL, True);
    XFree(v);
    if (!s->ctx || !glXMakeCurrent(d, s->win, s->ctx)) {
        drop(s);
        return 0;
    }
    if (app.isolated) {
        const char *renderer = (const char *)glGetString(GL_RENDERER);
        if (!renderer || (!strstr(renderer,"llvmpipe") && !strstr(renderer,"softpipe"))) {
            drop(s);
            return 0;
        }
    }
    XSetWMProtocols(d, s->win, &app.quit, 1);
    XStoreName(d, s->win, s == app.slot ? "Carmine" : "Carmine details");
    XMapWindow(d, s->win);
    XSync(d, False);
    s->visible = 1;
    return 1;
}

/* 0: missing display, 1: context failure, 2: busy, 3: isolation refused. */
uint64_t carmine_glx_open(uint32_t w, uint32_t h, uint32_t isolated) {
    const char *name = getenv("DISPLAY");
    if (!name || !*name) return 0;
    if (isolated) {
        const char *assigned = getenv("CARMINE_XVFB");
        const char *software = getenv("LIBGL_ALWAYS_SOFTWARE");
        if (!assigned || name[0] != ':' || !name[1] ||
            name[1 + strspn(name + 1,"0123456789")] || strcmp(assigned, name) ||
            !software || strcmp(software, "1")) return 3;
    }
    if (app.d || glXGetCurrentContext()) return 2;
    app.d = XOpenDisplay(name);
    if (!app.d) return 0;
    app.isolated = isolated != 0;
    app.token = 4 + atomic_fetch_add(&serial, 1);
    app.protocols = XInternAtom(app.d, "WM_PROTOCOLS", False);
    app.quit = XInternAtom(app.d, "WM_DELETE_WINDOW", False);
    int err, ev;
    if (!glXQueryExtension(app.d, &err, &ev) || !create(app.slot, w, h)) {
        carmine_glx_close(app.token);
        return 1;
    }
    return app.token;
}

uint32_t carmine_glx_child(uint64_t t, uint32_t mode, uint32_t w, uint32_t h) {
    if (!get(t,0)) return 0;
    Surface *s = &app.slot[1];
    if (!mode) { drop(s); return 1; }
    if (!s->ctx) return mode == 1 || create(s,w,h);
    int visible = mode == 2;
    if (visible != s->visible) {
        if (visible) XMapWindow(app.d, s->win);
        else XUnmapWindow(app.d, s->win);
        s->visible = visible;
        XSync(app.d, False);
    }
    return 1;
}

/* The isolated server has no WM or other clients. Require both top-level
   drawables on screen, with no shared pixels, even after a configure. */
static int exposed(unsigned i, const XWindowAttributes *a) {
    if (a->map_state != IsViewable || a->x < 0 || a->y < 0 ||
        a->x + a->width > WidthOfScreen(a->screen) ||
        a->y + a->height > HeightOfScreen(a->screen)) return 0;
    Surface *other = &app.slot[1-i];
    if (!other->visible) return 1;
    XWindowAttributes b;
    if (!XGetWindowAttributes(app.d,other->win,&b)) return 0;
    return a->x + a->width <= b.x || b.x + b.width <= a->x ||
           a->y + a->height <= b.y || b.y + b.height <= a->y;
}

uint32_t carmine_glx_begin(uint64_t t, uint32_t i) {
    Surface *s = get(t,i);
    XWindowAttributes a;
    if (!s || !s->visible || !XGetWindowAttributes(app.d,s->win,&a) ||
        !valid(a.width,a.height) || (app.isolated && !exposed(i,&a)) ||
        !glXMakeCurrent(app.d,s->win,s->ctx)) return 0;
    s->length = 0;
    s->w = a.width;
    s->h = a.height;
    if (s->ink) cairo_surface_destroy(s->ink);
    s->ink = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,s->w,s->h);
    glViewport(0,0,s->w,s->h);
    glClearColor(0.07f,0.09f,0.12f,1);
    glClear(GL_COLOR_BUFFER_BIT);
    return !cairo_surface_status(s->ink) && glGetError() == GL_NO_ERROR;
}

typedef struct { float x,y,w,h,cx,cy,cw,ch,alpha; } Box;

uint32_t carmine_glx_paint(uint64_t t, uint32_t i, const Box *b, uint32_t kind,
                           const unsigned char *bytes, size_t n) {
    Surface *s = get(t,i);
    if (!s || !s->ink || glXGetCurrentContext() != s->ctx || n > 1048576) return 0;
    if (kind && n && memchr(bytes,0,n)) return 0;
    if (!(b->alpha > 0)) return 1;
    /* Resolve against the actual drawable measured at begin, even if a
       configure event is still waiting in the queue. */
    Box full;
    if (b->cx == 0 && b->cy == 0 && b->cw == 0 && b->ch == 0) {
        full = *b;
        full.cw = (float)s->w;
        full.ch = (float)s->h;
        b = &full;
    } else if (!(b->cw > 0 && b->ch > 0) || !isfinite(b->cx) || !isfinite(b->cy) ||
               !isfinite(b->cw) || !isfinite(b->ch)) {
        return 1;
    }
    if (!kind) {
        float x = fmaxf(0,fmaxf(b->x,b->cx)), y = fmaxf(0,fmaxf(b->y,b->cy));
        float r = fminf(s->w,fminf(b->x+b->w,b->cx+b->cw));
        float bot = fminf(s->h,fminf(b->y+b->h,b->cy+b->ch));
        if (r > x && bot > y) {
            glEnable(GL_SCISSOR_TEST);
            glScissor((int)x,s->h-(int)ceilf(bot),(int)ceilf(r)-(int)x,(int)ceilf(bot)-(int)y);
            glClearColor(0.18f,0.28f,0.41f,1);
            glClear(GL_COLOR_BUFFER_BIT);
            glDisable(GL_SCISSOR_TEST);
        }
        return 1;
    }
    if (!n) return 1;
    char *text = malloc(n+1);
    if (!text) return 0;
    memcpy(text,bytes,n);
    text[n] = 0;
    cairo_t *c = cairo_create(s->ink);
    cairo_rectangle(c,b->cx,b->cy,b->cw,b->ch);
    cairo_clip(c);
    cairo_select_font_face(c,"sans",CAIRO_FONT_SLANT_NORMAL,CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(c,14);
    cairo_set_source_rgba(c,1,1,1,b->alpha);
    cairo_move_to(c,b->x,b->y+13);
    cairo_show_text(c,text);
    int ok = !cairo_status(c);
    cairo_destroy(c);
    free(text);
    return ok;
}

uint64_t carmine_glx_end(uint64_t t, uint32_t i) {
    Surface *s = get(t,i);
    if (!s || !s->ink || glXGetCurrentContext() != s->ctx) return 0;
    size_t len = (size_t)s->w*s->h*4;
    unsigned char *buf = realloc(s->rgba,len);
    if (!buf) return 0;
    s->rgba = buf;
    cairo_surface_flush(s->ink);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE,GL_ONE_MINUS_SRC_ALPHA);
    glRasterPos2i(-1,1);
    glPixelZoom(1,-1);
    glDrawPixels(s->w,s->h,GL_BGRA,GL_UNSIGNED_BYTE,cairo_image_surface_get_data(s->ink));
    glDisable(GL_BLEND);
    glReadBuffer(GL_BACK);
    glReadPixels(0,0,s->w,s->h,GL_RGBA,GL_UNSIGNED_BYTE,buf);
    if (glGetError() != GL_NO_ERROR) return 0;
    glXSwapBuffers(app.d,s->win);
    ++s->swaps;
    s->length = len;
    return ((uint64_t)s->w << 32) | (unsigned)s->h;
}

typedef struct { uint64_t window, swaps; } Swapped;

/* Only the assigned server has the required unobscured, owned windows.
   Inspect the X drawable after swap, independently of GL_BACK readback. */
uint32_t carmine_glx_observe(uint64_t t, uint32_t i, Swapped *out) {
    Surface *s = get(t,i);
    XWindowAttributes a;
    if (!app.isolated || !s || !out || !s->visible || !s->length ||
        !XGetWindowAttributes(app.d,s->win,&a) || !exposed(i,&a) ||
        a.width != s->w || a.height != s->h || a.depth != 24 ||
        a.visual->class != TrueColor || a.visual->red_mask != 0xff0000 ||
        a.visual->green_mask != 0xff00 || a.visual->blue_mask != 0xff ||
        !glXMakeCurrent(app.d,s->win,s->ctx)) return 0;
    glXWaitGL();
    XImage *image = XGetImage(app.d,s->win,0,0,s->w,s->h,AllPlanes,ZPixmap);
    if (!image) return 0;
    int ok = 1;
    for (int y=0; ok && y<s->h; ++y) {
        const unsigned char *row = s->rgba + (size_t)(s->h-1-y)*s->w*4;
        for (int x=0; x<s->w; ++x) {
            const unsigned char *p = row + 4*x;
            unsigned long rgb = ((unsigned long)p[0]<<16) | ((unsigned long)p[1]<<8) | p[2];
            if ((XGetPixel(image,x,y) & 0xffffffUL) != rgb) { ok = 0; break; }
        }
    }
    XDestroyImage(image);
    if (!ok) return 0;
    *out = (Swapped){s->win,s->swaps};
    return 1;
}

uint32_t carmine_glx_copy(uint64_t t, uint32_t i, unsigned char *dst, size_t n) {
    Surface *s = get(t,i);
    if (!s || !n || n != s->length) return 0;
    size_t stride = 4u*s->w;
    for (int y=0; y<s->h; ++y)
        memcpy(dst+y*stride,s->rgba+(s->h-1-y)*stride,stride);
    return 1;
}

uint32_t carmine_glx_focused(uint64_t t, uint32_t i) {
    Surface *s = get(t,i);
    Window focus;
    int revert;
    return s && XGetInputFocus(app.d,&focus,&revert) && focus == s->win;
}

/* Xlib owns the event queue. Check this one request on the same connection
   so a racing unmap returns BadMatch here without changing Xlib's handler. */
static int focus_window(Display *d, Window win) {
    XFlush(d);
    xcb_connection_t *c = XGetXCBConnection(d);
    if (!c) return 0;
    xcb_void_cookie_t cookie = xcb_set_input_focus_checked(
        c, XCB_INPUT_FOCUS_PARENT, (xcb_window_t)win, XCB_CURRENT_TIME);
    xcb_generic_error_t *error = xcb_request_check(c,cookie);
    if (error) {
        free(error);
        return 0;
    }
    return !xcb_connection_has_error(c);
}

/* Requests go through X, including synthetic input on owned windows. */
uint32_t carmine_glx_request(uint64_t t, uint32_t i, uint32_t op, uint32_t a, uint32_t b) {
    Surface *s = get(t,i);
    if (!s || (!s->visible && op != 2)) return 0;
    Display *d = app.d;
    XEvent e = {0};
    e.xany.display = d;
    e.xany.window = s->win;
    if (op == 1 && valid(a,b)) XResizeWindow(d,s->win,a,b);
    else if (op == 2) {
        if (!focus_window(d,s->win)) return 0;
    }
    else if (op == 3) {
        e.type = ClientMessage;
        e.xclient.message_type = app.protocols;
        e.xclient.format = 32;
        e.xclient.data.l[0] = app.quit;
        if (!XSendEvent(d,s->win,False,NoEventMask,&e)) return 0;
    } else if (op == 4 && a && a <= 12) {
        e.type = KeyPress;
        e.xkey.keycode = XKeysymToKeycode(d,XK_F1+a-1);
        if (!e.xkey.keycode || !XSendEvent(d,s->win,False,KeyPressMask,&e)) return 0;
    } else if (op == 5 && a < 8192 && b < 8192) {
        e.type = ButtonPress;
        e.xbutton.button = Button1;
        e.xbutton.x = (int)a;
        e.xbutton.y = (int)b;
        e.xbutton.same_screen = True;
        if (!XSendEvent(d,s->win,False,ButtonPressMask,&e)) return 0;
    } else return 0;
    XSync(d,False);
    return 1;
}

typedef struct { uint32_t slot, kind; int32_t a,b; } Event;
static uint32_t poll_events(uint64_t t, Event *out, int navigation) {
    if (!get(t,0)) return 0;
    *out = (Event){0};
    for (int n=0; n<128 && XPending(app.d); ++n) {
        XEvent e;
        XNextEvent(app.d,&e);
        unsigned i = e.xany.window == app.slot[0].win ? 0 : 1;
        Surface *s = get(t,i);
        if (!s || s->win != e.xany.window || (!s->visible && e.type != ConfigureNotify)) continue;
        out->slot = i;
        switch (e.type) {
        case ConfigureNotify:
            out->kind=1; out->a=e.xconfigure.width; out->b=e.xconfigure.height; break;
        case FocusIn: case FocusOut:
            if (e.xfocus.detail == NotifyPointer || e.xfocus.mode != NotifyNormal) continue;
            out->kind=e.type == FocusIn ? 2 : 9; break;
        case ClientMessage:
            if (e.xclient.message_type != app.protocols || e.xclient.format != 32 ||
                (Atom)e.xclient.data.l[0] != app.quit) continue;
            out->kind=3; break;
        case KeyPress: {
            KeySym k = XLookupKeysym(&e.xkey,0);
            if (k >= XK_F1 && k <= XK_F12) {
                out->kind=4; out->a=k-XK_F1+1; break;
            }
            if (!navigation || (k != XK_Tab && k != XK_Return)) continue;
            /* Never turn a chord into a plain activation. Num Lock need
               not be bound to the same modifier on every keyboard. */
            unsigned state = e.xkey.state;
            if (state & (ShiftMask | ControlMask)) continue;
            unsigned mods = state & (Mod1Mask | Mod2Mask | Mod3Mask | Mod4Mask | Mod5Mask);
            if (mods && (mods & ~XkbKeysymToModifiers(app.d,XK_Num_Lock))) continue;
            out->kind = k == XK_Tab ? 10 : 11;
            break;
        }
        case MotionNotify: out->kind=5; out->a=e.xmotion.x; out->b=e.xmotion.y; break;
        case ButtonPress: case ButtonRelease:
            if (e.xbutton.button != Button1) continue;
            out->kind=e.type == ButtonPress ? 6 : 7;
            out->a=e.xbutton.x; out->b=e.xbutton.y; break;
        case Expose: out->kind=8; break;
        default: continue;
        }
        break;
    }
    return 1;
}

uint32_t carmine_glx_poll(uint64_t t, Event *out) {
    return poll_events(t,out,0);
}

uint32_t carmine_glx_poll_navigation(uint64_t t, Event *out) {
    return poll_events(t,out,1);
}
