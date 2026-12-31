#include "nvenc_loader.h"
#include "pipewire_loader.h"
#include "rhage_opus.h"
#include "rhage_x11.h"
#include "vaapi_loader.h"
#include "v8_engine.h"

#include <stdio.h>
#include <string.h>

static void stub_set_err(char *buf, size_t cap, const char *msg) {
    if (buf && cap > 0) {
        snprintf(buf, cap, "%s", msg);
    }
}

int rhage_platform_is_linux(void) {
    return 0;
}

int rhage_dlopen_probe(const char *soname, const char *symbol) {
    (void)soname;
    (void)symbol;
    return 0;
}

V8Engine *v8_engine_create(
    const char *display_name,
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps
) {
    (void)display_name;
    (void)width;
    (void)height;
    (void)fps;
    (void)preset;
    (void)base_crf;
    (void)max_kbps;
    return NULL;
}

V8Engine *v8_engine_create_ex(
    const char *display_name,
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps,
    int b_intra_refresh
) {
    (void)display_name;
    (void)width;
    (void)height;
    (void)fps;
    (void)preset;
    (void)base_crf;
    (void)max_kbps;
    (void)b_intra_refresh;
    return NULL;
}

V8Engine *v8_engine_create_headless(
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps,
    int b_intra_refresh
) {
    (void)width;
    (void)height;
    (void)fps;
    (void)preset;
    (void)base_crf;
    (void)max_kbps;
    (void)b_intra_refresh;
    return NULL;
}

void v8_engine_destroy(V8Engine *eng) {
    (void)eng;
}

int v8_engine_width(V8Engine *eng) {
    (void)eng;
    return 0;
}

int v8_engine_height(V8Engine *eng) {
    (void)eng;
    return 0;
}

int v8_engine_intra_refresh(V8Engine *eng) {
    (void)eng;
    return 0;
}

int v8_engine_chroma_444(V8Engine *eng) {
    (void)eng;
    return 1;
}

const char *v8_engine_preset(V8Engine *eng) {
    (void)eng;
    return "";
}

void v8_engine_clear_damage(V8Engine *eng) {
    (void)eng;
}

int v8_set_intra_refresh(v8_engine_t *eng, int enabled) {
    (void)eng;
    (void)enabled;
    return -1;
}

int v8_set_chroma_444(v8_engine_t *eng, int enabled) {
    (void)eng;
    (void)enabled;
    return -1;
}

int v8_request_ltr_recovery(v8_engine_t *eng, uint32_t acked_frame_id) {
    (void)eng;
    (void)acked_frame_id;
    return -1;
}

void v8_engine_get_recovery_stats(v8_engine_t *eng, V8RecoveryStats *out) {
    (void)eng;
    if (out) {
        memset(out, 0, sizeof(*out));
    }
}

int v8_engine_wait_damage_rects(
    V8Engine *eng,
    int timeout_ms,
    V8Rect *out_rects,
    int max_rects,
    int *out_nrects,
    float *out_dirty_pct
) {
    (void)eng;
    (void)timeout_ms;
    (void)out_rects;
    (void)max_rects;
    if (out_nrects) *out_nrects = 0;
    if (out_dirty_pct) *out_dirty_pct = 0.0f;
    return 0;
}

int v8_engine_encode(
    V8Engine *eng,
    int full_grab,
    const V8Rect *rects,
    int nrects,
    int force_idr,
    float target_crf,
    int max_kbps,
    int use_roi,
    V8Frame *out
) {
    (void)eng;
    (void)full_grab;
    (void)rects;
    (void)nrects;
    (void)force_idr;
    (void)target_crf;
    (void)max_kbps;
    (void)use_roi;
    if (out) memset(out, 0, sizeof(*out));
    return -1;
}

int v8_engine_encode_bgrx(
    V8Engine *eng,
    const uint8_t *bgrx,
    size_t bgrx_stride,
    const V8Rect *rects,
    int nrects,
    int force_idr,
    float target_crf,
    int max_kbps,
    int use_roi,
    V8Frame *out
) {
    (void)eng;
    (void)bgrx;
    (void)bgrx_stride;
    (void)rects;
    (void)nrects;
    (void)force_idr;
    (void)target_crf;
    (void)max_kbps;
    (void)use_roi;
    if (out) memset(out, 0, sizeof(*out));
    return -1;
}

