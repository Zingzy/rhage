#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "v8_engine.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef V8_NO_X11
#include <poll.h>
#include <pthread.h>
#include <sys/ipc.h>
#include <sys/shm.h>

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#endif

#include <x264.h>

#define V8_WORK_RECTS      64
#define V8_VBV_BUFFER_KBIT 1600
#define V8_ROI_DIRTY_DELTA (-2.0f)

struct V8Engine {
#ifndef V8_NO_X11
    Display *dpy;
    Window root;
    XImage *ximg;
    XShmSegmentInfo shminfo;
    int shm_attached;

    Damage damage;
    int damage_event_base;
    int has_damage_ext;

    int has_fixes_ext;
    XserverRegion parts_region;
#endif
    int width;
    int height;
    int fps;
    float base_crf;
    float current_crf;
    int base_max_kbps;
    int current_max_kbps;
    int intra_refresh;
    int chroma_444;
    char preset_name[32];

    x264_t *enc;
    x264_param_t param;
    x264_picture_t pic_in;
    int pic_allocated;
    int planes_valid;
    int64_t pts;

    int mb_w;
    int mb_h;
    int mb_count;
    float *quant_offsets;

    uint8_t *out_buf;
    size_t out_cap;

    int dpb_size;
    int pending_ltr_fallback;
    int recovery_in_progress;
    uint64_t frames_encoded;
    uint64_t idr_frames;
    uint64_t intra_refresh_waves;
    uint64_t ltr_recoveries;
    uint64_t ltr_invalidated_refs;
    uint64_t ltr_fallbacks;
    int max_frame_bytes;
    int max_p_frame_bytes;
    int last_recovery_bytes;
    uint32_t last_acked_frame_id;
};

static inline int64_t v8_now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000);
}

static inline int64_t rect_area(V8Rect r) {
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return 0;
    return (int64_t)(r.x1 - r.x0) * (int64_t)(r.y1 - r.y0);
}

static float rects_dirty_pct(const V8Rect *rects, int n, int width, int height) {
    if (!rects || n <= 0 || width <= 0 || height <= 0) return 0.0f;
    int64_t area = 0;
    for (int i = 0; i < n; i++) {
        area += rect_area(rects[i]);
    }
    int64_t total = (int64_t)width * (int64_t)height;
    float pct = (float)area * 100.0f / (float)total;
    if (pct > 100.0f) pct = 100.0f;
    if (pct < 0.0f) pct = 0.0f;
    return pct;
}

static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

// Auto-vectorized (-O3) full-range BT.601 JPEG BGRX -> J444 planar converter.
// Matches VUI i_colorprim=1, i_transfer=13, i_colmatrix=6, b_fullrange=1:
//   Y = (77*R + 150*G + 29*B + 128) >> 8
//   U = ((-43*R - 85*G + 128*B + 128) >> 8) + 128
//   V = ((128*R - 107*G - 21*B + 128) >> 8) + 128
static void convert_bgrx_rect_to_j444(
    const uint8_t * restrict src_base,
    size_t src_stride,
    int src_x_off,
    int src_y_off,
    uint8_t * restrict y_plane,
    size_t y_stride,
    uint8_t * restrict u_plane,
    size_t u_stride,
    uint8_t * restrict v_plane,
    size_t v_stride,
    V8Rect r,
    int track_diff,
    V8Rect *ch_bounds,
    int64_t *ch_rows
) {
    const int span_w = r.x1 - r.x0;
    const size_t src_x_bytes = (size_t)src_x_off * 4;
    uint8_t prev_y[4096];
    const int can_scan_x = track_diff && span_w > 0 && span_w <= 4096;

    for (int y = r.y0; y < r.y1; y++) {
        const uint8_t * restrict src =
            src_base + (size_t)(src_y_off + (y - r.y0)) * src_stride + src_x_bytes;
        uint8_t * restrict dy = y_plane + (size_t)y * y_stride + (size_t)r.x0;
        uint8_t * restrict du = u_plane + (size_t)y * u_stride + (size_t)r.x0;
        uint8_t * restrict dv = v_plane + (size_t)y * v_stride + (size_t)r.x0;

        if (can_scan_x) {
            memcpy(prev_y, dy, (size_t)span_w);
        }

        uint8_t row_or = 0;
        for (int x = 0; x < span_w; x++) {
            const int b = (int)src[(size_t)x * 4 + 0];
            const int g = (int)src[(size_t)x * 4 + 1];
            const int r_c = (int)src[(size_t)x * 4 + 2];

            const uint8_t ny = clamp_u8((77 * r_c + 150 * g + 29 * b + 128) >> 8);
            const uint8_t nu = clamp_u8((-43 * r_c - 85 * g + 128 * b + 32896) >> 8);
            const uint8_t nv = clamp_u8((128 * r_c - 107 * g - 21 * b + 32896) >> 8);

            if (track_diff) {
                row_or |= (uint8_t)((ny ^ dy[x]) | (nu ^ du[x]) | (nv ^ dv[x]));
            }
            dy[x] = ny;
            du[x] = nu;
            dv[x] = nv;
        }

        if (track_diff && row_or != 0 && ch_bounds) {
            if (ch_rows) (*ch_rows)++;
            if (y < ch_bounds->y0) ch_bounds->y0 = y;
            if (y + 1 > ch_bounds->y1) ch_bounds->y1 = y + 1;
            int lx = 0;
            int rx = span_w - 1;
            if (can_scan_x) {
                while (lx < span_w && prev_y[lx] == dy[lx]) lx++;
                if (lx < span_w) {
                    while (rx > lx && prev_y[rx] == dy[rx]) rx--;
                } else {
                    lx = 0;
                    rx = span_w - 1;
                }
            }
            if (r.x0 + lx < ch_bounds->x0) ch_bounds->x0 = r.x0 + lx;
            if (r.x0 + rx + 1 > ch_bounds->x1) ch_bounds->x1 = r.x0 + rx + 1;
        }
    }
}

// Auto-vectorized (-O3) full-range BT.601 JPEG BGRX -> J420 (I420) planar converter
// for Safari / Firefox / non-4:4:4 WebCodecs fallback negotiation.
// Expects r.x0, r.y0, r.x1, r.y1 to be even-aligned within frame bounds.
static void convert_bgrx_rect_to_j420(
    const uint8_t * restrict src_base,
    size_t src_stride,
    int src_x_off,
    int src_y_off,
    uint8_t * restrict y_plane,
    size_t y_stride,
    uint8_t * restrict u_plane,
    size_t u_stride,
    uint8_t * restrict v_plane,
    size_t v_stride,
    V8Rect r,
    int track_diff,
    V8Rect *ch_bounds,
    int64_t *ch_rows
) {
    const int span_w = r.x1 - r.x0;
    if (span_w < 2 || r.y1 - r.y0 < 2) return;
    const size_t src_x_bytes = (size_t)src_x_off * 4;
    uint8_t prev_y0[4096];
    uint8_t prev_y1[4096];
    const int can_scan_x = track_diff && span_w > 0 && span_w <= 4096;

    for (int y = r.y0; y + 1 < r.y1; y += 2) {
        const uint8_t * restrict src0 =
            src_base + (size_t)(src_y_off + (y - r.y0)) * src_stride + src_x_bytes;
        const uint8_t * restrict src1 =
            src_base + (size_t)(src_y_off + (y + 1 - r.y0)) * src_stride + src_x_bytes;
        uint8_t * restrict dy0 = y_plane + (size_t)y * y_stride + (size_t)r.x0;
        uint8_t * restrict dy1 = y_plane + (size_t)(y + 1) * y_stride + (size_t)r.x0;
        uint8_t * restrict du = u_plane + (size_t)(y >> 1) * u_stride + (size_t)(r.x0 >> 1);
        uint8_t * restrict dv = v_plane + (size_t)(y >> 1) * v_stride + (size_t)(r.x0 >> 1);

        if (can_scan_x) {
            memcpy(prev_y0, dy0, (size_t)span_w);
            memcpy(prev_y1, dy1, (size_t)span_w);
        }

        uint8_t row0_or = 0;
        uint8_t row1_or = 0;
        for (int x = 0; x + 1 < span_w; x += 2) {
            const size_t off0 = (size_t)x * 4;
            const size_t off1 = (size_t)(x + 1) * 4;

            const int b00 = (int)src0[off0 + 0], g00 = (int)src0[off0 + 1], r00 = (int)src0[off0 + 2];
            const int b01 = (int)src0[off1 + 0], g01 = (int)src0[off1 + 1], r01 = (int)src0[off1 + 2];
            const int b10 = (int)src1[off0 + 0], g10 = (int)src1[off0 + 1], r10 = (int)src1[off0 + 2];
            const int b11 = (int)src1[off1 + 0], g11 = (int)src1[off1 + 1], r11 = (int)src1[off1 + 2];

            const uint8_t ny00 = clamp_u8((77 * r00 + 150 * g00 + 29 * b00 + 128) >> 8);
            const uint8_t ny01 = clamp_u8((77 * r01 + 150 * g01 + 29 * b01 + 128) >> 8);
            const uint8_t ny10 = clamp_u8((77 * r10 + 150 * g10 + 29 * b10 + 128) >> 8);
            const uint8_t ny11 = clamp_u8((77 * r11 + 150 * g11 + 29 * b11 + 128) >> 8);

            const int r_avg = (r00 + r01 + r10 + r11 + 2) >> 2;
            const int g_avg = (g00 + g01 + g10 + g11 + 2) >> 2;
            const int b_avg = (b00 + b01 + b10 + b11 + 2) >> 2;
            const uint8_t nu = clamp_u8((-43 * r_avg - 85 * g_avg + 128 * b_avg + 32896) >> 8);
            const uint8_t nv = clamp_u8((128 * r_avg - 107 * g_avg - 21 * b_avg + 32896) >> 8);

            const int cx = x >> 1;
            if (track_diff) {
                const uint8_t cdiff = (uint8_t)((nu ^ du[cx]) | (nv ^ dv[cx]));
                row0_or |= (uint8_t)((ny00 ^ dy0[x]) | (ny01 ^ dy0[x + 1]) | cdiff);
                row1_or |= (uint8_t)((ny10 ^ dy1[x]) | (ny11 ^ dy1[x + 1]) | cdiff);
            }

            dy0[x] = ny00;
            dy0[x + 1] = ny01;
            dy1[x] = ny10;
            dy1[x + 1] = ny11;
            du[cx] = nu;
            dv[cx] = nv;
        }

        if (track_diff && (row0_or != 0 || row1_or != 0) && ch_bounds) {
            if (row0_or != 0) {
                if (ch_rows) (*ch_rows)++;
                if (y < ch_bounds->y0) ch_bounds->y0 = y;
                if (y + 1 > ch_bounds->y1) ch_bounds->y1 = y + 1;
            }
            if (row1_or != 0) {
                if (ch_rows) (*ch_rows)++;
                if (y + 1 < ch_bounds->y0) ch_bounds->y0 = y + 1;
                if (y + 2 > ch_bounds->y1) ch_bounds->y1 = y + 2;
            }
            int lx = 0;
            int rx = span_w - 1;
            if (can_scan_x) {
                while (lx < span_w && prev_y0[lx] == dy0[lx] && prev_y1[lx] == dy1[lx]) lx++;
                if (lx < span_w) {
                    while (rx > lx && prev_y0[rx] == dy0[rx] && prev_y1[rx] == dy1[rx]) rx--;
                } else {
                    lx = 0;
                    rx = span_w - 1;
                }
            }
            if (r.x0 + lx < ch_bounds->x0) ch_bounds->x0 = r.x0 + lx;
            if (r.x0 + rx + 1 > ch_bounds->x1) ch_bounds->x1 = r.x0 + rx + 1;
        }
    }
}

