#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "clipboard_darwin.h"
#include "cursor_darwin.h"
#include "demo_capture.h"
#include "input_darwin.h"
#include "metal_prep_darwin.h"
#include "opus_darwin.h"
#include "sck_capture_darwin.h"
#include "vt_encoder_darwin.h"

int32_t metal_prep_available(void) { return 0; }
const char *metal_prep_device_name(void) { return ""; }

MetalDemoPoolHandle *metal_demo_pool_create(int32_t width, int32_t height, int32_t fmt_mode) {
    (void)width; (void)height; (void)fmt_mode;
    return NULL;
}
void metal_demo_pool_destroy(MetalDemoPoolHandle *pool) { (void)pool; }
void *metal_demo_pool_next_frame(MetalDemoPoolHandle *pool, uint64_t frame_idx, uint64_t wall_unix_us, uint32_t *out_gen_us, uint32_t *out_gpu_us) {
    (void)pool; (void)frame_idx; (void)wall_unix_us;
    if (out_gen_us) *out_gen_us = 0;
    if (out_gpu_us) *out_gpu_us = 0;
    return NULL;
}
MetalScalerHandle *metal_scaler_create(int32_t dst_width, int32_t dst_height, int32_t dst_fmt_mode) {
    (void)dst_width; (void)dst_height; (void)dst_fmt_mode;
    return NULL;
}
void metal_scaler_destroy(MetalScalerHandle *scaler) { (void)scaler; }
void *metal_scaler_convert(MetalScalerHandle *scaler, void *src_cv_pixel_buffer, uint32_t *out_us) {
    (void)scaler; (void)src_cv_pixel_buffer;
    if (out_us) *out_us = 0;
    return NULL;
}
int32_t metal_inspect_demo_frame(void *cv_pixel_buffer, uint8_t out_barcode[10], int32_t *out_chroma_delta) {
    (void)cv_pixel_buffer;
    if (out_barcode) memset(out_barcode, 0, 10);
    if (out_chroma_delta) *out_chroma_delta = 0;
    return -1;
}
uint32_t metal_pixel_buffer_format(void *cv_pixel_buffer) {
    (void)cv_pixel_buffer;
    return 0;
}

