#ifndef V8_ENGINE_H
#define V8_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define V8_MAX_DIRTY_RECTS 16
#define V8_MERGE_GAP_PX    16

typedef struct V8Rect {
    int x0;
    int y0;
    int x1;
    int y1;
} V8Rect;

typedef struct V8Frame {
    const uint8_t *data;
    int size;
    int is_keyframe;
    int grab_us;
    int convert_us;
    int encode_us;
    float effective_crf;
    float dirty_pct;
    int dirty_rects;
    V8Rect changed_rect;
    float changed_pct;
    int has_changed_rect;
} V8Frame;

typedef struct V8Engine V8Engine;
typedef struct V8Engine v8_engine_t;

typedef struct V8RecoveryStats {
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
} V8RecoveryStats;

V8Engine *v8_engine_create(
    const char *display_name,
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps
);

V8Engine *v8_engine_create_ex(
    const char *display_name,
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps,
    int b_intra_refresh
);

V8Engine *v8_engine_create_headless(
    int width,
    int height,
    int fps,
    const char *preset,
    float base_crf,
    int max_kbps,
    int b_intra_refresh
);

void v8_engine_destroy(V8Engine *eng);
int v8_engine_width(V8Engine *eng);
int v8_engine_height(V8Engine *eng);
int v8_engine_intra_refresh(V8Engine *eng);
int v8_engine_chroma_444(V8Engine *eng);
const char *v8_engine_preset(V8Engine *eng);
void v8_engine_clear_damage(V8Engine *eng);

int v8_set_intra_refresh(v8_engine_t *eng, int enabled);
int v8_set_chroma_444(v8_engine_t *eng, int enabled);
int v8_request_ltr_recovery(v8_engine_t *eng, uint32_t acked_frame_id);
void v8_engine_get_recovery_stats(v8_engine_t *eng, V8RecoveryStats *out);

int v8_engine_wait_damage_rects(
    V8Engine *eng,
    int timeout_ms,
    V8Rect *out_rects,
    int max_rects,
    int *out_nrects,
    float *out_dirty_pct
);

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
);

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
);

int v8_engine_copy_out(
    const V8Engine *eng,
    int size,
    uint8_t *dst,
    int dst_cap
);

#ifdef __cplusplus
}
#endif

#endif