static int apply_pulse_fast_preset(x264_param_t *param) {
    if (x264_param_default_preset(param, "ultrafast", "zerolatency") < 0) {
        return -1;
    }
    param->b_cabac = 1;
    param->b_deblocking_filter = 1;
    param->analyse.i_subpel_refine = 1;
    param->analyse.i_me_method = X264_ME_DIA;
    param->analyse.i_me_range = 32;
    param->analyse.b_transform_8x8 = 1;
    param->rc.i_aq_mode = X264_AQ_VARIANCE;
    return 0;
}

static int v8_compute_level42_dpb(int width, int height) {
    int mb_w = (width + 15) / 16;
    int mb_h = (height + 15) / 16;
    int frame_mbs = mb_w * mb_h;
    if (frame_mbs <= 0) return 1;
    int dpb = 34816 / frame_mbs;
    if (dpb < 1) dpb = 1;
    if (dpb > 16) dpb = 16;
    return dpb;
}

static int v8_build_x264_param(
    int width,
    int height,
    int fps,
    const char *preset,
    float crf,
    int max_kbps,
    int b_intra_refresh,
    int chroma_444,
    x264_param_t *param,
    char *resolved_preset,
    size_t resolved_cap
) {
    if (preset == NULL || !preset[0] || strcmp(preset, "pulse-fast") == 0) {
        if (apply_pulse_fast_preset(param) < 0) {
            return -1;
        }
        if (resolved_preset && resolved_cap > 0) {
            snprintf(resolved_preset, resolved_cap, "%s", "pulse-fast");
        }
    } else if (x264_param_default_preset(param, preset, "zerolatency") == 0) {
        if (resolved_preset && resolved_cap > 0) {
            snprintf(resolved_preset, resolved_cap, "%s", preset);
        }
    } else {
        if (apply_pulse_fast_preset(param) < 0) {
            return -1;
        }
        if (resolved_preset && resolved_cap > 0) {
            snprintf(resolved_preset, resolved_cap, "%s", "pulse-fast");
        }
    }

    param->i_csp = chroma_444 ? X264_CSP_I444 : X264_CSP_I420;
    param->i_width = width;
    param->i_height = height;
    param->i_fps_num = (uint32_t)fps;
    param->i_fps_den = 1;
    param->i_threads = 4;
    param->b_sliced_threads = 1;
    param->i_bframe = 0;
    param->rc.i_lookahead = 0;
    param->i_sync_lookahead = 0;

    param->b_repeat_headers = 1;
    param->b_annexb = 1;
    param->i_scenecut_threshold = 0;
    param->i_level_idc = 42;
    param->i_log_level = X264_LOG_NONE;

    param->b_intra_refresh = b_intra_refresh ? 1 : 0;
    param->i_frame_reference = 1;
    if (param->b_intra_refresh) {
        param->i_keyint_max = 60;
    } else {
        param->i_keyint_max = X264_KEYINT_MAX_INFINITE;
        param->i_dpb_size = v8_compute_level42_dpb(width, height);
    }

    param->rc.i_rc_method = X264_RC_CRF;
    param->rc.f_rf_constant = crf;
    param->rc.i_vbv_max_bitrate = max_kbps;
    param->rc.i_vbv_buffer_size = V8_VBV_BUFFER_KBIT;

    param->vui.i_colorprim = 1;
    param->vui.i_transfer = 13;
    param->vui.i_colmatrix = 6;
    param->vui.b_fullrange = 1;

    if (x264_param_apply_profile(param, chroma_444 ? "high444" : "high") < 0) {
        return -1;
    }
    return 0;
}

static int v8_init_x264_encoder(
    V8Engine *eng,
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps,
    int b_intra_refresh
) {
    width &= ~1;
    height &= ~1;
    if (width <= 0 || height <= 0) {
        return -1;
    }

    eng->width = width;
    eng->height = height;
    eng->fps = fps > 0 ? fps : 60;
    eng->base_crf = base_crf > 0.0f ? base_crf : 18.0f;
    eng->current_crf = eng->base_crf;
    eng->base_max_kbps = max_kbps > 0 ? max_kbps : 8000;
    eng->current_max_kbps = eng->base_max_kbps;
    eng->intra_refresh = b_intra_refresh ? 1 : 0;
    eng->chroma_444 = 1;

    if (v8_build_x264_param(
            width,
            height,
            eng->fps,
            preset,
            eng->base_crf,
            eng->base_max_kbps,
            eng->intra_refresh,
            eng->chroma_444,
            &eng->param,
            eng->preset_name,
            sizeof(eng->preset_name)) < 0) {
        return -1;
    }
    eng->dpb_size = eng->intra_refresh ? 1 : eng->param.i_dpb_size;

    eng->enc = x264_encoder_open(&eng->param);
    if (!eng->enc) {
        return -1;
    }
    if (x264_picture_alloc(&eng->pic_in, eng->chroma_444 ? X264_CSP_I444 : X264_CSP_I420, width, height) < 0) {
        return -1;
    }
    eng->pic_allocated = 1;
    eng->pic_in.prop.quant_offsets = NULL;
    eng->pic_in.prop.quant_offsets_free = NULL;

    eng->mb_w = (width + 15) / 16;
    eng->mb_h = (height + 15) / 16;
    eng->mb_count = eng->mb_w * eng->mb_h;
    eng->quant_offsets = (float *)calloc((size_t)eng->mb_count, sizeof(float));
    if (!eng->quant_offsets) {
        return -1;
    }

    eng->out_cap = 512 * 1024;
    eng->out_buf = (uint8_t *)malloc(eng->out_cap);
    if (!eng->out_buf) {
        return -1;
    }

    return 0;
}

static void populate_roi_quant_offsets(V8Engine *eng, const V8Rect *rects, int nrects) {
    memset(eng->quant_offsets, 0, (size_t)eng->mb_count * sizeof(float));
    for (int i = 0; i < nrects; i++) {
        int mx0 = rects[i].x0 / 16;
        int my0 = rects[i].y0 / 16;
        int mx1 = (rects[i].x1 + 15) / 16;
        int my1 = (rects[i].y1 + 15) / 16;
        if (mx0 < 0) mx0 = 0;
        if (my0 < 0) my0 = 0;
        if (mx1 > eng->mb_w) mx1 = eng->mb_w;
        if (my1 > eng->mb_h) my1 = eng->mb_h;
        for (int my = my0; my < my1; my++) {
            float *row = eng->quant_offsets + (size_t)my * (size_t)eng->mb_w;
            for (int mx = mx0; mx < mx1; mx++) {
                row[mx] = V8_ROI_DIRTY_DELTA;
            }
        }
    }
}