int v8_engine_copy_out(const V8Engine *eng, int size, uint8_t *dst, int dst_cap) {
    (void)eng;
    (void)size;
    (void)dst;
    (void)dst_cap;
    return -1;
}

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

int rhage_uinput_display_supports(const char *display_name) {
    (void)display_name;
    return 0;
}

RhageUInputCtx *rhage_uinput_open(void) {
    return NULL;
}

int rhage_uinput_emit_wheel(
    RhageUInputCtx *ctx,
    int32_t hi_x,
    int32_t low_x,
    int32_t hi_y,
    int32_t low_y
) {
    (void)ctx;
    (void)hi_x;
    (void)low_x;
    (void)hi_y;
    (void)low_y;
    return -1;
}

void rhage_uinput_close(RhageUInputCtx *ctx) {
    (void)ctx;
}

int rhage_x11_probe(const char *display_name, RhageX11ProbeResult *out) {
    (void)display_name;
    if (out) memset(out, 0, sizeof(*out));
    return 0;
}

int rhage_socket_apply_qos(int fd) {
    (void)fd;
    return -1;
}

int rhage_opus_probe(void) {
    return 0;
}

RhageOpusHandle *rhage_opus_open(int sample_rate, int channels, int bitrate_bps) {
    (void)sample_rate;
    (void)channels;
    (void)bitrate_bps;
    return NULL;
}

int rhage_opus_encode(
    RhageOpusHandle *h,
    const uint8_t *pcm16,
    int frame_samples_per_ch,
    uint8_t *out,
    int out_cap
) {
    (void)h;
    (void)pcm16;
    (void)frame_samples_per_ch;
    (void)out;
    (void)out_cap;
    return -1;
}

void rhage_opus_close(RhageOpusHandle *h) {
    (void)h;
}

int pulse_nvenc_probe(uint32_t *out_max_version, char *err_buf, size_t err_cap) {
    if (out_max_version) *out_max_version = 0;
    stub_set_err(err_buf, err_cap, "nvenc unavailable on non-Linux host");
    return 0;
}

PulseNVENCEncoder *pulse_nvenc_create(const PulseNVENCConfig *cfg, char *err_buf, size_t err_cap) {
    (void)cfg;
    stub_set_err(err_buf, err_cap, "nvenc unavailable on non-Linux host");
    return NULL;
}

int pulse_nvenc_encode_host(
    PulseNVENCEncoder *enc,
    const uint8_t *plane0,
    uint32_t stride0,
    const uint8_t *plane1,
    uint32_t stride1,
    const uint8_t *plane2,
    uint32_t stride2,
    uint32_t buffer_format,
    uint64_t pts_us,
    int force_idr,
    PulseNVENCEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    (void)enc;
    (void)plane0;
    (void)stride0;
    (void)plane1;
    (void)stride1;
    (void)plane2;
    (void)stride2;
    (void)buffer_format;
    (void)pts_us;
    (void)force_idr;
    if (out) memset(out, 0, sizeof(*out));
    stub_set_err(err_buf, err_cap, "nvenc unavailable on non-Linux host");
    return -1;
}

int pulse_nvenc_encode_dmabuf(
    PulseNVENCEncoder *enc,
    int dmabuf_fd,
    uint32_t width,
    uint32_t height,
    uint32_t stride,
    uint32_t size_bytes,
    uint32_t buffer_format,
    uint64_t pts_us,
    int force_idr,
    PulseNVENCEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    (void)enc;
    (void)dmabuf_fd;
    (void)width;
    (void)height;
    (void)stride;
    (void)size_bytes;
    (void)buffer_format;
    (void)pts_us;
    (void)force_idr;
    if (out) memset(out, 0, sizeof(*out));
    stub_set_err(err_buf, err_cap, "nvenc unavailable on non-Linux host");
    return -1;
}

int pulse_nvenc_update_rate(
    PulseNVENCEncoder *enc,
    uint32_t bitrate_kbps,
    uint32_t max_bitrate_kbps,
    char *err_buf,
    size_t err_cap
) {
    (void)enc;
    (void)bitrate_kbps;
    (void)max_bitrate_kbps;
    stub_set_err(err_buf, err_cap, "nvenc unavailable on non-Linux host");
    return -1;
}

