#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "rhage_x11.h"

#include <dlfcn.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#ifndef RHAGE_NO_X11
#include <X11/Xlib.h>
#include <X11/keysym.h>
#include <X11/extensions/XTest.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrandr.h>
#endif

#define RHAGE_DSCP_AF41_TOS (34 << 2)
#define RHAGE_SO_PRIORITY_VI 5
#define RHAGE_XK_SHIFT_L 0xffe1u
#define RHAGE_XK_SHIFT_R 0xffe2u
#define RHAGE_MAX_HELD_KEYSYMS 64

#define RHAGE_EV_SYN 0x00u
#define RHAGE_EV_KEY 0x01u
#define RHAGE_EV_REL 0x02u

#define RHAGE_SYN_REPORT 0x00u

#define RHAGE_REL_X 0x00u
#define RHAGE_REL_Y 0x01u
#define RHAGE_REL_HWHEEL 0x06u
#define RHAGE_REL_WHEEL 0x08u
#define RHAGE_REL_WHEEL_HI_RES 0x0bu
#define RHAGE_REL_HWHEEL_HI_RES 0x0cu

#define RHAGE_BTN_LEFT 0x110u
#define RHAGE_BTN_RIGHT 0x111u
#define RHAGE_BTN_MIDDLE 0x112u
#define RHAGE_BUS_USB 0x03u

#define RHAGE_UINPUT_MAX_NAME_SIZE 80
#define RHAGE_UINPUT_ABS_CNT 64

#define RHAGE_UI_DEV_CREATE  0x00005501UL
#define RHAGE_UI_DEV_DESTROY 0x00005502UL
#define RHAGE_UI_DEV_SETUP   0x405c5503UL
#define RHAGE_UI_SET_EVBIT   0x40045564UL
#define RHAGE_UI_SET_KEYBIT  0x40045565UL
#define RHAGE_UI_SET_RELBIT  0x40045566UL

typedef struct RhageUInputID {
    uint16_t bustype;
    uint16_t vendor;
    uint16_t product;
    uint16_t version;
} RhageUInputID;

typedef struct RhageUInputSetup {
    RhageUInputID id;
    char name[RHAGE_UINPUT_MAX_NAME_SIZE];
    uint32_t ff_effects_max;
} RhageUInputSetup;

typedef struct RhageUInputUserDev {
    char name[RHAGE_UINPUT_MAX_NAME_SIZE];
    RhageUInputID id;
    uint32_t ff_effects_max;
    int32_t absmax[RHAGE_UINPUT_ABS_CNT];
    int32_t absmin[RHAGE_UINPUT_ABS_CNT];
    int32_t absfuzz[RHAGE_UINPUT_ABS_CNT];
    int32_t absflat[RHAGE_UINPUT_ABS_CNT];
} RhageUInputUserDev;

typedef struct RhageInputEvent {
    struct timeval time;
    uint16_t type;
    uint16_t code;
    int32_t value;
} RhageInputEvent;

_Static_assert(sizeof(RhageUInputSetup) == 92, "RhageUInputSetup must match Linux uinput_setup ABI");
_Static_assert(sizeof(RhageUInputUserDev) == 1116, "RhageUInputUserDev must match Linux uinput_user_dev ABI");

struct RhageUInputCtx {
    int fd;
};

int rhage_platform_is_linux(void) {
#if defined(__linux__)
    return 1;
#else
    return 0;
#endif
}

int rhage_dlopen_probe(const char *soname, const char *symbol) {
    if (!soname || soname[0] == '\0') {
        return 0;
    }
    void *handle = dlopen(soname, RTLD_LAZY | RTLD_LOCAL);
    if (!handle) {
        return 0;
    }
    int ok = 1;
    if (symbol && symbol[0] != '\0') {
        (void)dlerror();
        void *sym = dlsym(handle, symbol);
        if (!sym) {
            ok = 0;
        }
    }
    dlclose(handle);
    return ok;
}