static int v8_encode_prepared(
    V8Engine *eng,
    const V8Rect *clamped,
    int nc,
    int do_full,
    int grab_us,
    int conv_us,
    int force_idr,
    float target_crf,
    int max_kbps,
    int use_roi,
    V8Frame *out
) {
    float want_crf = target_crf > 0.0f ? target_crf : eng->base_crf;
    if (want_crf < 1.0f) want_crf = 1.0f;
    if (want_crf > 51.0f) want_crf = 51.0f;
    int want_max_kbps = max_kbps > 0 ? max_kbps : eng->base_max_kbps;

    if (fabsf(want_crf - eng->current_crf) >= 0.5f || want_max_kbps != eng->current_max_kbps) {
        eng->param.rc.f_rf_constant = want_crf;
        eng->param.rc.i_vbv_max_bitrate = want_max_kbps;
        if (x264_encoder_reconfig(eng->enc, &eng->param) == 0) {
            eng->current_crf = want_crf;
            eng->current_max_kbps = want_max_kbps;
        }
    }

    if (use_roi && !do_full && nc > 0 && eng->quant_offsets != NULL) {
        populate_roi_quant_offsets(eng, clamped, nc);
        eng->pic_in.prop.quant_offsets = eng->quant_offsets;
        eng->pic_in.prop.quant_offsets_free = NULL;
    } else {
        eng->pic_in.prop.quant_offsets = NULL;
        eng->pic_in.prop.quant_offsets_free = NULL;
    }

    if (!force_idr && eng->pending_ltr_fallback) {
        force_idr = 1;
        eng->pending_ltr_fallback = 0;
    }

    eng->pic_in.i_pts = eng->pts++;
    eng->pic_in.i_type = force_idr ? X264_TYPE_IDR : X264_TYPE_AUTO;

    int64_t t_enc0 = v8_now_us();
    x264_nal_t *nals = NULL;
    int i_nal = 0;
    x264_picture_t pic_out;
    int frame_size = x264_encoder_encode(eng->enc, &nals, &i_nal, &eng->pic_in, &pic_out);
    int64_t t_enc1 = v8_now_us();

    if (frame_size <= 0 || i_nal <= 0) {
        return 0;
    }

    if ((size_t)frame_size > eng->out_cap) {
        size_t next_cap = (size_t)frame_size * 2;
        uint8_t *next = (uint8_t *)realloc(eng->out_buf, next_cap);
        if (!next) return -4;
        eng->out_buf = next;
        eng->out_cap = next_cap;
    }

    size_t offset = 0;
    for (int i = 0; i < i_nal; i++) {
        memcpy(eng->out_buf + offset, nals[i].p_payload, (size_t)nals[i].i_payload);
        offset += (size_t)nals[i].i_payload;
    }

    out->data = eng->out_buf;
    out->size = (int)offset;
    out->is_keyframe = (pic_out.b_keyframe != 0 && IS_X264_TYPE_I(pic_out.i_type)) ? 1 : 0;
    out->grab_us = grab_us;
    out->convert_us = conv_us;
    out->encode_us = (int)(t_enc1 - t_enc0);
    out->effective_crf = eng->current_crf;
    out->dirty_pct = (nc > 0) ? rects_dirty_pct(clamped, nc, eng->width, eng->height) : 0.0f;
    out->dirty_rects = nc;

    eng->frames_encoded++;
    if (out->is_keyframe) {
        eng->idr_frames++;
    }
    if (out->size > eng->max_frame_bytes) {
        eng->max_frame_bytes = out->size;
    }
    if (!out->is_keyframe && out->size > eng->max_p_frame_bytes) {
        eng->max_p_frame_bytes = out->size;
    }
    if (eng->recovery_in_progress) {
        eng->last_recovery_bytes = out->size;
        eng->recovery_in_progress = 0;
    }
    return 1;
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
    V8Engine *eng = (V8Engine *)calloc(1, sizeof(V8Engine));
    if (!eng) return NULL;
    if (v8_init_x264_encoder(eng, width, height, fps, preset, base_crf, max_kbps, b_intra_refresh) < 0) {
        v8_engine_destroy(eng);
        return NULL;
    }
    return eng;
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
    if (!eng || !eng->enc || !eng->pic_allocated || !out) return -1;
    memset(out, 0, sizeof(*out));

    const int w = eng->width;
    const int h = eng->height;
    int do_full = (!eng->planes_valid) || (rects == NULL && nrects <= 0 && bgrx != NULL);

    V8Rect clamped[V8_MAX_DIRTY_RECTS];
    int nc = 0;

    if (do_full && bgrx != NULL) {
        clamped[0].x0 = 0;
        clamped[0].y0 = 0;
        clamped[0].x1 = w;
        clamped[0].y1 = h;
        nc = 1;
    } else if (bgrx != NULL && rects != NULL && nrects > 0) {
        for (int i = 0; i < nrects && nc < V8_MAX_DIRTY_RECTS; i++) {
            V8Rect r = rects[i];
            if (r.x0 < 0) r.x0 = 0;
            if (r.y0 < 0) r.y0 = 0;
            if (r.x1 > w) r.x1 = w;
            if (r.y1 > h) r.y1 = h;
            if (!eng->chroma_444) {
                r.x0 &= ~1;
                r.y0 &= ~1;
                r.x1 = (r.x1 + 1) & ~1;
                r.y1 = (r.y1 + 1) & ~1;
                if (r.x1 > w) r.x1 = w;
                if (r.y1 > h) r.y1 = h;
            }
            if (r.x0 >= r.x1 || r.y0 >= r.y1) continue;
            clamped[nc++] = r;
        }
    }

    int conv_us = 0;
    const int had_planes = eng->planes_valid;
    V8Rect ch_bounds = {w, h, 0, 0};
    int64_t ch_rows = 0;
    if (nc > 0 && bgrx != NULL) {
        if (bgrx_stride < (size_t)w * 4) return -2;
        uint8_t *y_plane = eng->pic_in.img.plane[0];
        uint8_t *u_plane = eng->pic_in.img.plane[1];
        uint8_t *v_plane = eng->pic_in.img.plane[2];
        const size_t y_stride = (size_t)eng->pic_in.img.i_stride[0];
        const size_t u_stride = (size_t)eng->pic_in.img.i_stride[1];
        const size_t v_stride = (size_t)eng->pic_in.img.i_stride[2];

        int64_t t0 = v8_now_us();
        if (eng->chroma_444) {
            for (int i = 0; i < nc; i++) {
                V8Rect r = clamped[i];
                convert_bgrx_rect_to_j444(
                    bgrx,
                    bgrx_stride,
                    r.x0,
                    r.y0,
                    y_plane, y_stride,
                    u_plane, u_stride,
                    v_plane, v_stride,
                    r,
                    had_planes,
                    &ch_bounds,
                    &ch_rows
                );
            }
        } else {
            for (int i = 0; i < nc; i++) {
                V8Rect r = clamped[i];
                convert_bgrx_rect_to_j420(
                    bgrx,
                    bgrx_stride,
                    r.x0,
                    r.y0,
                    y_plane, y_stride,
                    u_plane, u_stride,
                    v_plane, v_stride,
                    r,
                    had_planes,
                    &ch_bounds,
                    &ch_rows
                );
            }
        }
        conv_us = (int)(v8_now_us() - t0);
        eng->planes_valid = 1;
    }

    int rc = v8_encode_prepared(
        eng,
        clamped,
        nc,
        do_full,
        0,
        conv_us,
        force_idr,
        target_crf,
        max_kbps,
        use_roi,
        out
    );
    if (rc > 0 && had_planes && nc > 0 && bgrx != NULL) {
        out->has_changed_rect = 1;
        if (ch_bounds.x0 < ch_bounds.x1 && ch_bounds.y0 < ch_bounds.y1) {
            out->changed_rect = ch_bounds;
            out->changed_pct = rects_dirty_pct(&ch_bounds, 1, w, h);
        } else {
            out->changed_rect.x0 = 0;
            out->changed_rect.y0 = 0;
            out->changed_rect.x1 = 0;
            out->changed_rect.y1 = 0;
            out->changed_pct = 0.0f;
        }
    }
    return rc;
}

#ifndef V8_NO_X11

static inline V8Rect rect_union(V8Rect a, V8Rect b) {
    V8Rect u;
    u.x0 = (a.x0 < b.x0) ? a.x0 : b.x0;
    u.y0 = (a.y0 < b.y0) ? a.y0 : b.y0;
    u.x1 = (a.x1 > b.x1) ? a.x1 : b.x1;
    u.y1 = (a.y1 > b.y1) ? a.y1 : b.y1;
    return u;
}

static inline int rects_near(V8Rect a, V8Rect b, int gap) {
    return (a.x0 - gap <= b.x1) &&
           (b.x0 - gap <= a.x1) &&
           (a.y0 - gap <= b.y1) &&
           (b.y0 - gap <= a.y1);
}

static pthread_mutex_t g_shm_attach_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_shm_attach_err = 0;

static int x11_err_handler(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    (void)ev;
    return 0;
}

static int x11_shm_err_handler(Display *dpy, XErrorEvent *ev) {
    (void)dpy;
    (void)ev;
    g_shm_attach_err = 1;
    return 0;
}

static int collapse_proximity(V8Rect *work, int nw, int gap) {
    int changed = 1;
    while (changed && nw > 1) {
        changed = 0;
        for (int i = 0; i < nw; i++) {
            for (int j = i + 1; j < nw; j++) {
                if (rects_near(work[i], work[j], gap)) {
                    work[i] = rect_union(work[i], work[j]);
                    work[j] = work[nw - 1];
                    nw--;
                    changed = 1;
                    j--;
                }
            }
        }
    }
    return nw;
}

static int merge_min_bloat_pair(V8Rect *work, int nw) {
    if (nw <= 1) return nw;
    int best_i = 0;
    int best_j = 1;
    int64_t best_bloat = LLONG_MAX;
    for (int i = 0; i < nw; i++) {
        int64_t ai = rect_area(work[i]);
        for (int j = i + 1; j < nw; j++) {
            V8Rect u = rect_union(work[i], work[j]);
            int64_t bloat = rect_area(u) - ai - rect_area(work[j]);
            if (bloat < best_bloat) {
                best_bloat = bloat;
                best_i = i;
                best_j = j;
            }
        }
    }
    work[best_i] = rect_union(work[best_i], work[best_j]);
    work[best_j] = work[nw - 1];
    return nw - 1;
}

static void sort_rects(V8Rect *rects, int n) {
    for (int i = 1; i < n; i++) {
        V8Rect key = rects[i];
        int j = i - 1;
        while (j >= 0 && (rects[j].y0 > key.y0 || (rects[j].y0 == key.y0 && rects[j].x0 > key.x0))) {
            rects[j + 1] = rects[j];
            j--;
        }
        rects[j + 1] = key;
    }
}

static int merge_xrectangles(
    const XRectangle *raw,
    int nraw,
    int width,
    int height,
    int gap,
    V8Rect *out_rects,
    int max_rects,
    float *out_dirty_pct
) {
    if (max_rects <= 0) return 0;
    if (max_rects > V8_MAX_DIRTY_RECTS) {
        max_rects = V8_MAX_DIRTY_RECTS;
    }

    V8Rect work[V8_WORK_RECTS];
    int nw = 0;

    for (int i = 0; i < nraw; i++) {
        V8Rect r;
        r.x0 = (int)raw[i].x;
        r.y0 = (int)raw[i].y;
        r.x1 = r.x0 + (int)raw[i].width;
        r.y1 = r.y0 + (int)raw[i].height;
        if (r.x0 < 0) r.x0 = 0;
        if (r.y0 < 0) r.y0 = 0;
        if (r.x1 > width) r.x1 = width;
        if (r.y1 > height) r.y1 = height;
        if (r.x0 >= r.x1 || r.y0 >= r.y1) continue;

        int merged = 0;
        for (int k = 0; k < nw; k++) {
            if (rects_near(work[k], r, gap)) {
                work[k] = rect_union(work[k], r);
                merged = 1;
                break;
            }
        }
        if (!merged) {
            if (nw < V8_WORK_RECTS) {
                work[nw++] = r;
            } else {
                int best_k = 0;
                int64_t best_bloat = LLONG_MAX;
                int64_t ar = rect_area(r);
                for (int k = 0; k < nw; k++) {
                    V8Rect u = rect_union(work[k], r);
                    int64_t bloat = rect_area(u) - rect_area(work[k]) - ar;
                    if (bloat < best_bloat) {
                        best_bloat = bloat;
                        best_k = k;
                    }
                }
                work[best_k] = rect_union(work[best_k], r);
            }
        }
        if (nw >= V8_WORK_RECTS - 4) {
            nw = collapse_proximity(work, nw, gap);
        }
    }

    if (nw == 0) {
        out_rects[0].x0 = 0;
        out_rects[0].y0 = 0;
        out_rects[0].x1 = width;
        out_rects[0].y1 = height;
        if (out_dirty_pct) *out_dirty_pct = 100.0f;
        return 1;
    }

    nw = collapse_proximity(work, nw, gap);
    while (nw > max_rects) {
        nw = merge_min_bloat_pair(work, nw);
        nw = collapse_proximity(work, nw, gap);
    }

    sort_rects(work, nw);

    for (int i = 0; i < nw; i++) {
        out_rects[i] = work[i];
    }
    if (out_dirty_pct) {
        *out_dirty_pct = rects_dirty_pct(work, nw, width, height);
    }
    return nw;
}

static void convert_xgetpixel_rect_to_j444(
    XImage *ximg,
    int src_x_off,
    int src_y_off,
    uint8_t *y_plane,
    size_t y_stride,
    uint8_t *u_plane,
    size_t u_stride,
    uint8_t *v_plane,
    size_t v_stride,
    V8Rect r
) {
    for (int y = r.y0; y < r.y1; y++) {
        int sy = src_y_off + (y - r.y0);
        uint8_t *dy = y_plane + (size_t)y * y_stride;
        uint8_t *du = u_plane + (size_t)y * u_stride;
        uint8_t *dv = v_plane + (size_t)y * v_stride;
        for (int x = r.x0; x < r.x1; x++) {
            unsigned long px = XGetPixel(ximg, src_x_off + (x - r.x0), sy);
            int r_c = (int)((px & ximg->red_mask) >> 16);
            int g = (int)((px & ximg->green_mask) >> 8);
            int b = (int)(px & ximg->blue_mask);

            dy[x] = clamp_u8((77 * r_c + 150 * g + 29 * b + 128) >> 8);
            du[x] = clamp_u8((-43 * r_c - 85 * g + 128 * b + 32896) >> 8);
            dv[x] = clamp_u8((128 * r_c - 107 * g - 21 * b + 32896) >> 8);
        }
    }
}