void pulse_nvenc_destroy(PulseNVENCEncoder *enc) {
    (void)enc;
}

int pulse_vaapi_probe(
    const char *drm_node,
    int *out_va_major,
    int *out_va_minor,
    int *out_has_h264_lp,
    int *out_has_hevc_lp,
    char *err_buf,
    size_t err_cap
) {
    (void)drm_node;
    if (out_va_major) *out_va_major = 0;
    if (out_va_minor) *out_va_minor = 0;
    if (out_has_h264_lp) *out_has_h264_lp = 0;
    if (out_has_hevc_lp) *out_has_hevc_lp = 0;
    stub_set_err(err_buf, err_cap, "vaapi unavailable on non-Linux host");
    return 0;
}

PulseVAAPIEncoder *pulse_vaapi_create(const PulseVAAPIConfig *cfg, char *err_buf, size_t err_cap) {
    (void)cfg;
    stub_set_err(err_buf, err_cap, "vaapi unavailable on non-Linux host");
    return NULL;
}

int32_t pulse_vaapi_entrypoint(const PulseVAAPIEncoder *enc) {
    (void)enc;
    return 0;
}

int pulse_vaapi_encode_dmabuf(
    PulseVAAPIEncoder *enc,
    const PulseVADRMPRIMESurfaceDescriptor *desc,
    uint64_t pts_us,
    int force_idr,
    PulseVAAPIEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    (void)enc;
    (void)desc;
    (void)pts_us;
    (void)force_idr;
    if (out) memset(out, 0, sizeof(*out));
    stub_set_err(err_buf, err_cap, "vaapi unavailable on non-Linux host");
    return -1;
}

int pulse_vaapi_encode_nv12(
    PulseVAAPIEncoder *enc,
    const uint8_t *y_plane,
    uint32_t y_stride,
    const uint8_t *uv_plane,
    uint32_t uv_stride,
    uint64_t pts_us,
    int force_idr,
    PulseVAAPIEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    (void)enc;
    (void)y_plane;
    (void)y_stride;
    (void)uv_plane;
    (void)uv_stride;
    (void)pts_us;
    (void)force_idr;
    if (out) memset(out, 0, sizeof(*out));
    stub_set_err(err_buf, err_cap, "vaapi unavailable on non-Linux host");
    return -1;
}

int pulse_vaapi_update_rate(
    PulseVAAPIEncoder *enc,
    uint32_t bitrate_bps,
    char *err_buf,
    size_t err_cap
) {
    (void)enc;
    (void)bitrate_bps;
    stub_set_err(err_buf, err_cap, "vaapi unavailable on non-Linux host");
    return -1;
}

void pulse_vaapi_destroy(PulseVAAPIEncoder *enc) {
    (void)enc;
}

int pulse_pw_probe(char *err_buf, size_t err_cap) {
    stub_set_err(err_buf, err_cap, "pipewire unavailable on non-Linux host");
    return 0;
}

PulsePipeWireStream *pulse_pw_create(
    int pipewire_fd,
    uint32_t node_id,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint32_t drm_fourcc,
    uint64_t drm_modifier,
    char *err_buf,
    size_t err_cap
) {
    (void)pipewire_fd;
    (void)node_id;
    (void)width;
    (void)height;
    (void)fps;
    (void)drm_fourcc;
    (void)drm_modifier;
    stub_set_err(err_buf, err_cap, "pipewire unavailable on non-Linux host");
    return NULL;
}

int pulse_pw_dequeue_frame(
    PulsePipeWireStream *stream,
    int timeout_ms,
    PulsePWFrame *out_frame,
    char *err_buf,
    size_t err_cap
) {
    (void)stream;
    (void)timeout_ms;
    if (out_frame) memset(out_frame, 0, sizeof(*out_frame));
    stub_set_err(err_buf, err_cap, "pipewire unavailable on non-Linux host");
    return -1;
}

void pulse_pw_release_frame(PulsePipeWireStream *stream, void *pw_buffer_handle) {
    (void)stream;
    (void)pw_buffer_handle;
}

void pulse_pw_destroy(PulsePipeWireStream *stream) {
    (void)stream;
}