static int parse_x11_display_num(const char *display) {
    if (!display || display[0] == '\0') {
        display = getenv("DISPLAY");
    }
    if (!display || display[0] == '\0') {
        return -1;
    }
    const char *colon = strrchr(display, ':');
    if (!colon || colon[1] == '\0') {
        return -1;
    }
    char *end = NULL;
    long n = strtol(colon + 1, &end, 10);
    if (end == colon + 1 || n < 0 || n > 65535) {
        return -1;
    }
    return (int)n;
}

static int read_small_file(const char *path, char *buf, size_t cap) {
    if (!path || !buf || cap < 2) {
        return -1;
    }
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return -1;
    }
    ssize_t n = read(fd, buf, cap - 1);
    close(fd);
    if (n <= 0) {
        return -1;
    }
    buf[n] = '\0';
    return (int)n;
}

static void trim_trailing_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

int rhage_uinput_display_supports(const char *display_name) {
    const char *env = getenv("PULSE_SMOOTH_SCROLL");
    if (env && env[0] != '\0') {
        if (strcasecmp(env, "uinput") == 0 || strcmp(env, "1") == 0 ||
            strcasecmp(env, "true") == 0 || strcasecmp(env, "force") == 0) {
            return 1;
        }
        if (strcasecmp(env, "xtest") == 0 || strcmp(env, "0") == 0 ||
            strcasecmp(env, "false") == 0 || strcasecmp(env, "off") == 0) {
            return 0;
        }
    }

    int disp_num = parse_x11_display_num(display_name);
    if (disp_num < 0) {
        return 0;
    }

    char path[128];
    char buf[128];
    snprintf(path, sizeof(path), "/tmp/.X%d-lock", disp_num);
    if (read_small_file(path, buf, sizeof(buf)) < 0) {
        return 0;
    }
    trim_trailing_ws(buf);
    char *end = NULL;
    long pid = strtol(buf, &end, 10);
    if (end == buf || pid <= 0) {
        return 0;
    }

    snprintf(path, sizeof(path), "/proc/%ld/comm", pid);
    if (read_small_file(path, buf, sizeof(buf)) < 0) {
        return 0;
    }
    trim_trailing_ws(buf);
    if (strcmp(buf, "Xvfb") == 0) {
        return 0;
    }
    if (strcmp(buf, "Xorg") != 0 && strcmp(buf, "Xorg.bin") != 0 && strcmp(buf, "Xwayland") != 0) {
        return 0;
    }

    snprintf(path, sizeof(path), "/proc/%ld/fd", pid);
    DIR *dir = opendir(path);
    if (!dir) {
        return 1;
    }
    struct dirent *ent = NULL;
    while ((ent = readdir(dir)) != NULL) {
        if (ent->d_name[0] == '.') {
            continue;
        }
        char link_path[256];
        char target[256];
        snprintf(link_path, sizeof(link_path), "%s/%s", path, ent->d_name);
        ssize_t n = readlink(link_path, target, sizeof(target) - 1);
        if (n > 0) {
            target[n] = '\0';
            if (strncmp(target, "/dev/input/event", 16) == 0) {
                closedir(dir);
                return 1;
            }
        }
    }
    closedir(dir);
    return 0;
}

static int uinput_ioctl_call(int fd, unsigned long req, unsigned long arg) {
    return ioctl(fd, req, arg) == 0 ? 0 : -errno;
}

