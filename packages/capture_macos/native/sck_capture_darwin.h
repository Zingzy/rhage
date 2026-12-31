#ifndef RHAGE_SCK_CAPTURE_DARWIN_H
#define RHAGE_SCK_CAPTURE_DARWIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct SCKCaptureHandle SCKCaptureHandle;

typedef struct SCKCapturedFrame {
    void *pixel_buffer;
    int32_t width;
    int32_t height;
    uint32_t grab_us;
    float dirty_pct;
    int32_t dirty_rects;
    int32_t has_dirty;
} SCKCapturedFrame;

void sck_main_display_pixel_size(int32_t *out_w, int32_t *out_h);

SCKCaptureHandle *sck_capture_create(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t chroma_mode,
    char *err_buf,
    size_t err_buf_len
);

SCKCaptureHandle *sck_capture_create_ex(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t chroma_mode,
    int32_t capture_audio,
    char *err_buf,
    size_t err_buf_len
);

SCKCaptureHandle *sck_capture_create_with_options(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t chroma_mode,
    int32_t capture_audio,
    int32_t hide_remote_cursor,
    char *err_buf,
    size_t err_buf_len
);

int32_t sck_capture_start(SCKCaptureHandle *cap, char *err_buf, size_t err_buf_len);
void sck_capture_stop(SCKCaptureHandle *cap);
void sck_capture_destroy(SCKCaptureHandle *cap);

int32_t sck_capture_width(SCKCaptureHandle *cap);
int32_t sck_capture_height(SCKCaptureHandle *cap);
int32_t sck_capture_audio_enabled(SCKCaptureHandle *cap);
int32_t sck_capture_shows_cursor(SCKCaptureHandle *cap);

int32_t sck_capture_wait_frame(SCKCaptureHandle *cap, int32_t timeout_ms, SCKCapturedFrame *out);

int32_t sck_capture_wait_audio(
    SCKCaptureHandle *cap,
    int32_t timeout_ms,
    uint8_t *out_pcm,
    int32_t out_cap,
    uint64_t *out_ts_us
);

int32_t sck_convert_float32_to_pcm16_interleaved(
    const float *left_or_interleaved,
    const float *right_planar,
    int32_t num_frames,
    int32_t src_channels,
    int32_t non_interleaved,
    int16_t *out_stereo_pcm16
);

#ifdef __cplusplus
}
#endif

#endif