VTEncoderHandle *vt_encoder_create(int32_t width, int32_t height, int32_t fps, int32_t codec_type, int32_t chroma_mode, int32_t bitrate_kbps, int32_t max_bitrate_kbps, int32_t low_latency, int32_t *out_status) {
    (void)width; (void)height; (void)fps; (void)codec_type; (void)chroma_mode; (void)bitrate_kbps; (void)max_bitrate_kbps; (void)low_latency;
    if (out_status) *out_status = -1;
    return NULL;
}
void vt_encoder_destroy(VTEncoderHandle *enc) { (void)enc; }
int32_t vt_encoder_using_hardware(VTEncoderHandle *enc) { (void)enc; return 0; }
int32_t vt_encoder_codec_type(VTEncoderHandle *enc) { (void)enc; return VT_CODEC_H264; }
int32_t vt_encoder_chroma_mode(VTEncoderHandle *enc) { (void)enc; return VT_CHROMA_420; }
int32_t vt_encoder_max_delay_status(VTEncoderHandle *enc) { (void)enc; return -1; }
int32_t vt_encoder_copy_id(VTEncoderHandle *enc, char *out_buf, int32_t out_cap) {
    (void)enc;
    if (out_buf && out_cap > 0) out_buf[0] = '\0';
    return 0;
}
const char *vt_encoder_id(VTEncoderHandle *enc) { (void)enc; return ""; }
void vt_probe_chroma444(int32_t codec_type, VTChroma444ProbeResult *out) {
    (void)codec_type;
    if (out) {
        memset(out, 0, sizeof(*out));
        out->create_status = -1;
        out->sps_profile_idc = -1;
        out->sps_chroma_idc = -1;
    }
}
void vt_probe_chroma444_fmt(int32_t codec_type, uint32_t pixel_format, VTChroma444ProbeResult *out) {
    (void)pixel_format;
    vt_probe_chroma444(codec_type, out);
}
size_t vt_patch_h264_sps_zero_reorder(const uint8_t *nalu, size_t nalu_len, uint8_t *out_nalu, size_t out_cap) {
    (void)nalu; (void)nalu_len; (void)out_nalu; (void)out_cap;
    return 0;
}
int32_t vt_h264_sps_zero_reorder_info(const uint8_t *annexb, size_t annexb_len, int32_t *out_has_restriction, int32_t *out_max_reorder_frames) {
    (void)annexb; (void)annexb_len;
    if (out_has_restriction) *out_has_restriction = 0;
    if (out_max_reorder_frames) *out_max_reorder_frames = -1;
    return 0;
}
int32_t vt_find_sps_chroma_idc(const uint8_t *annexb, size_t annexb_len, int32_t codec_type, int32_t *out_profile_idc, int32_t *out_chroma_idc) {
    (void)annexb; (void)annexb_len; (void)codec_type;
    if (out_profile_idc) *out_profile_idc = -1;
    if (out_chroma_idc) *out_chroma_idc = -1;
    return 0;
}
int32_t vt_encoder_update_rate(VTEncoderHandle *enc, int32_t bitrate_kbps, int32_t max_bitrate_kbps, float quality) {
    (void)enc; (void)bitrate_kbps; (void)max_bitrate_kbps; (void)quality;
    return -1;
}
int32_t vt_encoder_encode_pixel_buffer(VTEncoderHandle *enc, void *cv_pixel_buffer, uint64_t pts_us, int32_t force_idr, VTEncodedOutput *out) {
    (void)enc; (void)cv_pixel_buffer; (void)pts_us; (void)force_idr;
    if (out) { memset(out, 0, sizeof(*out)); out->status = -1; }
    return -1;
}
int32_t vt_encoder_encode_pb_into(VTEncoderHandle *enc, void *cv_pixel_buffer, uint64_t pts_us, int32_t force_idr, uint8_t *out_buf, int32_t out_cap, int32_t *out_is_keyframe, uint32_t *out_encode_us, int32_t *out_status) {
    (void)enc; (void)cv_pixel_buffer; (void)pts_us; (void)force_idr; (void)out_buf; (void)out_cap;
    if (out_is_keyframe) *out_is_keyframe = 0;
    if (out_encode_us) *out_encode_us = 0;
    if (out_status) *out_status = -1;
    return -1;
}
int32_t vt_encoder_encode_bgra(VTEncoderHandle *enc, const uint8_t *bgra, int32_t stride, uint64_t pts_us, int32_t force_idr, VTEncodedOutput *out) {
    (void)enc; (void)bgra; (void)stride; (void)pts_us; (void)force_idr;
    if (out) { memset(out, 0, sizeof(*out)); out->status = -1; }
    return -1;
}
int32_t vt_encoder_encode_bgra_into(VTEncoderHandle *enc, const uint8_t *bgra, int32_t stride, uint64_t pts_us, int32_t force_idr, uint8_t *out_buf, int32_t out_cap, int32_t *out_is_keyframe, uint32_t *out_encode_us, int32_t *out_status) {
    (void)enc; (void)bgra; (void)stride; (void)pts_us; (void)force_idr; (void)out_buf; (void)out_cap;
    if (out_is_keyframe) *out_is_keyframe = 0;
    if (out_encode_us) *out_encode_us = 0;
    if (out_status) *out_status = -1;
    return -1;
}
void vt_pixel_buffer_retain(void *cv_pixel_buffer) { (void)cv_pixel_buffer; }
void vt_pixel_buffer_release(void *cv_pixel_buffer) { (void)cv_pixel_buffer; }
uint64_t vt_pixel_buffer_copy_device_name(char *out_buf, int32_t out_cap) {
    if (out_buf && out_cap > 0) out_buf[0] = '\0';
    return 0;
}

VTDemoPoolHandle *vt_demo_pool_create(int32_t width, int32_t height) { (void)width; (void)height; return NULL; }
VTDemoPoolHandle *vt_demo_pool_create_fmt(int32_t width, int32_t height, int32_t is_nv12) { (void)width; (void)height; (void)is_nv12; return NULL; }
void vt_demo_pool_destroy(VTDemoPoolHandle *pool) { (void)pool; }
void *vt_demo_pool_next_frame(VTDemoPoolHandle *pool, uint64_t frame_idx, uint64_t wall_unix_us, uint32_t *out_gen_us) {
    (void)pool; (void)frame_idx; (void)wall_unix_us;
    if (out_gen_us) *out_gen_us = 0;
    return NULL;
}
void *vt_demo_bgra_frame_create(int32_t width, int32_t height, uint64_t frame_idx) {
    (void)width; (void)height; (void)frame_idx;
    return NULL;
}