RhageUInputCtx *rhage_uinput_open(void) {
    static const char *paths[] = {"/dev/uinput", "/dev/input/uinput", NULL};
    int fd = -1;
    for (int i = 0; paths[i] != NULL; i++) {
        fd = open(paths[i], O_WRONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            break;
        }
    }
    if (fd < 0) {
        return NULL;
    }

    if (uinput_ioctl_call(fd, RHAGE_UI_SET_EVBIT, RHAGE_EV_KEY) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_EVBIT, RHAGE_EV_REL) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_KEYBIT, RHAGE_BTN_LEFT) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_KEYBIT, RHAGE_BTN_RIGHT) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_KEYBIT, RHAGE_BTN_MIDDLE) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_RELBIT, RHAGE_REL_X) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_RELBIT, RHAGE_REL_Y) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_RELBIT, RHAGE_REL_WHEEL) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_RELBIT, RHAGE_REL_WHEEL_HI_RES) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_RELBIT, RHAGE_REL_HWHEEL) < 0 ||
        uinput_ioctl_call(fd, RHAGE_UI_SET_RELBIT, RHAGE_REL_HWHEEL_HI_RES) < 0) {
        close(fd);
        return NULL;
    }

    static const char dev_name[] = "Rhage Smooth Wheel";
    RhageUInputID id;
    id.bustype = RHAGE_BUS_USB;
    id.vendor = 0x1d6bu;
    id.product = 0x0104u;
    id.version = 1u;

    RhageUInputSetup setup;
    memset(&setup, 0, sizeof(setup));
    setup.id = id;
    memcpy(setup.name, dev_name, sizeof(dev_name));

    if (ioctl(fd, RHAGE_UI_DEV_SETUP, &setup) != 0) {
        if (errno == ENOTTY || errno == EINVAL) {
            RhageUInputUserDev legacy;
            memset(&legacy, 0, sizeof(legacy));
            memcpy(legacy.name, dev_name, sizeof(dev_name));
            legacy.id = id;
            ssize_t wn = write(fd, &legacy, sizeof(legacy));
            if (wn != (ssize_t)sizeof(legacy)) {
                close(fd);
                return NULL;
            }
        } else {
            close(fd);
            return NULL;
        }
    }

    if (ioctl(fd, RHAGE_UI_DEV_CREATE) != 0) {
        close(fd);
        return NULL;
    }

    RhageUInputCtx *ctx = (RhageUInputCtx *)calloc(1, sizeof(RhageUInputCtx));
    if (!ctx) {
        (void)ioctl(fd, RHAGE_UI_DEV_DESTROY);
        close(fd);
        return NULL;
    }
    ctx->fd = fd;
    return ctx;
}

int rhage_uinput_emit_wheel(
    RhageUInputCtx *ctx,
    int32_t hi_x,
    int32_t low_x,
    int32_t hi_y,
    int32_t low_y
) {
    if (!ctx || ctx->fd < 0) {
        return -1;
    }
    if (hi_x == 0 && low_x == 0 && hi_y == 0 && low_y == 0) {
        return 0;
    }

    RhageInputEvent evs[5];
    memset(evs, 0, sizeof(evs));
    int n = 0;
    if (hi_y != 0) {
        evs[n].type = RHAGE_EV_REL;
        evs[n].code = RHAGE_REL_WHEEL_HI_RES;
        evs[n].value = hi_y;
        n++;
    }
    if (low_y != 0) {
        evs[n].type = RHAGE_EV_REL;
        evs[n].code = RHAGE_REL_WHEEL;
        evs[n].value = low_y;
        n++;
    }
    if (hi_x != 0) {
        evs[n].type = RHAGE_EV_REL;
        evs[n].code = RHAGE_REL_HWHEEL_HI_RES;
        evs[n].value = hi_x;
        n++;
    }
    if (low_x != 0) {
        evs[n].type = RHAGE_EV_REL;
        evs[n].code = RHAGE_REL_HWHEEL;
        evs[n].value = low_x;
        n++;
    }
    evs[n].type = RHAGE_EV_SYN;
    evs[n].code = RHAGE_SYN_REPORT;
    evs[n].value = 0;
    n++;

    const uint8_t *p = (const uint8_t *)evs;
    size_t rem = (size_t)n * sizeof(RhageInputEvent);
    while (rem > 0) {
        ssize_t wn = write(ctx->fd, p, rem);
        if (wn < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        p += (size_t)wn;
        rem -= (size_t)wn;
    }
    return 0;
}

void rhage_uinput_close(RhageUInputCtx *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->fd >= 0) {
        (void)ioctl(ctx->fd, RHAGE_UI_DEV_DESTROY);
        close(ctx->fd);
        ctx->fd = -1;
    }
    free(ctx);
}