static void convert_xgetpixel_rect_to_j420(
    XImage *ximg,
    int src_x_off,
    int src_y_off,
    uint8_t *y_plane,
    size_t y_stride,
    uint8_t *u_plane,
    size_t u_stride,
    uint8_t *v_plane,
    size_t v_stride,
    V8Rect r
) {
    for (int y = r.y0; y + 1 < r.y1; y += 2) {
        int sy0 = src_y_off + (y - r.y0);
        int sy1 = sy0 + 1;
        uint8_t *dy0 = y_plane + (size_t)y * y_stride;
        uint8_t *dy1 = y_plane + (size_t)(y + 1) * y_stride;
        uint8_t *du = u_plane + (size_t)(y >> 1) * u_stride;
        uint8_t *dv = v_plane + (size_t)(y >> 1) * v_stride;
        for (int x = r.x0; x + 1 < r.x1; x += 2) {
            int sx0 = src_x_off + (x - r.x0);
            int sx1 = sx0 + 1;
            unsigned long p00 = XGetPixel(ximg, sx0, sy0);
            unsigned long p01 = XGetPixel(ximg, sx1, sy0);
            unsigned long p10 = XGetPixel(ximg, sx0, sy1);
            unsigned long p11 = XGetPixel(ximg, sx1, sy1);

            int r00 = (int)((p00 & ximg->red_mask) >> 16), g00 = (int)((p00 & ximg->green_mask) >> 8), b00 = (int)(p00 & ximg->blue_mask);
            int r01 = (int)((p01 & ximg->red_mask) >> 16), g01 = (int)((p01 & ximg->green_mask) >> 8), b01 = (int)(p01 & ximg->blue_mask);
            int r10 = (int)((p10 & ximg->red_mask) >> 16), g10 = (int)((p10 & ximg->green_mask) >> 8), b10 = (int)(p10 & ximg->blue_mask);
            int r11 = (int)((p11 & ximg->red_mask) >> 16), g11 = (int)((p11 & ximg->green_mask) >> 8), b11 = (int)(p11 & ximg->blue_mask);

            dy0[x] = clamp_u8((77 * r00 + 150 * g00 + 29 * b00 + 128) >> 8);
            dy0[x + 1] = clamp_u8((77 * r01 + 150 * g01 + 29 * b01 + 128) >> 8);
            dy1[x] = clamp_u8((77 * r10 + 150 * g10 + 29 * b10 + 128) >> 8);
            dy1[x + 1] = clamp_u8((77 * r11 + 150 * g11 + 29 * b11 + 128) >> 8);

            int r_avg = (r00 + r01 + r10 + r11 + 2) >> 2;
            int g_avg = (g00 + g01 + g10 + g11 + 2) >> 2;
            int b_avg = (b00 + b01 + b10 + b11 + 2) >> 2;
            du[x >> 1] = clamp_u8((-43 * r_avg - 85 * g_avg + 128 * b_avg + 32896) >> 8);
            dv[x >> 1] = clamp_u8((128 * r_avg - 107 * g_avg - 21 * b_avg + 32896) >> 8);
        }
    }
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
    return v8_engine_create_ex(display_name, width, height, fps, preset, base_crf, max_kbps, 0);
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
    XSetErrorHandler(x11_err_handler);
    V8Engine *eng = (V8Engine *)calloc(1, sizeof(V8Engine));
    if (!eng) return NULL;

    eng->dpy = XOpenDisplay(display_name && display_name[0] ? display_name : NULL);
    if (!eng->dpy) {
        free(eng);
        return NULL;
    }

    int screen = DefaultScreen(eng->dpy);
    eng->root = RootWindow(eng->dpy, screen);
    int disp_w = DisplayWidth(eng->dpy, screen);
    int disp_h = DisplayHeight(eng->dpy, screen);
    if (width <= 0 || height <= 0) {
        width = disp_w;
        height = disp_h;
    } else {
        if (disp_w > 0 && width > disp_w) width = disp_w;
        if (disp_h > 0 && height > disp_h) height = disp_h;
    }
    width &= ~1;
    height &= ~1;
    if (width <= 0 || height <= 0) {
        v8_engine_destroy(eng);
        return NULL;
    }

    if (!XShmQueryExtension(eng->dpy)) {
        v8_engine_destroy(eng);
        return NULL;
    }

    eng->ximg = XShmCreateImage(
        eng->dpy,
        DefaultVisual(eng->dpy, screen),
        (unsigned int)DefaultDepth(eng->dpy, screen),
        ZPixmap,
        NULL,
        &eng->shminfo,
        (unsigned int)width,
        (unsigned int)height
    );
    if (!eng->ximg) {
        v8_engine_destroy(eng);
        return NULL;
    }

    size_t shm_size = (size_t)eng->ximg->bytes_per_line * (size_t)eng->ximg->height;
    eng->shminfo.shmid = shmget(IPC_PRIVATE, shm_size, IPC_CREAT | 0600);
    if (eng->shminfo.shmid < 0) {
        v8_engine_destroy(eng);
        return NULL;
    }
    eng->shminfo.shmaddr = eng->ximg->data = (char *)shmat(eng->shminfo.shmid, NULL, 0);
    if (eng->shminfo.shmaddr == (char *)-1) {
        shmctl(eng->shminfo.shmid, IPC_RMID, NULL);
        eng->shminfo.shmaddr = NULL;
        eng->ximg->data = NULL;
        v8_engine_destroy(eng);
        return NULL;
    }
    eng->shminfo.readOnly = False;

    pthread_mutex_lock(&g_shm_attach_mu);
    g_shm_attach_err = 0;
    XErrorHandler prev_handler = XSetErrorHandler(x11_shm_err_handler);
    Bool attach_ok = XShmAttach(eng->dpy, &eng->shminfo);
    if (attach_ok) {
        XSync(eng->dpy, False);
    }
    int shm_err = g_shm_attach_err;
    XSetErrorHandler(prev_handler ? prev_handler : x11_err_handler);
    pthread_mutex_unlock(&g_shm_attach_mu);

    if (!attach_ok || shm_err) {
        shmctl(eng->shminfo.shmid, IPC_RMID, NULL);
        v8_engine_destroy(eng);
        return NULL;
    }
    eng->shm_attached = 1;
    shmctl(eng->shminfo.shmid, IPC_RMID, NULL);

    int fixes_ev = 0, fixes_err = 0;
    if (XFixesQueryExtension(eng->dpy, &fixes_ev, &fixes_err)) {
        eng->has_fixes_ext = 1;
        eng->parts_region = XFixesCreateRegion(eng->dpy, NULL, 0);
    }

    int err_base = 0;
    if (XDamageQueryExtension(eng->dpy, &eng->damage_event_base, &err_base)) {
        eng->has_damage_ext = 1;
        eng->damage = XDamageCreate(eng->dpy, eng->root, XDamageReportBoundingBox);
        XDamageSubtract(eng->dpy, eng->damage, None, None);
        XFlush(eng->dpy);
    }

    if (v8_init_x264_encoder(eng, width, height, fps, preset, base_crf, max_kbps, b_intra_refresh) < 0) {
        v8_engine_destroy(eng);
        return NULL;
    }

    return eng;
}

void v8_engine_clear_damage(V8Engine *eng) {
    if (!eng || !eng->dpy || !eng->has_damage_ext) return;
    while (XPending(eng->dpy) > 0) {
        XEvent ev;
        XNextEvent(eng->dpy, &ev);
    }
    XDamageSubtract(eng->dpy, eng->damage, None, None);
    XFlush(eng->dpy);
}

static int harvest_damage_rects(
    V8Engine *eng,
    V8Rect *out_rects,
    int max_rects,
    int *out_nrects,
    float *out_dirty_pct
) {
    int damaged = 0;
    XRectangle fallback_raw[V8_WORK_RECTS];
    int nfallback = 0;

    while (XPending(eng->dpy) > 0) {
        XEvent ev;
        XNextEvent(eng->dpy, &ev);
        if (ev.type == eng->damage_event_base + XDamageNotify) {
            damaged = 1;
            if (!eng->has_fixes_ext && nfallback < V8_WORK_RECTS) {
                XDamageNotifyEvent *dev = (XDamageNotifyEvent *)&ev;
                fallback_raw[nfallback++] = dev->area;
            }
        }
    }
    if (!damaged) return 0;

    V8Rect full = {0, 0, eng->width, eng->height};
    int count = 0;
    float dirty_pct = 100.0f;

    if (eng->has_fixes_ext && eng->parts_region != None) {
        XDamageSubtract(eng->dpy, eng->damage, None, eng->parts_region);
        int nraw = 0;
        XRectangle *raw = XFixesFetchRegion(eng->dpy, eng->parts_region, &nraw);
        if (raw && nraw > 0) {
            if (out_rects && max_rects > 0) {
                count = merge_xrectangles(
                    raw, nraw, eng->width, eng->height, V8_MERGE_GAP_PX,
                    out_rects, max_rects, &dirty_pct
                );
            } else {
                V8Rect tmp[V8_MAX_DIRTY_RECTS];
                count = merge_xrectangles(
                    raw, nraw, eng->width, eng->height, V8_MERGE_GAP_PX,
                    tmp, V8_MAX_DIRTY_RECTS, &dirty_pct
                );
            }
            XFree(raw);
        } else {
            if (raw) XFree(raw);
            if (out_rects && max_rects > 0) {
                out_rects[0] = full;
            }
            count = 1;
            dirty_pct = 100.0f;
        }
    } else {
        XDamageSubtract(eng->dpy, eng->damage, None, None);
        if (nfallback > 0 && out_rects && max_rects > 0) {
            count = merge_xrectangles(
                fallback_raw, nfallback, eng->width, eng->height, V8_MERGE_GAP_PX,
                out_rects, max_rects, &dirty_pct
            );
        } else {
            if (out_rects && max_rects > 0) {
                out_rects[0] = full;
            }
            count = 1;
            dirty_pct = 100.0f;
        }
    }

    XFlush(eng->dpy);
    if (out_nrects) *out_nrects = count;
    if (out_dirty_pct) *out_dirty_pct = dirty_pct;
    return 1;
}

int v8_engine_wait_damage_rects(
    V8Engine *eng,
    int timeout_ms,
    V8Rect *out_rects,
    int max_rects,
    int *out_nrects,
    float *out_dirty_pct
) {
    if (!eng || !eng->dpy) return 0;

    V8Rect full = {0, 0, eng->width, eng->height};
    if (out_rects && max_rects > 0) {
        out_rects[0] = full;
    }
    if (out_nrects) *out_nrects = 1;
    if (out_dirty_pct) *out_dirty_pct = 100.0f;

    if (!eng->has_damage_ext) return 1;

    if (harvest_damage_rects(eng, out_rects, max_rects, out_nrects, out_dirty_pct)) {
        return 1;
    }
    if (timeout_ms <= 0) return 0;

    struct pollfd pfd;
    pfd.fd = ConnectionNumber(eng->dpy);
    pfd.events = POLLIN;
    pfd.revents = 0;
    int r = poll(&pfd, 1, timeout_ms);
    if (r > 0 && (pfd.revents & POLLIN)) {
        return harvest_damage_rects(eng, out_rects, max_rects, out_nrects, out_dirty_pct);
    }
    return 0;
}