void sck_main_display_pixel_size(int32_t *out_w, int32_t *out_h) {
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
}
SCKCaptureHandle *sck_capture_create(int32_t width, int32_t height, int32_t fps, int32_t chroma_mode, char *err_buf, size_t err_buf_len) {
    (void)width; (void)height; (void)fps; (void)chroma_mode;
    if (err_buf && err_buf_len > 0) strncpy(err_buf, "unsupported on linux", err_buf_len - 1);
    return NULL;
}
SCKCaptureHandle *sck_capture_create_ex(int32_t width, int32_t height, int32_t fps, int32_t chroma_mode, int32_t capture_audio, char *err_buf, size_t err_buf_len) {
    (void)capture_audio;
    return sck_capture_create(width, height, fps, chroma_mode, err_buf, err_buf_len);
}
SCKCaptureHandle *sck_capture_create_with_options(int32_t width, int32_t height, int32_t fps, int32_t chroma_mode, int32_t capture_audio, int32_t hide_remote_cursor, char *err_buf, size_t err_buf_len) {
    (void)hide_remote_cursor;
    return sck_capture_create_ex(width, height, fps, chroma_mode, capture_audio, err_buf, err_buf_len);
}
int32_t sck_capture_start(SCKCaptureHandle *cap, char *err_buf, size_t err_buf_len) {
    (void)cap;
    if (err_buf && err_buf_len > 0) strncpy(err_buf, "unsupported on linux", err_buf_len - 1);
    return -1;
}
void sck_capture_stop(SCKCaptureHandle *cap) { (void)cap; }
void sck_capture_destroy(SCKCaptureHandle *cap) { (void)cap; }
int32_t sck_capture_width(SCKCaptureHandle *cap) { (void)cap; return 0; }
int32_t sck_capture_height(SCKCaptureHandle *cap) { (void)cap; return 0; }
int32_t sck_capture_audio_enabled(SCKCaptureHandle *cap) { (void)cap; return 0; }
int32_t sck_capture_shows_cursor(SCKCaptureHandle *cap) { (void)cap; return 1; }
int32_t sck_capture_wait_frame(SCKCaptureHandle *cap, int32_t timeout_ms, SCKCapturedFrame *out) {
    (void)cap; (void)timeout_ms;
    if (out) memset(out, 0, sizeof(*out));
    return -1;
}
int32_t sck_capture_wait_audio(SCKCaptureHandle *cap, int32_t timeout_ms, uint8_t *out_pcm, int32_t out_cap, uint64_t *out_ts_us) {
    (void)cap; (void)timeout_ms; (void)out_pcm; (void)out_cap;
    if (out_ts_us) *out_ts_us = 0;
    return -1;
}
static int16_t stub_float_to_s16(float v) {
    if (isnan(v)) return 0;
    if (v >= 1.0f) return 32767;
    if (v <= -1.0f) return -32768;
    long s = lroundf(v * 32767.0f);
    if (s > 32767) return 32767;
    if (s < -32768) return -32768;
    return (int16_t)s;
}
int32_t sck_convert_float32_to_pcm16_interleaved(const float *left_or_interleaved, const float *right_planar, int32_t num_frames, int32_t src_channels, int32_t non_interleaved, int16_t *out_stereo_pcm16) {
    if (!left_or_interleaved || !out_stereo_pcm16 || num_frames <= 0 || src_channels <= 0) return 0;
    if (src_channels == 1) {
        for (int32_t i = 0; i < num_frames; i++) {
            int16_t s = stub_float_to_s16(left_or_interleaved[i]);
            out_stereo_pcm16[i * 2] = s;
            out_stereo_pcm16[i * 2 + 1] = s;
        }
        return num_frames;
    }
    if (non_interleaved) {
        const float *rptr = right_planar ? right_planar : left_or_interleaved;
        for (int32_t i = 0; i < num_frames; i++) {
            out_stereo_pcm16[i * 2] = stub_float_to_s16(left_or_interleaved[i]);
            out_stereo_pcm16[i * 2 + 1] = stub_float_to_s16(rptr[i]);
        }
        return num_frames;
    }
    for (int32_t i = 0; i < num_frames; i++) {
        out_stereo_pcm16[i * 2] = stub_float_to_s16(left_or_interleaved[i * src_channels]);
        out_stereo_pcm16[i * 2 + 1] = stub_float_to_s16(left_or_interleaved[i * src_channels + 1]);
    }
    return num_frames;
}