int rhage_socket_apply_qos(int fd) {
    if (fd < 0) {
        return -1;
    }
    int one = 1;
    if (setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) != 0) {
        return -1;
    }
    int tos = RHAGE_DSCP_AF41_TOS;
    int v4_rc = setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
    int v6_rc = setsockopt(fd, IPPROTO_IPV6, IPV6_TCLASS, &tos, sizeof(tos));
#ifdef SO_PRIORITY
    int prio = RHAGE_SO_PRIORITY_VI;
    (void)setsockopt(fd, SOL_SOCKET, SO_PRIORITY, &prio, sizeof(prio));
#endif
    if (v4_rc != 0 && v6_rc != 0) {
        return -1;
    }
    return 0;
}

#ifndef RHAGE_NO_X11

struct RhageCursorCtx {
    Display *dpy;
    Window root;
    int xfixes_available;
    int xfixes_can_hide;
    int xfixes_event_base;
    int hidden;
    unsigned long last_serial;
};

struct RhageInputCtx {
    Display *dpy;
    Window root;
    int width;
    int height;
    KeyCode shift_keycode;
    int shift_down;
    uint32_t held_keysyms[RHAGE_MAX_HELD_KEYSYMS];
    int held_count;
};

RhageCursorCtx *rhage_cursor_open(const char *display_name, int hide_remote) {
    Display *dpy = XOpenDisplay((display_name && display_name[0] != '\0') ? display_name : NULL);
    if (!dpy) {
        return NULL;
    }
    RhageCursorCtx *ctx = (RhageCursorCtx *)calloc(1, sizeof(RhageCursorCtx));
    if (!ctx) {
        XCloseDisplay(dpy);
        return NULL;
    }
    ctx->dpy = dpy;
    ctx->root = DefaultRootWindow(dpy);

    int ev_base = 0;
    int err_base = 0;
    if (XFixesQueryExtension(dpy, &ev_base, &err_base)) {
        int major = 4;
        int minor = 0;
        if (XFixesQueryVersion(dpy, &major, &minor)) {
            ctx->xfixes_event_base = ev_base;
            if (major >= 2) {
                ctx->xfixes_available = 1;
                XFixesSelectCursorInput(dpy, ctx->root, XFixesDisplayCursorNotifyMask);
            }
            if (major >= 4) {
                ctx->xfixes_can_hide = 1;
                if (hide_remote) {
                    XFixesHideCursor(dpy, ctx->root);
                    ctx->hidden = 1;
                }
            }
            XFlush(dpy);
        }
    }
    return ctx;
}

int rhage_cursor_available(const RhageCursorCtx *ctx) {
    return (ctx && ctx->xfixes_available) ? 1 : 0;
}

int rhage_cursor_is_hidden(const RhageCursorCtx *ctx) {
    return (ctx && ctx->hidden) ? 1 : 0;
}

int rhage_cursor_set_hidden(RhageCursorCtx *ctx, int hide) {
    if (!ctx || !ctx->dpy || !ctx->xfixes_can_hide) {
        return 0;
    }
    if (hide && !ctx->hidden) {
        XFixesHideCursor(ctx->dpy, ctx->root);
        XFlush(ctx->dpy);
        ctx->hidden = 1;
    } else if (!hide && ctx->hidden) {
        XFixesShowCursor(ctx->dpy, ctx->root);
        XFlush(ctx->dpy);
        ctx->hidden = 0;
    }
    return 1;
}