static int grab_and_convert_rects(
    V8Engine *eng,
    const V8Rect *clamped,
    int nc,
    int64_t sum_area,
    V8Rect u,
    int track_diff,
    V8Rect *ch_bounds,
    int64_t *ch_rows,
    int *out_grab_us,
    int *out_conv_us
) {
    const int h = eng->height;
    uint8_t *y_plane = eng->pic_in.img.plane[0];
    uint8_t *u_plane = eng->pic_in.img.plane[1];
    uint8_t *v_plane = eng->pic_in.img.plane[2];
    const size_t y_stride = (size_t)eng->pic_in.img.i_stride[0];
    const size_t u_stride = (size_t)eng->pic_in.img.i_stride[1];
    const size_t v_stride = (size_t)eng->pic_in.img.i_stride[2];

    const int fast_bgrx = (
        eng->ximg->bits_per_pixel == 32 &&
        eng->ximg->red_mask == 0xff0000UL &&
        eng->ximg->green_mask == 0x00ff00UL &&
        eng->ximg->blue_mask == 0x0000ffUL
    );
    (void)sum_area;

    const int dirty_h = u.y1 - u.y0;
    const int partial_rows = (u.y0 > 0 || u.y1 < h) && dirty_h > 0 && dirty_h < h;

    int64_t t0 = v8_now_us();
    int band_y0 = 0;
    if (partial_rows) {
        int orig_h = eng->ximg->height;
        eng->ximg->height = dirty_h;
        Bool ok = XShmGetImage(eng->dpy, eng->root, eng->ximg, 0, u.y0, AllPlanes);
        eng->ximg->height = orig_h;
        if (!ok) {
            if (!XShmGetImage(eng->dpy, eng->root, eng->ximg, 0, 0, AllPlanes)) {
                return -2;
            }
            band_y0 = 0;
        } else {
            band_y0 = u.y0;
        }
    } else {
        if (!XShmGetImage(eng->dpy, eng->root, eng->ximg, 0, 0, AllPlanes)) {
            return -2;
        }
        band_y0 = 0;
    }
    int64_t t1 = v8_now_us();

    const size_t src_stride = (size_t)eng->ximg->bytes_per_line;
    const uint8_t *src_base = (const uint8_t *)eng->ximg->data;

    if (fast_bgrx) {
        if (eng->chroma_444) {
            for (int i = 0; i < nc; i++) {
                V8Rect r = clamped[i];
                convert_bgrx_rect_to_j444(
                    src_base,
                    src_stride,
                    r.x0,
                    r.y0 - band_y0,
                    y_plane, y_stride,
                    u_plane, u_stride,
                    v_plane, v_stride,
                    r,
                    track_diff,
                    ch_bounds,
                    ch_rows
                );
            }
        } else {
            for (int i = 0; i < nc; i++) {
                V8Rect r = clamped[i];
                convert_bgrx_rect_to_j420(
                    src_base,
                    src_stride,
                    r.x0,
                    r.y0 - band_y0,
                    y_plane, y_stride,
                    u_plane, u_stride,
                    v_plane, v_stride,
                    r,
                    track_diff,
                    ch_bounds,
                    ch_rows
                );
            }
        }
    } else {
        for (int i = 0; i < nc; i++) {
            V8Rect r = clamped[i];
            if (eng->chroma_444) {
                convert_xgetpixel_rect_to_j444(
                    eng->ximg,
                    r.x0,
                    r.y0 - band_y0,
                    y_plane, y_stride,
                    u_plane, u_stride,
                    v_plane, v_stride,
                    r
                );
            } else {
                convert_xgetpixel_rect_to_j420(
                    eng->ximg,
                    r.x0,
                    r.y0 - band_y0,
                    y_plane, y_stride,
                    u_plane, u_stride,
                    v_plane, v_stride,
                    r
                );
            }
            if (track_diff && ch_bounds) {
                *ch_bounds = rect_union(*ch_bounds, r);
                if (ch_rows) *ch_rows += (r.y1 - r.y0);
            }
        }
    }

    int64_t t2 = v8_now_us();
    if (out_grab_us) *out_grab_us = (int)(t1 - t0);
    if (out_conv_us) *out_conv_us = (int)(t2 - t1);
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
    if (!eng || !eng->dpy || !eng->enc || !eng->pic_allocated || !out) return -1;
    memset(out, 0, sizeof(*out));

    const int w = eng->width;
    const int h = eng->height;
    int do_full = full_grab || !eng->planes_valid;

    V8Rect clamped[V8_MAX_DIRTY_RECTS];
    int nc = 0;
    int64_t sum_area = 0;
    V8Rect u = {w, h, 0, 0};

    if (do_full) {
        clamped[0].x0 = 0;
        clamped[0].y0 = 0;
        clamped[0].x1 = w;
        clamped[0].y1 = h;
        nc = 1;
        sum_area = (int64_t)w * (int64_t)h;
        u = clamped[0];
    } else if (rects && nrects > 0) {
        for (int i = 0; i < nrects && nc < V8_MAX_DIRTY_RECTS; i++) {
            V8Rect r = rects[i];
            if (r.x0 < 0) r.x0 = 0;
            if (r.y0 < 0) r.y0 = 0;
            if (r.x1 > w) r.x1 = w;
            if (r.y1 > h) r.y1 = h;
            if (!eng->chroma_444) {
                r.x0 &= ~1;
                r.y0 &= ~1;
                r.x1 = (r.x1 + 1) & ~1;
                r.y1 = (r.y1 + 1) & ~1;
                if (r.x1 > w) r.x1 = w;
                if (r.y1 > h) r.y1 = h;
            }
            if (r.x0 >= r.x1 || r.y0 >= r.y1) continue;
            clamped[nc++] = r;
            sum_area += rect_area(r);
            u = rect_union(u, r);
        }
    }

    int grab_us = 0;
    int conv_us = 0;
    const int had_planes = eng->planes_valid;
    V8Rect ch_bounds = {w, h, 0, 0};
    int64_t ch_rows = 0;
    if (nc > 0) {
        int grc = grab_and_convert_rects(eng, clamped, nc, sum_area, u, had_planes, &ch_bounds, &ch_rows, &grab_us, &conv_us);
        if (grc < 0) {
            return grc;
        }
        eng->planes_valid = 1;
    }

    int rc = v8_encode_prepared(
        eng,
        clamped,
        nc,
        do_full,
        grab_us,
        conv_us,
        force_idr,
        target_crf,
        max_kbps,
        use_roi,
        out
    );
    if (rc > 0 && had_planes && nc > 0) {
        out->has_changed_rect = 1;
        if (ch_bounds.x0 < ch_bounds.x1 && ch_bounds.y0 < ch_bounds.y1) {
            out->changed_rect = ch_bounds;
            out->changed_pct = rects_dirty_pct(&ch_bounds, 1, w, h);
        } else {
            out->changed_rect.x0 = 0;
            out->changed_rect.y0 = 0;
            out->changed_rect.x1 = 0;
            out->changed_rect.y1 = 0;
            out->changed_pct = 0.0f;
        }
    }
    return rc;
}

#else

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

void v8_engine_clear_damage(V8Engine *eng) {
    (void)eng;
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
    (void)out_nrects;
    (void)out_dirty_pct;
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
    (void)out;
    return -1;
}

#endif

void v8_engine_destroy(V8Engine *eng) {
    if (!eng) return;
    if (eng->pic_allocated) {
        eng->pic_in.prop.quant_offsets = NULL;
        eng->pic_in.prop.quant_offsets_free = NULL;
        x264_picture_clean(&eng->pic_in);
        eng->pic_allocated = 0;
    }
    if (eng->enc) {
        x264_encoder_close(eng->enc);
        eng->enc = NULL;
    }
    if (eng->quant_offsets) {
        free(eng->quant_offsets);
        eng->quant_offsets = NULL;
    }
    if (eng->out_buf) {
        free(eng->out_buf);
        eng->out_buf = NULL;
    }
#ifndef V8_NO_X11
    if (eng->dpy) {
        if (eng->has_damage_ext && eng->damage) {
            XDamageDestroy(eng->dpy, eng->damage);
        }
        if (eng->has_fixes_ext && eng->parts_region) {
            XFixesDestroyRegion(eng->dpy, eng->parts_region);
        }
        if (eng->shm_attached) {
            XShmDetach(eng->dpy, &eng->shminfo);
        }
        if (eng->shminfo.shmaddr) {
            shmdt(eng->shminfo.shmaddr);
        }
        if (eng->ximg) {
            eng->ximg->data = NULL;
            XDestroyImage(eng->ximg);
        }
        XCloseDisplay(eng->dpy);
    }
#endif
    free(eng);
}

int v8_engine_width(V8Engine *eng) {
    return eng ? eng->width : 0;
}

int v8_engine_height(V8Engine *eng) {
    return eng ? eng->height : 0;
}

int v8_engine_intra_refresh(V8Engine *eng) {
    return eng ? eng->intra_refresh : 0;
}

int v8_engine_chroma_444(V8Engine *eng) {
    return eng ? eng->chroma_444 : 1;
}

const char *v8_engine_preset(V8Engine *eng) {
    return eng ? eng->preset_name : "";
}

int v8_set_intra_refresh(v8_engine_t *eng, int enabled) {
    if (!eng) return -1;
    int want = enabled ? 1 : 0;
    if (eng->enc && eng->intra_refresh == want && eng->param.b_intra_refresh == want &&
        (!want || eng->param.i_keyint_max == 60)) {
        return 0;
    }

    x264_param_t next_param;
    if (v8_build_x264_param(
            eng->width,
            eng->height,
            eng->fps,
            eng->preset_name,
            eng->current_crf,
            eng->current_max_kbps,
            want,
            eng->chroma_444,
            &next_param,
            NULL,
            0) < 0) {
        return -1;
    }

    x264_t *next_enc = x264_encoder_open(&next_param);
    if (!next_enc) {
        return -1;
    }

    if (eng->enc) {
        x264_encoder_close(eng->enc);
    }
    eng->enc = next_enc;
    eng->param = next_param;
    eng->intra_refresh = want;
    eng->dpb_size = want ? 1 : next_param.i_dpb_size;
    eng->pts = 0;
    eng->pending_ltr_fallback = 0;
    eng->recovery_in_progress = 0;
    return 0;
}

int v8_set_chroma_444(v8_engine_t *eng, int enabled) {
    if (!eng) return -1;
    int want = enabled ? 1 : 0;
    int want_csp = want ? X264_CSP_I444 : X264_CSP_I420;
    if (eng->enc && eng->pic_allocated && eng->chroma_444 == want && eng->param.i_csp == want_csp) {
        return 0;
    }

    x264_param_t next_param;
    if (v8_build_x264_param(
            eng->width,
            eng->height,
            eng->fps,
            eng->preset_name,
            eng->current_crf,
            eng->current_max_kbps,
            eng->intra_refresh,
            want,
            &next_param,
            NULL,
            0) < 0) {
        return -1;
    }

    x264_picture_t next_pic;
    if (x264_picture_alloc(&next_pic, want_csp, eng->width, eng->height) < 0) {
        return -1;
    }

    x264_t *next_enc = x264_encoder_open(&next_param);
    if (!next_enc) {
        x264_picture_clean(&next_pic);
        return -1;
    }

    if (eng->pic_allocated) {
        eng->pic_in.prop.quant_offsets = NULL;
        eng->pic_in.prop.quant_offsets_free = NULL;
        x264_picture_clean(&eng->pic_in);
    }
    if (eng->enc) {
        x264_encoder_close(eng->enc);
    }
    eng->enc = next_enc;
    eng->param = next_param;
    eng->pic_in = next_pic;
    eng->pic_in.prop.quant_offsets = NULL;
    eng->pic_in.prop.quant_offsets_free = NULL;
    eng->pic_allocated = 1;
    eng->chroma_444 = want;
    eng->planes_valid = 0;
    eng->dpb_size = eng->intra_refresh ? 1 : next_param.i_dpb_size;
    eng->pts = 0;
    eng->pending_ltr_fallback = 0;
    eng->recovery_in_progress = 0;
    return 0;
}