int32_t sck_preflight_screen_capture(void) { return 0; }
int32_t cg_preflight_accessibility(void) { return 0; }
CGInputHandle *cg_input_create(void) { return NULL; }
void cg_input_destroy(CGInputHandle *inp) { (void)inp; }
void cg_input_move(CGInputHandle *inp, double nx, double ny) { (void)inp; (void)nx; (void)ny; }
void cg_input_button(CGInputHandle *inp, uint8_t button, int32_t down, double nx, double ny) { (void)inp; (void)button; (void)down; (void)nx; (void)ny; }
void cg_input_wheel(CGInputHandle *inp, int32_t dx, int32_t dy) { (void)inp; (void)dx; (void)dy; }
void cg_input_wheel_pixels(CGInputHandle *inp, int32_t has_pos, double nx, double ny, double dx, double dy) { (void)inp; (void)has_pos; (void)nx; (void)ny; (void)dx; (void)dy; }
void cg_input_key(CGInputHandle *inp, uint32_t keysym, int32_t down) { (void)inp; (void)keysym; (void)down; }
void cg_input_paste(CGInputHandle *inp, const char *utf8_text) { (void)inp; (void)utf8_text; }
void cg_input_release_all(CGInputHandle *inp) { (void)inp; }

int32_t pulse_darwin_capture_cursor(uint8_t *out_rgba, int32_t max_rgba, PulseDarwinCursor *out) {
    (void)out_rgba; (void)max_rgba;
    if (out) memset(out, 0, sizeof(*out));
    return 0;
}
int32_t pulse_darwin_test_render_synthetic_cursor(int32_t src_w, int32_t src_h, double pt_w, double pt_h, double hot_x, double hot_y, uint8_t premul_r, uint8_t premul_g, uint8_t premul_b, uint8_t alpha, uint8_t *out_rgba, int32_t max_rgba, PulseDarwinCursor *out) {
    (void)src_w; (void)src_h; (void)pt_w; (void)pt_h; (void)hot_x; (void)hot_y;
    (void)premul_r; (void)premul_g; (void)premul_b; (void)alpha; (void)out_rgba; (void)max_rgba;
    if (out) memset(out, 0, sizeof(*out));
    return -1;
}

int64_t pulse_darwin_pasteboard_change_count(void) { return 0; }
int32_t pulse_darwin_pasteboard_read_string(char **out_utf8, int32_t max_bytes) {
    (void)max_bytes;
    if (out_utf8) *out_utf8 = NULL;
    return 0;
}
int32_t pulse_darwin_pasteboard_read_into(char *out_buf, int32_t max_bytes) {
    if (out_buf && max_bytes > 0) out_buf[0] = '\0';
    return 0;
}
void pulse_darwin_pasteboard_free_string(char *utf8) { (void)utf8; }
int32_t pulse_darwin_pasteboard_write_string(const char *utf8, int32_t len) {
    (void)utf8; (void)len;
    return -1;
}

int32_t rhage_darwin_opus_available(void) { return 0; }
RhageOpusHandle *rhage_darwin_opus_open(int32_t sample_rate, int32_t channels, int32_t bitrate_bps) {
    (void)sample_rate; (void)channels; (void)bitrate_bps;
    return NULL;
}
int32_t rhage_darwin_opus_encode(RhageOpusHandle *h, const uint8_t *pcm16_bytes, int32_t pcm16_len, uint8_t *out, int32_t out_cap) {
    (void)h; (void)pcm16_bytes; (void)pcm16_len; (void)out; (void)out_cap;
    return -1;
}
void rhage_darwin_opus_close(RhageOpusHandle *h) { (void)h; }