int rhage_cursor_grab(
    RhageCursorCtx *ctx,
    uint16_t *out_hx,
    uint16_t *out_hy,
    uint16_t *out_w,
    uint16_t *out_h,
    uint8_t *out_rgba,
    int max_rgba,
    int *out_unchanged_serial
) {
    if (!ctx || !ctx->dpy || !ctx->xfixes_available ||
        !out_hx || !out_hy || !out_w || !out_h || !out_rgba || !out_unchanged_serial) {
        return -1;
    }
    *out_unchanged_serial = 0;

    XFixesCursorImage *img = XFixesGetCursorImage(ctx->dpy);
    if (!img) {
        return -1;
    }
    if (img->width == 0 || img->height == 0 || img->width > 256 || img->height > 256 || !img->pixels) {
        XFree(img);
        return -2;
    }
    if (ctx->last_serial != 0 && img->cursor_serial == ctx->last_serial) {
        XFree(img);
        *out_unchanged_serial = 1;
        return 0;
    }

    int w = (int)img->width;
    int h = (int)img->height;
    int npix = w * h;
    int nbytes = npix * 4;
    if (nbytes > max_rgba) {
        XFree(img);
        return -3;
    }

    int hx = (int)img->xhot;
    int hy = (int)img->yhot;
    if (hx < 0) hx = 0;
    if (hx >= w) hx = w - 1;
    if (hy < 0) hy = 0;
    if (hy >= h) hy = h - 1;

    for (int i = 0; i < npix; i++) {
        uint32_t px = (uint32_t)(img->pixels[i] & 0xFFFFFFFFUL);
        uint8_t a = (uint8_t)(px >> 24);
        uint8_t r = (uint8_t)(px >> 16);
        uint8_t g = (uint8_t)(px >> 8);
        uint8_t b = (uint8_t)(px);
        if (a == 0) {
            r = 0;
            g = 0;
            b = 0;
        } else if (a < 255) {
            int rr = ((int)r * 255 + (int)(a / 2)) / (int)a;
            int gg = ((int)g * 255 + (int)(a / 2)) / (int)a;
            int bb = ((int)b * 255 + (int)(a / 2)) / (int)a;
            r = (uint8_t)(rr > 255 ? 255 : rr);
            g = (uint8_t)(gg > 255 ? 255 : gg);
            b = (uint8_t)(bb > 255 ? 255 : bb);
        }
        int off = i * 4;
        out_rgba[off + 0] = r;
        out_rgba[off + 1] = g;
        out_rgba[off + 2] = b;
        out_rgba[off + 3] = a;
    }

    ctx->last_serial = img->cursor_serial;
    *out_hx = (uint16_t)hx;
    *out_hy = (uint16_t)hy;
    *out_w = (uint16_t)w;
    *out_h = (uint16_t)h;
    XFree(img);
    return nbytes;
}

void rhage_cursor_close(RhageCursorCtx *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->dpy) {
        if (ctx->hidden && ctx->xfixes_can_hide) {
            XFixesShowCursor(ctx->dpy, ctx->root);
            XFlush(ctx->dpy);
            ctx->hidden = 0;
        }
        XCloseDisplay(ctx->dpy);
        ctx->dpy = NULL;
    }
    free(ctx);
}

static void clamp_coords(const RhageInputCtx *ctx, double nx, double ny, int *out_x, int *out_y) {
    if (nx < 0.0) nx = 0.0;
    else if (nx > 1.0) nx = 1.0;
    if (ny < 0.0) ny = 0.0;
    else if (ny > 1.0) ny = 1.0;
    int max_w = ctx->width > 1 ? ctx->width - 1 : 0;
    int max_h = ctx->height > 1 ? ctx->height - 1 : 0;
    *out_x = (int)(nx * (double)max_w);
    *out_y = (int)(ny * (double)max_h);
}

static int lookup_keycode_and_shift(Display *dpy, uint32_t keysym, KeyCode *out_kc, int *out_shift) {
    KeyCode kc = XKeysymToKeycode(dpy, (KeySym)keysym);
    if (kc == 0) {
        return 0;
    }
    int ksyms_per = 0;
    KeySym *map = XGetKeyboardMapping(dpy, kc, 1, &ksyms_per);
    int need_shift = 0;
    if (map) {
        if (ksyms_per > 1 && map[0] != (KeySym)keysym && map[1] == (KeySym)keysym) {
            need_shift = 1;
        }
        XFree(map);
    }
    *out_kc = kc;
    *out_shift = need_shift;
    return 1;
}