int v8_request_ltr_recovery(v8_engine_t *eng, uint32_t acked_frame_id) {
    if (!eng || !eng->enc) return -1;
    eng->last_acked_frame_id = acked_frame_id;

    if (eng->intra_refresh) {
        x264_encoder_intra_refresh(eng->enc);
        eng->intra_refresh_waves++;
        eng->ltr_recoveries++;
        eng->recovery_in_progress = 1;
        return 1;
    }

    int64_t acked_pts = (int64_t)acked_frame_id;
    if (eng->pts > 0 && acked_pts == eng->pts - 1) {
        return 0;
    }

    int invalidated = 0;
    if (eng->pts > 1 && acked_pts < eng->pts - 1 &&
        (eng->pts - 1 - acked_pts) < (int64_t)eng->dpb_size) {
        for (int64_t p = acked_pts + 1; p < eng->pts; p++) {
            if (x264_encoder_invalidate_reference(eng->enc, p) == 0) {
                invalidated++;
            }
        }
    }

    if (invalidated > 0) {
        eng->ltr_recoveries++;
        eng->ltr_invalidated_refs += (uint64_t)invalidated;
        eng->recovery_in_progress = 1;
        return 2;
    }

    eng->pending_ltr_fallback = 1;
    eng->ltr_fallbacks++;
    eng->recovery_in_progress = 1;
    return 0;
}

void v8_engine_get_recovery_stats(v8_engine_t *eng, V8RecoveryStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!eng) return;
    out->frames_encoded = eng->frames_encoded;
    out->idr_frames = eng->idr_frames;
    out->intra_refresh_waves = eng->intra_refresh_waves;
    out->ltr_recoveries = eng->ltr_recoveries;
    out->ltr_invalidated_refs = eng->ltr_invalidated_refs;
    out->ltr_fallbacks = eng->ltr_fallbacks;
    out->max_frame_bytes = eng->max_frame_bytes;
    out->max_p_frame_bytes = eng->max_p_frame_bytes;
    out->last_recovery_bytes = eng->last_recovery_bytes;
    out->last_acked_frame_id = eng->last_acked_frame_id;
}


int v8_engine_copy_out(const V8Engine *eng, int size, uint8_t *dst, int dst_cap) {
    if (!eng || !eng->out_buf || !dst || size < 0 || dst_cap < size) {
        return -1;
    }
    if ((size_t)size > eng->out_cap) {
        return -2;
    }
    if (size > 0) {
        memcpy(dst, eng->out_buf, (size_t)size);
    }
    return size;
}

#ifdef V8_SELFTEST_MAIN

static int64_t v8_cpu_now_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (int64_t)ts.tv_sec * 1000000LL + (int64_t)(ts.tv_nsec / 1000);
}

static const uint8_t v8_code_glyphs[16][7] = {
    {0x0e, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11},
    {0x1e, 0x11, 0x11, 0x1e, 0x11, 0x11, 0x1e},
    {0x0e, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0e},
    {0x1e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1e},
    {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x1f},
    {0x1f, 0x10, 0x10, 0x1e, 0x10, 0x10, 0x10},
    {0x0e, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0e},
    {0x11, 0x11, 0x11, 0x1f, 0x11, 0x11, 0x11},
    {0x0e, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0e},
    {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1f},
    {0x11, 0x1b, 0x15, 0x11, 0x11, 0x11, 0x11},
    {0x0e, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0e},
    {0x1e, 0x11, 0x11, 0x1e, 0x10, 0x10, 0x10},
    {0x1e, 0x11, 0x11, 0x1e, 0x14, 0x12, 0x11},
    {0x0f, 0x10, 0x10, 0x0e, 0x01, 0x01, 0x1e},
    {0x1f, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04},
};

static void render_code_scroll_bgrx(uint8_t *buf, int w, int h, int scroll_y) {
    const size_t stride = (size_t)w * 4;
    for (int row = 0; row < h; row++) {
        uint8_t *dst = buf + (size_t)row * stride;
        if (row < 36) {
            for (int col = 0; col < w; col++) {
                uint8_t r = 34, g = 35, b = 48;
                if (row == 35) { r = 68; g = 71; b = 90; }
                dst[col * 4 + 0] = b;
                dst[col * 4 + 1] = g;
                dst[col * 4 + 2] = r;
                dst[col * 4 + 3] = 255;
            }
            continue;
        }
        int vy = (row - 36) + scroll_y;
        int line = vy / 22;
        int ly = vy % 22;
        int blank_line = (line % 7 == 6);
        int indent = ((line * 3) % 4) * 32;
        int nchars = blank_line ? 0 : (18 + (line * 29) % 64);
        for (int col = 0; col < w; col++) {
            uint8_t r = 24, g = 26, b = 36;
            if (col < 80) {
                r = 20; g = 21; b = 30;
                if (col >= 24 && col < 54 && ly >= 4 && ly < 18) {
                    int d = (col - 24) / 10;
                    int gx = ((col - 24) % 10) / 2;
                    int gy = (ly - 4) / 2;
                    if (gx < 5 && gy < 7) {
                        uint8_t gbits = v8_code_glyphs[(line + d * 3) & 15][gy];
                        if ((gbits >> (4 - gx)) & 1) {
                            r = 104; g = 112; b = 140;
                        }
                    }
                }
            } else if (col == 80) {
                r = 56; g = 60; b = 78;
            } else if (!blank_line && ly >= 4 && ly < 18) {
                int cx = col - 96 - indent;
                int ch_idx = cx / 10;
                int gx = (cx % 10) / 2;
                int gy = (ly - 4) / 2;
                if (cx >= 0 && ch_idx < nchars && gx < 5 && gy < 7 && (ch_idx % 8) != 7) {
                    uint8_t gbits = v8_code_glyphs[(line * 7 + ch_idx * 5) & 15][gy];
                    if ((gbits >> (4 - gx)) & 1) {
                        int tok = ch_idx / 8;
                        switch ((tok + line) % 4) {
                            case 0: r = 130; g = 170; b = 255; break;
                            case 1: r = 255; g = 158; b = 100; break;
                            case 2: r = 158; g = 206; b = 106; break;
                            default: r = 230; g = 235; b = 245; break;
                        }
                    }
                }
            }
            dst[col * 4 + 0] = b;
            dst[col * 4 + 1] = g;
            dst[col * 4 + 2] = r;
            dst[col * 4 + 3] = 255;
        }
    }
}

static void render_gradient_motion_bgrx(uint8_t *buf, int w, int h, int frame) {
    const size_t stride = (size_t)w * 4;
    const int dx = frame * 11;
    const int dy = frame * 7;
    const double phase = (double)frame * 0.08;
    for (int row = 0; row < h; row++) {
        uint8_t *dst = buf + (size_t)row * stride;
        for (int col = 0; col < w; col++) {
            int sx = col + dx;
            int sy = row + dy;
            double a1 = (double)(sx * 2 + sy) * 0.0085 + phase;
            double a2 = (double)(sx - sy * 2) * 0.011 - phase * 0.6;
            int r = (int)(128.0 + 76.0 * sin(a1) + 32.0 * cos(a2));
            int g = (int)(128.0 + 70.0 * cos(a1 * 0.8 + 0.5) + 28.0 * sin(a2 * 0.7));
            int b = (int)(128.0 + 78.0 * sin(a2 * 0.9 + 1.3) - 22.0 * cos(a1));
            dst[col * 4 + 0] = clamp_u8(b);
            dst[col * 4 + 1] = clamp_u8(g);
            dst[col * 4 + 2] = clamp_u8(r);
            dst[col * 4 + 3] = 255;
        }
    }
}

typedef struct BenchResult {
    double avg_enc_ms;
    double avg_cpu_ms;
    double avg_conv_ms;
    double avg_bytes;
    double p_enc_ms;
    double p_bytes;
    int idr_bytes;
} BenchResult;

static int run_preset_bench(
    const char *preset,
    int b_intra_refresh,
    uint8_t * const *frames,
    int nframes,
    int w,
    int h,
    BenchResult *out
) {
    V8Engine *eng = v8_engine_create_headless(w, h, 60, preset, 18.0f, 8000, b_intra_refresh);
    if (!eng) {
        fprintf(stderr, "FAIL: v8_engine_create_headless failed for preset=%s\n", preset ? preset : "(null)");
        return -1;
    }

    const size_t stride = (size_t)w * 4;
    V8Rect full = {0, 0, w, h};
    int64_t enc_us_sum = 0;
    int64_t cpu_us_sum = 0;
    int64_t conv_us_sum = 0;
    int64_t bytes_sum = 0;
    int64_t p_enc_us_sum = 0;
    int64_t p_bytes_sum = 0;
    int idr_bytes = 0;

    for (int f = 0; f < nframes; f++) {
        V8Frame fr;
        int64_t c0 = v8_cpu_now_us();
        int rc = v8_engine_encode_bgrx(
            eng,
            frames[f],
            stride,
            &full,
            1,
            (f == 0) ? 1 : 0,
            18.0f,
            8000,
            0,
            &fr
        );
        int64_t c_dt = v8_cpu_now_us() - c0;
        if (rc != 1 || fr.size <= 4 || fr.data == NULL) {
            fprintf(stderr, "FAIL: encode frame %d failed (rc=%d size=%d)\n", f, rc, fr.size);
            v8_engine_destroy(eng);
            return -1;
        }
        if (fr.data[0] != 0 || fr.data[1] != 0 || (fr.data[2] != 1 && !(fr.data[2] == 0 && fr.data[3] == 1))) {
            fprintf(stderr, "FAIL: frame %d missing Annex-B start code\n", f);
            v8_engine_destroy(eng);
            return -1;
        }
        if (f == 0 && !fr.is_keyframe) {
            fprintf(stderr, "FAIL: frame 0 not keyframe for preset=%s\n", preset ? preset : "(null)");
            v8_engine_destroy(eng);
            return -1;
        }
        enc_us_sum += fr.encode_us;
        cpu_us_sum += c_dt;
        conv_us_sum += fr.convert_us;
        bytes_sum += fr.size;
        if (f == 0) {
            idr_bytes = fr.size;
        } else {
            p_enc_us_sum += fr.encode_us;
            p_bytes_sum += fr.size;
        }
    }

    out->avg_enc_ms = (double)enc_us_sum / (double)nframes / 1000.0;
    out->avg_cpu_ms = (double)cpu_us_sum / (double)nframes / 1000.0;
    out->avg_conv_ms = (double)conv_us_sum / (double)nframes / 1000.0;
    out->avg_bytes = (double)bytes_sum / (double)nframes;
    out->p_enc_ms = (double)p_enc_us_sum / (double)(nframes - 1) / 1000.0;
    out->p_bytes = (double)p_bytes_sum / (double)(nframes - 1);
    out->idr_bytes = idr_bytes;

    v8_engine_destroy(eng);
    return 0;
}

