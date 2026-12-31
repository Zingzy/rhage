#ifndef RHAGE_CURSOR_DARWIN_H
#define RHAGE_CURSOR_DARWIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RHAGE_CURSOR_DARWIN_MAX_DIM 128

typedef struct PulseDarwinCursor {
    uint16_t hot_x;
    uint16_t hot_y;
    uint16_t width;
    uint16_t height;
    uint32_t rgba_len;
} PulseDarwinCursor;

int32_t pulse_darwin_capture_cursor(
    uint8_t *out_rgba,
    int32_t max_rgba,
    PulseDarwinCursor *out
);

int32_t pulse_darwin_test_render_synthetic_cursor(
    int32_t src_w,
    int32_t src_h,
    double pt_w,
    double pt_h,
    double hot_x,
    double hot_y,
    uint8_t premul_r,
    uint8_t premul_g,
    uint8_t premul_b,
    uint8_t alpha,
    uint8_t *out_rgba,
    int32_t max_rgba,
    PulseDarwinCursor *out
);

#ifdef __cplusplus
}
#endif

#endif