static void track_held_keysym(RhageInputCtx *ctx, uint32_t keysym, int down) {
    if (down) {
        for (int i = 0; i < ctx->held_count; i++) {
            if (ctx->held_keysyms[i] == keysym) {
                return;
            }
        }
        if (ctx->held_count < RHAGE_MAX_HELD_KEYSYMS) {
            ctx->held_keysyms[ctx->held_count++] = keysym;
        }
    } else {
        for (int i = 0; i < ctx->held_count; i++) {
            if (ctx->held_keysyms[i] == keysym) {
                ctx->held_keysyms[i] = ctx->held_keysyms[--ctx->held_count];
                return;
            }
        }
    }
}

RhageInputCtx *rhage_input_open(const char *display_name, int width, int height) {
    Display *dpy = XOpenDisplay((display_name && display_name[0] != '\0') ? display_name : NULL);
    if (!dpy) {
        return NULL;
    }
    int ev_base = 0;
    int err_base = 0;
    int major = 0;
    int minor = 0;
    if (!XTestQueryExtension(dpy, &ev_base, &err_base, &major, &minor)) {
        XCloseDisplay(dpy);
        return NULL;
    }
    RhageInputCtx *ctx = (RhageInputCtx *)calloc(1, sizeof(RhageInputCtx));
    if (!ctx) {
        XCloseDisplay(dpy);
        return NULL;
    }
    int screen = DefaultScreen(dpy);
    ctx->dpy = dpy;
    ctx->root = DefaultRootWindow(dpy);
    int sw = DisplayWidth(dpy, screen);
    int sh = DisplayHeight(dpy, screen);
    ctx->width = sw > 0 ? sw : width;
    ctx->height = sh > 0 ? sh : height;
    ctx->shift_keycode = XKeysymToKeycode(dpy, RHAGE_XK_SHIFT_L);
    return ctx;
}

void rhage_input_set_size(RhageInputCtx *ctx, int width, int height) {
    if (!ctx || width <= 0 || height <= 0) {
        return;
    }
    ctx->width = width;
    ctx->height = height;
}

int rhage_input_move(RhageInputCtx *ctx, double nx, double ny) {
    if (!ctx || !ctx->dpy) {
        return -1;
    }
    int px = 0;
    int py = 0;
    clamp_coords(ctx, nx, ny, &px, &py);
    XTestFakeMotionEvent(ctx->dpy, DefaultScreen(ctx->dpy), px, py, CurrentTime);
    XFlush(ctx->dpy);
    return 0;
}

int rhage_input_button(RhageInputCtx *ctx, uint8_t button, int down, double nx, double ny) {
    if (!ctx || !ctx->dpy) {
        return -1;
    }
    int px = 0;
    int py = 0;
    clamp_coords(ctx, nx, ny, &px, &py);
    XTestFakeMotionEvent(ctx->dpy, DefaultScreen(ctx->dpy), px, py, CurrentTime);
    XTestFakeButtonEvent(ctx->dpy, (unsigned int)button, down ? True : False, CurrentTime);
    XFlush(ctx->dpy);
    return 0;
}

static void emit_wheel_steps(Display *dpy, unsigned int btn, int steps) {
    if (steps > 12) {
        steps = 12;
    }
    for (int i = 0; i < steps; i++) {
        XTestFakeButtonEvent(dpy, btn, True, CurrentTime);
        XTestFakeButtonEvent(dpy, btn, False, CurrentTime);
    }
}