static int run_preset_bench_median3(
    const char *preset,
    int b_intra_refresh,
    uint8_t * const *frames,
    int nframes,
    int w,
    int h,
    BenchResult *out
) {
    BenchResult r[3];
    for (int k = 0; k < 3; k++) {
        if (run_preset_bench(preset, b_intra_refresh, frames, nframes, w, h, &r[k]) != 0) {
            return -1;
        }
    }
    // Sort the 3 runs by avg_enc_ms and pick the median run.
    for (int i = 0; i < 2; i++) {
        for (int j = i + 1; j < 3; j++) {
            if (r[j].avg_enc_ms < r[i].avg_enc_ms) {
                BenchResult tmp = r[i];
                r[i] = r[j];
                r[j] = tmp;
            }
        }
    }
    *out = r[1];
    return 0;
}

static int verify_preset_and_features(void) {
    V8Engine *def_null = v8_engine_create_headless(640, 360, 60, NULL, 18.0f, 8000, 0);
    V8Engine *def_empty = v8_engine_create_headless(640, 360, 60, "", 18.0f, 8000, 0);
    V8Engine *pf = v8_engine_create_headless(640, 360, 60, "pulse-fast", 18.0f, 8000, 0);
    V8Engine *sf = v8_engine_create_headless(640, 360, 60, "superfast", 18.0f, 8000, 0);
    V8Engine *uf = v8_engine_create_headless(640, 360, 60, "ultrafast", 18.0f, 8000, 0);
    V8Engine *fb = v8_engine_create_headless(640, 360, 60, "nonexistent-preset", 18.0f, 8000, 0);
    V8Engine *ir = v8_engine_create_headless(640, 360, 60, "pulse-fast", 18.0f, 8000, 1);

    if (!def_null || !def_empty || !pf || !sf || !uf || !fb || !ir) {
        fprintf(stderr, "FAIL: engine creation returned NULL\n");
        return -1;
    }

    int ok = 1;
    if (strcmp(v8_engine_preset(def_null), "pulse-fast") != 0) ok = 0;
    if (strcmp(v8_engine_preset(def_empty), "pulse-fast") != 0) ok = 0;
    if (strcmp(v8_engine_preset(pf), "pulse-fast") != 0) ok = 0;
    if (strcmp(v8_engine_preset(sf), "superfast") != 0) ok = 0;
    if (strcmp(v8_engine_preset(uf), "ultrafast") != 0) ok = 0;
    if (strcmp(v8_engine_preset(fb), "pulse-fast") != 0) ok = 0;

    if (pf->param.b_cabac != 1 ||
        pf->param.b_deblocking_filter != 1 ||
        pf->param.analyse.i_subpel_refine != 1 ||
        pf->param.analyse.i_me_method != X264_ME_DIA ||
        pf->param.analyse.i_me_range != 32 ||
        pf->param.analyse.b_transform_8x8 != 1 ||
        pf->param.rc.i_aq_mode != X264_AQ_VARIANCE ||
        pf->param.analyse.intra != 0 ||
        pf->param.analyse.inter != 0 ||
        pf->param.analyse.i_weighted_pred != 0) {
        fprintf(stderr, "FAIL: pulse-fast param mismatch\n");
        ok = 0;
    }

    if (v8_engine_intra_refresh(pf) != 0 || pf->param.b_intra_refresh != 0) {
        fprintf(stderr, "FAIL: default b_intra_refresh should be 0\n");
        ok = 0;
    }
    if (v8_engine_intra_refresh(ir) != 1 || ir->param.b_intra_refresh != 1 || ir->param.i_keyint_max != 60) {
        fprintf(stderr, "FAIL: enabled b_intra_refresh mismatch\n");
        ok = 0;
    }

    // Verify dirty-rect ROI + CRF reconfig + paintover + intra-refresh encode sequence.
    const int w = 640, h = 360;
    uint8_t *frame = (uint8_t *)calloc((size_t)w * (size_t)h * 4, 1);
    if (!frame) ok = 0;
    if (ok) {
        render_code_scroll_bgrx(frame, w, h, 0);
        V8Frame out;
        V8Rect dirty = {84, 36, 420, 200};
        if (v8_engine_encode_bgrx(ir, frame, (size_t)w * 4, NULL, 0, 1, 18.0f, 8000, 0, &out) != 1 || !out.is_keyframe) {
            fprintf(stderr, "FAIL: intra-refresh initial IDR failed\n");
            ok = 0;
        }
        render_code_scroll_bgrx(frame, w, h, 20);
        if (v8_engine_encode_bgrx(ir, frame, (size_t)w * 4, &dirty, 1, 0, 23.0f, 8000, 1, &out) != 1 || out.is_keyframe) {
            fprintf(stderr, "FAIL: intra-refresh dirty ROI P-frame failed\n");
            ok = 0;
        }
        // Paintover reuse (bgrx = NULL, nrects = 0, CRF 10.0)
        if (v8_engine_encode_bgrx(ir, NULL, 0, NULL, 0, 0, 10.0f, 8000, 0, &out) != 1 ||
            out.is_keyframe || fabsf(out.effective_crf - 10.0f) > 0.1f) {
            fprintf(stderr, "FAIL: paintover CRF 10.0 reconfig failed (crf=%.2f)\n", out.effective_crf);
            ok = 0;
        }
        // Forced IDR still works with intra-refresh enabled
        if (v8_engine_encode_bgrx(ir, NULL, 0, NULL, 0, 1, 18.0f, 8000, 0, &out) != 1 || !out.is_keyframe) {
            fprintf(stderr, "FAIL: forced IDR under intra-refresh failed\n");
            ok = 0;
        }

        // Dynamic v8_set_intra_refresh(1) + v8_request_ltr_recovery (intra-refresh wave, no IDR bomb)
        if (v8_set_intra_refresh(pf, 1) != 0 || v8_engine_intra_refresh(pf) != 1 ||
            pf->param.b_intra_refresh != 1 || pf->param.i_keyint_max != 60) {
            fprintf(stderr, "FAIL: v8_set_intra_refresh(1) failed\n");
            ok = 0;
        }
        render_code_scroll_bgrx(frame, w, h, 0);
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 1, 18.0f, 8000, 0, &out) != 1 || !out.is_keyframe) {
            fprintf(stderr, "FAIL: dynamic intra-refresh bootstrap IDR failed\n");
            ok = 0;
        }
        for (int s = 1; s <= 5; s++) {
            render_code_scroll_bgrx(frame, w, h, s * 20);
            if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 0, 18.0f, 8000, 0, &out) != 1 || out.is_keyframe) {
                fprintf(stderr, "FAIL: dynamic intra-refresh P-frame %d failed\n", s);
                ok = 0;
            }
        }
        int ir_rec_rc = v8_request_ltr_recovery(pf, 3);
        if (ir_rec_rc != 1) {
            fprintf(stderr, "FAIL: v8_request_ltr_recovery under intra-refresh returned %d, want 1\n", ir_rec_rc);
            ok = 0;
        }
        render_code_scroll_bgrx(frame, w, h, 120);
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 0, 18.0f, 8000, 0, &out) != 1 || out.is_keyframe) {
            fprintf(stderr, "FAIL: intra-refresh recovery emitted IDR bomb instead of rolling P-frame\n");
            ok = 0;
        }
        V8RecoveryStats ir_stats;
        v8_engine_get_recovery_stats(pf, &ir_stats);
        if (ir_stats.intra_refresh_waves < 1 || ir_stats.ltr_recoveries < 1 || ir_stats.last_recovery_bytes <= 0) {
            fprintf(stderr, "FAIL: intra-refresh recovery stats mismatch\n");
            ok = 0;
        }

        // Dynamic v8_set_intra_refresh(0) + true DPB LTR invalidation via x264_encoder_invalidate_reference
        if (v8_set_intra_refresh(pf, 0) != 0 || v8_engine_intra_refresh(pf) != 0 ||
            pf->param.b_intra_refresh != 0 || pf->dpb_size < 2) {
            fprintf(stderr, "FAIL: v8_set_intra_refresh(0) failed (dpb=%d)\n", pf->dpb_size);
            ok = 0;
        }
        render_code_scroll_bgrx(frame, w, h, 0);
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 1, 18.0f, 8000, 0, &out) != 1 || !out.is_keyframe) {
            fprintf(stderr, "FAIL: LTR mode initial IDR failed\n");
            ok = 0;
        }
        for (int s = 1; s <= 4; s++) {
            render_code_scroll_bgrx(frame, w, h, s * 16);
            if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 0, 18.0f, 8000, 0, &out) != 1 || out.is_keyframe) {
                fprintf(stderr, "FAIL: LTR mode P-frame %d failed\n", s);
                ok = 0;
            }
        }
        // Frames 3 and 4 lost; client last ACKed frame 2 -> invalidate refs 3 & 4 in DPB!
        int ltr_rc = v8_request_ltr_recovery(pf, 2);
        if (ltr_rc != 2) {
            fprintf(stderr, "FAIL: v8_request_ltr_recovery DPB rollback returned %d, want 2\n", ltr_rc);
            ok = 0;
        }
        render_code_scroll_bgrx(frame, w, h, 80);
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 0, 18.0f, 8000, 0, &out) != 1 || out.is_keyframe) {
            fprintf(stderr, "FAIL: DPB LTR rollback emitted IDR instead of P-frame referencing ACKed frame\n");
            ok = 0;
        }
        V8RecoveryStats ltr_stats;
        v8_engine_get_recovery_stats(pf, &ltr_stats);
        if (ltr_stats.ltr_invalidated_refs < 2 || ltr_stats.last_acked_frame_id != 2) {
            fprintf(stderr, "FAIL: LTR DPB stats mismatch (invalidated=%llu)\n",
                    (unsigned long long)ltr_stats.ltr_invalidated_refs);
            ok = 0;
        }

        // Dynamic 4:2:0 fallback (v8_set_chroma_444(0)) + return to 4:4:4 (v8_set_chroma_444(1))
        if (v8_engine_chroma_444(pf) != 1 || v8_set_chroma_444(pf, 0) != 0 ||
            v8_engine_chroma_444(pf) != 0 || pf->param.i_csp != X264_CSP_I420) {
            fprintf(stderr, "FAIL: v8_set_chroma_444(0) failed\n");
            ok = 0;
        }
        render_code_scroll_bgrx(frame, w, h, 0);
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 1, 18.0f, 8000, 0, &out) != 1 ||
            !out.is_keyframe || out.size < 8) {
            fprintf(stderr, "FAIL: 4:2:0 IDR encode failed\n");
            ok = 0;
        } else {
            // Find Annex-B SPS NAL (type 7) and verify profile_idc == 100 (0x64 = High 4:2:0)
            int found_sps_420 = 0;
            for (int k = 0; k + 5 < out.size; k++) {
                if (out.data[k] == 0 && out.data[k+1] == 0 && out.data[k+2] == 0 && out.data[k+3] == 1 &&
                    (out.data[k+4] & 0x1f) == 7) {
                    if (out.data[k+5] == 0x64) found_sps_420 = 1;
                    break;
                }
            }
            if (!found_sps_420) {
                fprintf(stderr, "FAIL: 4:2:0 IDR SPS did not carry profile_idc 0x64 (High)\n");
                ok = 0;
            }
        }
        V8Rect odd_dirty = {85, 37, 421, 201};
        render_code_scroll_bgrx(frame, w, h, 16);
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, &odd_dirty, 1, 0, 18.0f, 8000, 1, &out) != 1 ||
            out.is_keyframe) {
            fprintf(stderr, "FAIL: 4:2:0 odd-rect dirty P-frame encode failed\n");
            ok = 0;
        }
        if (v8_set_chroma_444(pf, 1) != 0 || v8_engine_chroma_444(pf) != 1 || pf->param.i_csp != X264_CSP_I444) {
            fprintf(stderr, "FAIL: v8_set_chroma_444(1) restore failed\n");
            ok = 0;
        }
        if (v8_engine_encode_bgrx(pf, frame, (size_t)w * 4, NULL, 0, 1, 18.0f, 8000, 0, &out) != 1 ||
            !out.is_keyframe || out.size < 8) {
            fprintf(stderr, "FAIL: 4:4:4 restored IDR encode failed\n");
            ok = 0;
        } else {
            int found_sps_444 = 0;
            for (int k = 0; k + 5 < out.size; k++) {
                if (out.data[k] == 0 && out.data[k+1] == 0 && out.data[k+2] == 0 && out.data[k+3] == 1 &&
                    (out.data[k+4] & 0x1f) == 7) {
                    if (out.data[k+5] == 0xF4) found_sps_444 = 1;
                    break;
                }
            }
            if (!found_sps_444) {
                fprintf(stderr, "FAIL: 4:4:4 restored IDR SPS did not carry profile_idc 0xF4 (High 4:4:4)\n");
                ok = 0;
            }
        }
    }
    free(frame);

    v8_engine_destroy(def_null);
    v8_engine_destroy(def_empty);
    v8_engine_destroy(pf);
    v8_engine_destroy(sf);
    v8_engine_destroy(uf);
    v8_engine_destroy(fb);
    v8_engine_destroy(ir);
    return ok ? 0 : -1;
}

