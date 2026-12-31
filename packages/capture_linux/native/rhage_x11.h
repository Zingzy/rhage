#ifndef RHAGE_X11_H
#define RHAGE_X11_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RhageCursorCtx RhageCursorCtx;
typedef struct RhageInputCtx RhageInputCtx;
typedef struct RhageUInputCtx RhageUInputCtx;

typedef struct RhageX11ProbeResult {
    int connected;
    int width;
    int height;
    int depth;
    int xdamage_ok;
    int xdamage_major;
    int xdamage_minor;
    int xfixes_ok;
    int xfixes_major;
    int xfixes_minor;
    int xrandr_ok;
    int xrandr_major;
    int xrandr_minor;
} RhageX11ProbeResult;

int rhage_platform_is_linux(void);
int rhage_dlopen_probe(const char *soname, const char *symbol);

RhageCursorCtx *rhage_cursor_open(const char *display_name, int hide_remote);
int rhage_cursor_available(const RhageCursorCtx *ctx);
int rhage_cursor_is_hidden(const RhageCursorCtx *ctx);
int rhage_cursor_set_hidden(RhageCursorCtx *ctx, int hide);
int rhage_cursor_grab(
    RhageCursorCtx *ctx,
    uint16_t *out_hx,
    uint16_t *out_hy,
    uint16_t *out_w,
    uint16_t *out_h,
    uint8_t *out_rgba,
    int max_rgba,
    int *out_unchanged_serial
);
void rhage_cursor_close(RhageCursorCtx *ctx);

RhageInputCtx *rhage_input_open(const char *display_name, int width, int height);
void rhage_input_set_size(RhageInputCtx *ctx, int width, int height);
int rhage_input_move(RhageInputCtx *ctx, double nx, double ny);
int rhage_input_button(RhageInputCtx *ctx, uint8_t button, int down, double nx, double ny);
int rhage_input_wheel(RhageInputCtx *ctx, int has_pos, double nx, double ny, int dx, int dy);
int rhage_input_key(RhageInputCtx *ctx, uint32_t keysym, int down);
int rhage_input_release_all(RhageInputCtx *ctx);
void rhage_input_close(RhageInputCtx *ctx);

int rhage_uinput_display_supports(const char *display_name);
RhageUInputCtx *rhage_uinput_open(void);
int rhage_uinput_emit_wheel(
    RhageUInputCtx *ctx,
    int32_t hi_x,
    int32_t low_x,
    int32_t hi_y,
    int32_t low_y
);
void rhage_uinput_close(RhageUInputCtx *ctx);

int rhage_x11_probe(const char *display_name, RhageX11ProbeResult *out);
int rhage_socket_apply_qos(int fd);

#ifdef __cplusplus
}
#endif

#endif