int rhage_input_wheel(RhageInputCtx *ctx, int has_pos, double nx, double ny, int dx, int dy) {
    if (!ctx || !ctx->dpy) {
        return -1;
    }
    if (has_pos) {
        int px = 0;
        int py = 0;
        clamp_coords(ctx, nx, ny, &px, &py);
        XTestFakeMotionEvent(ctx->dpy, DefaultScreen(ctx->dpy), px, py, CurrentTime);
    }
    if (dy < 0) {
        emit_wheel_steps(ctx->dpy, 4u, -dy);
    } else if (dy > 0) {
        emit_wheel_steps(ctx->dpy, 5u, dy);
    }
    if (dx < 0) {
        emit_wheel_steps(ctx->dpy, 6u, -dx);
    } else if (dx > 0) {
        emit_wheel_steps(ctx->dpy, 7u, dx);
    }
    XFlush(ctx->dpy);
    return 0;
}

int rhage_input_key(RhageInputCtx *ctx, uint32_t keysym, int down) {
    if (!ctx || !ctx->dpy) {
        return -1;
    }
    if (keysym == RHAGE_XK_SHIFT_L || keysym == RHAGE_XK_SHIFT_R) {
        ctx->shift_down = down ? 1 : 0;
    }
    KeyCode kc = 0;
    int need_shift = 0;
    if (!lookup_keycode_and_shift(ctx->dpy, keysym, &kc, &need_shift)) {
        if (!down) {
            track_held_keysym(ctx, keysym, 0);
        }
        return 0;
    }
    track_held_keysym(ctx, keysym, down);
    int synth_shift = down && need_shift && !ctx->shift_down && ctx->shift_keycode != 0;
    if (synth_shift) {
        XTestFakeKeyEvent(ctx->dpy, ctx->shift_keycode, True, CurrentTime);
    }
    XTestFakeKeyEvent(ctx->dpy, kc, down ? True : False, CurrentTime);
    if (synth_shift) {
        XTestFakeKeyEvent(ctx->dpy, ctx->shift_keycode, False, CurrentTime);
    }
    XFlush(ctx->dpy);
    return 0;
}

int rhage_input_release_all(RhageInputCtx *ctx) {
    if (!ctx || !ctx->dpy) {
        return -1;
    }
    static const uint32_t mod_keysyms[] = {
        0xffe1u, 0xffe2u, 0xffe3u, 0xffe4u,
        0xffe9u, 0xffeau, 0xffebu, 0xffecu
    };
    uint8_t released[256];
    memset(released, 0, sizeof(released));

    ctx->shift_down = 0;
    for (int i = 0; i < ctx->held_count; i++) {
        KeyCode kc = XKeysymToKeycode(ctx->dpy, (KeySym)ctx->held_keysyms[i]);
        if (kc != 0 && !released[kc]) {
            XTestFakeKeyEvent(ctx->dpy, kc, False, CurrentTime);
            released[kc] = 1;
        }
    }
    ctx->held_count = 0;

    for (size_t i = 0; i < sizeof(mod_keysyms) / sizeof(mod_keysyms[0]); i++) {
        KeyCode kc = XKeysymToKeycode(ctx->dpy, (KeySym)mod_keysyms[i]);
        if (kc != 0 && !released[kc]) {
            XTestFakeKeyEvent(ctx->dpy, kc, False, CurrentTime);
            released[kc] = 1;
        }
    }
    for (unsigned int btn = 1u; btn <= 3u; btn++) {
        XTestFakeButtonEvent(ctx->dpy, btn, False, CurrentTime);
    }
    XFlush(ctx->dpy);
    return 0;
}

void rhage_input_close(RhageInputCtx *ctx) {
    if (!ctx) {
        return;
    }
    if (ctx->dpy) {
        XCloseDisplay(ctx->dpy);
        ctx->dpy = NULL;
    }
    free(ctx);
}