typedef struct RecoveryPeakBench {
    int peak_all_bytes;
    int peak_steady_bytes;
    int max_recovery_bytes;
    double avg_steady_bytes;
    int idr_count;
} RecoveryPeakBench;

static int run_recovery_peak_bench(
    int intra_refresh,
    int nframes,
    int w,
    int h,
    RecoveryPeakBench *out
) {
    memset(out, 0, sizeof(*out));
    V8Engine *eng = v8_engine_create_headless(w, h, 60, "pulse-fast", 18.0f, 8000, 0);
    if (!eng) return -1;
    if (v8_set_intra_refresh(eng, intra_refresh) != 0) {
        v8_engine_destroy(eng);
        return -1;
    }

    const size_t stride = (size_t)w * 4;
    uint8_t *frame_buf = (uint8_t *)malloc(stride * (size_t)h);
    if (!frame_buf) {
        v8_engine_destroy(eng);
        return -1;
    }

    V8Rect full = {0, 0, w, h};
    int64_t steady_sum = 0;
    int steady_cnt = 0;
    int scroll_y = 0;

    for (int f = 0; f < nframes; f++) {
        render_code_scroll_bgrx(frame_buf, w, h, scroll_y);
        scroll_y += 16 + (f % 3) * 4;

        int is_recovery_trigger = (f > 0 && (f % 60 == 0 || f == 45 || f == 105 || f == 150));
        int force_idr = (f == 0) ? 1 : 0;

        if (is_recovery_trigger) {
            if (intra_refresh) {
                if (v8_request_ltr_recovery(eng, (uint32_t)(f - 2)) < 0) {
                    free(frame_buf);
                    v8_engine_destroy(eng);
                    return -1;
                }
            } else {
                force_idr = 1;
            }
        }

        V8Frame fr;
        int rc = v8_engine_encode_bgrx(
            eng,
            frame_buf,
            stride,
            &full,
            1,
            force_idr,
            18.0f,
            8000,
            0,
            &fr
        );
        if (rc != 1 || fr.size <= 0) {
            free(frame_buf);
            v8_engine_destroy(eng);
            return -1;
        }
        if (fr.size > out->peak_all_bytes) {
            out->peak_all_bytes = fr.size;
        }
        if (fr.is_keyframe) {
            out->idr_count++;
        }
        if (f > 0) {
            steady_sum += fr.size;
            steady_cnt++;
            if (fr.size > out->peak_steady_bytes) {
                out->peak_steady_bytes = fr.size;
            }
            if (is_recovery_trigger && fr.size > out->max_recovery_bytes) {
                out->max_recovery_bytes = fr.size;
            }
        }
    }
    if (steady_cnt > 0) {
        out->avg_steady_bytes = (double)steady_sum / (double)steady_cnt;
    }
    free(frame_buf);
    v8_engine_destroy(eng);
    return 0;
}

int main(void) {
    if (verify_preset_and_features() != 0) {
        return 1;
    }

    const int w = 1280;
    const int h = 720;
    const int nframes = 60;
    const size_t frame_bytes = (size_t)w * (size_t)h * 4;

    uint8_t **scroll_frames = (uint8_t **)calloc((size_t)nframes, sizeof(uint8_t *));
    uint8_t **grad_frames = (uint8_t **)calloc((size_t)nframes, sizeof(uint8_t *));
    if (!scroll_frames || !grad_frames) return 2;

    int scroll_y = 0;
    for (int f = 0; f < nframes; f++) {
        scroll_frames[f] = (uint8_t *)malloc(frame_bytes);
        grad_frames[f] = (uint8_t *)malloc(frame_bytes);
        if (!scroll_frames[f] || !grad_frames[f]) return 2;
        render_code_scroll_bgrx(scroll_frames[f], w, h, scroll_y);
        scroll_y += 16 + (f % 3) * 4; // 16, 20, 24 px/frame vertical code scroll
        render_gradient_motion_bgrx(grad_frames[f], w, h, f);
    }

    // Warmup both frame buffers and CPU clocks before measurement.
    BenchResult warm;
    if (run_preset_bench("pulse-fast", 0, scroll_frames, 12, w, h, &warm) != 0) return 3;
    if (run_preset_bench("pulse-fast", 0, grad_frames, 12, w, h, &warm) != 0) return 3;

    const char *presets[3] = {"pulse-fast", "superfast", "ultrafast"};
    BenchResult scroll_res[3];
    BenchResult grad_res[3];
    BenchResult ir_res;

    for (int i = 0; i < 3; i++) {
        if (run_preset_bench_median3(presets[i], 0, scroll_frames, nframes, w, h, &scroll_res[i]) != 0) return 4;
    }
    for (int i = 0; i < 3; i++) {
        if (run_preset_bench_median3(presets[i], 0, grad_frames, nframes, w, h, &grad_res[i]) != 0) return 5;
    }
    if (run_preset_bench_median3("pulse-fast", 1, scroll_frames, nframes, w, h, &ir_res) != 0) return 6;

    printf("V8_ENGINE_SELFTEST: PASS (1280x720 High 4:4:4 CRF=18 max=8000kbps threads=4 n=%d median-of-3)\n", nframes);
    printf("%-22s | %-11s | %8s | %8s | %8s | %9s | %9s\n",
           "Scene", "Preset", "Enc ms", "P-Enc ms", "CPU ms", "Avg B/fr", "P B/fr");
    printf("-----------------------+-------------+----------+----------+----------+-----------+----------\n");
    for (int i = 0; i < 3; i++) {
        printf("%-22s | %-11s | %8.2f | %8.2f | %8.2f | %9.0f | %9.0f\n",
               "code-scroll-16-24px", presets[i],
               scroll_res[i].avg_enc_ms, scroll_res[i].p_enc_ms, scroll_res[i].avg_cpu_ms,
               scroll_res[i].avg_bytes, scroll_res[i].p_bytes);
    }
    printf("%-22s | %-11s | %8.2f | %8.2f | %8.2f | %9.0f | %9.0f\n",
           "code-scroll-16-24px", "pf+intraRef",
           ir_res.avg_enc_ms, ir_res.p_enc_ms, ir_res.avg_cpu_ms,
           ir_res.avg_bytes, ir_res.p_bytes);
    for (int i = 0; i < 3; i++) {
        printf("%-22s | %-11s | %8.2f | %8.2f | %8.2f | %9.0f | %9.0f\n",
               "natural-grad-motion", presets[i],
               grad_res[i].avg_enc_ms, grad_res[i].p_enc_ms, grad_res[i].avg_cpu_ms,
               grad_res[i].avg_bytes, grad_res[i].p_bytes);
    }

    RecoveryPeakBench idr_peak, ir_peak;
    if (run_recovery_peak_bench(0, 180, w, h, &idr_peak) != 0) return 7;
    if (run_recovery_peak_bench(1, 180, w, h, &ir_peak) != 0) return 8;
    double peak_reduction_pct = 0.0;
    if (idr_peak.peak_steady_bytes > 0) {
        peak_reduction_pct =
            100.0 * (double)(idr_peak.peak_steady_bytes - ir_peak.peak_steady_bytes) /
            (double)idr_peak.peak_steady_bytes;
    }
    double rec_reduction_pct = 0.0;
    if (idr_peak.max_recovery_bytes > 0) {
        rec_reduction_pct =
            100.0 * (double)(idr_peak.max_recovery_bytes - ir_peak.max_recovery_bytes) /
            (double)idr_peak.max_recovery_bytes;
    }
    printf("INTRA_REFRESH_PEAK_BENCH: idr_peak=%d B (%.1f KB, idrs=%d, avg=%.0f B) | intra_refresh_peak=%d B (%.1f KB, idrs=%d, avg=%.0f B) | peak_reduction=%.1f%% | recovery_frame_reduction=%.1f%% (idr_rec=%d B vs ir_rec=%d B)\n",
           idr_peak.peak_steady_bytes, (double)idr_peak.peak_steady_bytes / 1024.0, idr_peak.idr_count, idr_peak.avg_steady_bytes,
           ir_peak.peak_steady_bytes, (double)ir_peak.peak_steady_bytes / 1024.0, ir_peak.idr_count, ir_peak.avg_steady_bytes,
           peak_reduction_pct, rec_reduction_pct,
           idr_peak.max_recovery_bytes, ir_peak.max_recovery_bytes);

    for (int f = 0; f < nframes; f++) {
        free(scroll_frames[f]);
        free(grad_frames[f]);
    }
    free(scroll_frames);
    free(grad_frames);
    return 0;
}

#endif