int rhage_x11_probe(const char *display_name, RhageX11ProbeResult *out) {
    if (!out) {
        return -1;
    }
    memset(out, 0, sizeof(*out));
    Display *dpy = XOpenDisplay((display_name && display_name[0] != '\0') ? display_name : NULL);
    if (!dpy) {
        return 0;
    }
    int screen = DefaultScreen(dpy);
    out->connected = 1;
    out->width = DisplayWidth(dpy, screen);
    out->height = DisplayHeight(dpy, screen);
    out->depth = DefaultDepth(dpy, screen);

    int ev_base = 0;
    int err_base = 0;
    int maj = 0;
    int min = 0;
    if (XDamageQueryExtension(dpy, &ev_base, &err_base)) {
        maj = 1;
        min = 1;
        if (XDamageQueryVersion(dpy, &maj, &min)) {
            out->xdamage_ok = 1;
            out->xdamage_major = maj;
            out->xdamage_minor = min;
        }
    }
    if (XFixesQueryExtension(dpy, &ev_base, &err_base)) {
        maj = 5;
        min = 0;
        if (XFixesQueryVersion(dpy, &maj, &min)) {
            out->xfixes_ok = 1;
            out->xfixes_major = maj;
            out->xfixes_minor = min;
        }
    }
    if (XRRQueryExtension(dpy, &ev_base, &err_base)) {
        maj = 1;
        min = 5;
        if (XRRQueryVersion(dpy, &maj, &min)) {
            out->xrandr_ok = 1;
            out->xrandr_major = maj;
            out->xrandr_minor = min;
        }
    }
    XCloseDisplay(dpy);
    return 1;
}

#else

RhageCursorCtx *rhage_cursor_open(const char *display_name, int hide_remote) {
    (void)display_name;
    (void)hide_remote;
    return NULL;
}

int rhage_cursor_available(const RhageCursorCtx *ctx) {
    (void)ctx;
    return 0;
}

int rhage_cursor_is_hidden(const RhageCursorCtx *ctx) {
    (void)ctx;
    return 0;
}

int rhage_cursor_set_hidden(RhageCursorCtx *ctx, int hide) {
    (void)ctx;
    (void)hide;
    return 0;
}

int rhage_cursor_grab(
    RhageCursorCtx *ctx,
    uint16_t *out_hx,
    uint16_t *out_hy,
    uint16_t *out_w,
    uint16_t *out_h,
    uint8_t *out_rgba,
    int max_rgba,
    int *out_unchanged_serial
) {
    (void)ctx;
    (void)out_hx;
    (void)out_hy;
    (void)out_w;
    (void)out_h;
    (void)out_rgba;
    (void)max_rgba;
    if (out_unchanged_serial) *out_unchanged_serial = 0;
    return -1;
}

void rhage_cursor_close(RhageCursorCtx *ctx) {
    (void)ctx;
}

RhageInputCtx *rhage_input_open(const char *display_name, int width, int height) {
    (void)display_name;
    (void)width;
    (void)height;
    return NULL;
}

void rhage_input_set_size(RhageInputCtx *ctx, int width, int height) {
    (void)ctx;
    (void)width;
    (void)height;
}

int rhage_input_move(RhageInputCtx *ctx, double nx, double ny) {
    (void)ctx;
    (void)nx;
    (void)ny;
    return -1;
}

int rhage_input_button(RhageInputCtx *ctx, uint8_t button, int down, double nx, double ny) {
    (void)ctx;
    (void)button;
    (void)down;
    (void)nx;
    (void)ny;
    return -1;
}

int rhage_input_wheel(RhageInputCtx *ctx, int has_pos, double nx, double ny, int dx, int dy) {
    (void)ctx;
    (void)has_pos;
    (void)nx;
    (void)ny;
    (void)dx;
    (void)dy;
    return -1;
}

int rhage_input_key(RhageInputCtx *ctx, uint32_t keysym, int down) {
    (void)ctx;
    (void)keysym;
    (void)down;
    return -1;
}

int rhage_input_release_all(RhageInputCtx *ctx) {
    (void)ctx;
    return -1;
}

void rhage_input_close(RhageInputCtx *ctx) {
    (void)ctx;
}

int rhage_x11_probe(const char *display_name, RhageX11ProbeResult *out) {
    (void)display_name;
    if (out) memset(out, 0, sizeof(*out));
    return 0;
}

#endif
