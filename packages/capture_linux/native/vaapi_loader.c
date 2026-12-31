#define _POSIX_C_SOURCE 200809L

#include "vaapi_loader.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Minimal VA-API H.264 / HEVC low-delay parameter buffers & misc rate control structs. */
#define PULSE_VAEncMiscParameterTypeRateControl 1u
#define PULSE_VAEncMiscParameterTypeFrameRate   3u
#define PULSE_VAEncMiscParameterTypeHRD         2u

typedef struct PulseVAEncMiscParameterBuffer {
    uint32_t type;
    uint32_t data[1];
} PulseVAEncMiscParameterBuffer;

typedef struct PulseVAEncMiscParameterRateControl {
    uint32_t bits_per_second;
    uint32_t target_percentage;
    uint32_t window_size;
    uint32_t initial_qp;
    uint32_t min_qp;
    uint32_t basic_unit_size;
    uint32_t rc_flags;
    uint32_t ICQ_quality_factor;
    uint32_t max_qp;
    uint32_t quality_factor;
    uint32_t target_frame_size;
    uint32_t va_reserved[1];
} PulseVAEncMiscParameterRateControl;

typedef struct PulseVAEncMiscParameterFrameRate {
    uint32_t framerate;
    uint32_t framerate_flags;
    uint32_t va_reserved[4];
} PulseVAEncMiscParameterFrameRate;

typedef struct PulseVAEncMiscParameterHRD {
    uint32_t initial_buffer_fullness;
    uint32_t buffer_size;
    uint32_t va_reserved[4];
} PulseVAEncMiscParameterHRD;

typedef struct PulseVAPictureH264 {
    VASurfaceID picture_id;
    uint32_t    frame_idx;
    uint32_t    flags;
    int32_t     TopFieldOrderCnt;
    int32_t     BottomFieldOrderCnt;
    uint32_t    va_reserved[4];
} PulseVAPictureH264;

typedef struct PulseVAEncSequenceParameterBufferH264 {
    uint8_t  seq_parameter_set_id;
    uint8_t  level_idc;
    uint32_t intra_period;
    uint32_t intra_idr_period;
    uint32_t ip_period;
    uint32_t bits_per_second;
    uint32_t max_num_ref_frames;
    uint16_t picture_width_in_mbs;
    uint16_t picture_height_in_mbs;
    uint32_t seq_fields;
    uint8_t  bit_depth_luma_minus8;
    uint8_t  bit_depth_chroma_minus8;
    uint8_t  num_ref_frames_in_pic_order_cnt_cycle;
    int32_t  offset_for_non_ref_pic;
    int32_t  offset_for_top_to_bottom_field;
    int32_t  offset_for_ref_frame[256];
    uint8_t  frame_cropping_flag;
    uint32_t frame_crop_left_offset;
    uint32_t frame_crop_right_offset;
    uint32_t frame_crop_top_offset;
    uint32_t frame_crop_bottom_offset;
    uint8_t  vui_parameters_present_flag;
    uint32_t vui_fields;
    uint8_t  aspect_ratio_info_present_flag;
    uint8_t  aspect_ratio_idc;
    uint16_t sar_width;
    uint16_t sar_height;
    uint32_t num_units_in_tick;
    uint32_t time_scale;
    uint32_t va_reserved[4];
} PulseVAEncSequenceParameterBufferH264;

typedef struct PulseVAEncPictureParameterBufferH264 {
    PulseVAPictureH264 CurrPic;
    PulseVAPictureH264 ReferenceFrames[16];
    VABufferID         coded_buf;
    uint8_t            pic_parameter_set_id;
    uint8_t            seq_parameter_set_id;
    uint8_t            last_picture;
    uint16_t           frame_num;
    uint8_t            pic_init_qp;
    uint8_t            num_ref_idx_l0_active_minus1;
    uint8_t            num_ref_idx_l1_active_minus1;
    int8_t             chroma_qp_index_offset;
    int8_t             second_chroma_qp_index_offset;
    uint32_t           pic_fields;
    uint32_t           va_reserved[4];
} PulseVAEncPictureParameterBufferH264;

typedef struct PulseVAEncSliceParameterBufferH264 {
    uint32_t           macroblock_address;
    uint32_t           num_macroblocks;
    uint32_t           macroblock_info;
    uint8_t            slice_type;
    uint8_t            pic_parameter_set_id;
    uint16_t           idr_pic_id;
    uint16_t           pic_order_cnt_lsb;
    int32_t            delta_pic_order_cnt_bottom;
    int32_t            delta_pic_order_cnt[2];
    uint8_t            direct_spatial_mv_pred_flag;
    uint8_t            num_ref_idx_active_override_flag;
    uint8_t            num_ref_idx_l0_active_minus1;
    uint8_t            num_ref_idx_l1_active_minus1;
    PulseVAPictureH264 RefPicList0[32];
    PulseVAPictureH264 RefPicList1[32];
    uint8_t            luma_log2_weight_denom;
    uint8_t            chroma_log2_weight_denom;
    uint8_t            luma_weight_l0_flag;
    int16_t            luma_weight_l0[32];
    int16_t            luma_offset_l0[32];
    uint8_t            chroma_weight_l0_flag;
    int16_t            chroma_weight_l0[32][2];
    int16_t            chroma_offset_l0[32][2];
    uint8_t            luma_weight_l1_flag;
    int16_t            luma_weight_l1[32];
    int16_t            luma_offset_l1[32];
    uint8_t            chroma_weight_l1_flag;
    int16_t            chroma_weight_l1[32][2];
    int16_t            chroma_offset_l1[32][2];
    uint8_t            cabac_init_idc;
    int8_t             slice_qp_delta;
    uint8_t            disable_deblocking_filter_idc;
    int8_t             slice_alpha_c0_offset_div2;
    int8_t             slice_beta_offset_div2;
    uint32_t           va_reserved[4];
} PulseVAEncSliceParameterBufferH264;

typedef struct PulseVAPictureHEVC {
    VASurfaceID picture_id;
    int32_t     pic_order_cnt;
    uint32_t    flags;
    uint32_t    va_reserved[4];
} PulseVAPictureHEVC;

typedef struct PulseVAEncSequenceParameterBufferHEVC {
    uint8_t  general_profile_idc;
    uint8_t  general_level_idc;
    uint8_t  general_tier_flag;
    uint32_t intra_period;
    uint32_t intra_idr_period;
    uint32_t ip_period;
    uint32_t bits_per_second;
    uint16_t pic_width_in_luma_samples;
    uint16_t pic_height_in_luma_samples;
    uint32_t seq_fields;
    uint8_t  log2_min_luma_coding_block_size_minus3;
    uint8_t  log2_diff_max_min_luma_coding_block_size;
    uint8_t  log2_min_transform_block_size_minus2;
    uint8_t  log2_diff_max_min_transform_block_size;
    uint8_t  max_transform_hierarchy_depth_inter;
    uint8_t  max_transform_hierarchy_depth_intra;
    uint32_t pcm_sample_bit_depth_luma_minus1;
    uint32_t pcm_sample_bit_depth_chroma_minus1;
    uint32_t log2_min_pcm_luma_coding_block_size_minus3;
    uint32_t log2_max_pcm_luma_coding_block_size_minus3;
    uint8_t  vui_parameters_present_flag;
    uint32_t vui_fields;
    uint8_t  aspect_ratio_idc;
    uint32_t sar_width;
    uint32_t sar_height;
    uint32_t vui_num_units_in_tick;
    uint32_t vui_time_scale;
    uint32_t va_reserved[4];
} PulseVAEncSequenceParameterBufferHEVC;

typedef struct PulseVAEncPictureParameterBufferHEVC {
    PulseVAPictureHEVC decoded_curr_pic;
    PulseVAPictureHEVC reference_frames[15];
    VABufferID         coded_buf;
    uint8_t            collocated_ref_pic_index;
    uint8_t            last_picture;
    uint16_t           pic_init_qp;
    uint8_t            diff_cu_qp_delta_depth;
    int8_t             pps_cb_qp_offset;
    int8_t             pps_cr_qp_offset;
    uint8_t            num_tile_columns_minus1;
    uint8_t            num_tile_rows_minus1;
    uint8_t            column_width_minus1[19];
    uint8_t            row_height_minus1[21];
    uint8_t            log2_parallel_merge_level_minus2;
    uint8_t            ctu_max_bitsize_allowed;
    uint8_t            num_ref_idx_l0_default_active_minus1;
    uint8_t            num_ref_idx_l1_default_active_minus1;
    uint8_t            slice_pic_parameter_set_id;
    uint8_t            nal_unit_type;
    uint32_t           pic_fields;
    uint32_t           va_reserved[4];
} PulseVAEncPictureParameterBufferHEVC;

typedef struct PulseVAEncSliceParameterBufferHEVC {
    uint32_t           slice_segment_address;
    uint32_t           num_ctu_in_slice;
    uint8_t            slice_type;
    uint8_t            slice_pic_parameter_set_id;
    uint8_t            num_ref_idx_l0_active_minus1;
    uint8_t            num_ref_idx_l1_active_minus1;
    PulseVAPictureHEVC ref_pic_list0[15];
    PulseVAPictureHEVC ref_pic_list1[15];
    uint8_t            luma_log2_weight_denom;
    int8_t             delta_chroma_log2_weight_denom;
    int8_t             delta_luma_weight_l0[15];
    int8_t             luma_offset_l0[15];
    int8_t             delta_chroma_weight_l0[15][2];
    int8_t             chroma_offset_l0[15][2];
    int8_t             delta_luma_weight_l1[15];
    int8_t             luma_offset_l1[15];
    int8_t             delta_chroma_weight_l1[15][2];
    int8_t             chroma_offset_l1[15][2];
    uint32_t           max_num_merge_cand;
    int8_t             slice_qp_delta;
    int8_t             slice_cb_qp_offset;
    int8_t             slice_cr_qp_offset;
    int8_t             slice_beta_offset_div2;
    int8_t             slice_tc_offset_div2;
    uint32_t           slice_fields;
    uint32_t           pred_weight_table_bit_offset;
    uint32_t           pred_weight_table_bit_length;
    uint32_t           va_reserved[4];
} PulseVAEncSliceParameterBufferHEVC;

/* Dynamic libva / libva-drm function pointer types. */
typedef VADisplay (*pfn_vaGetDisplayDRM)(int fd);
typedef VAStatus (*pfn_vaInitialize)(VADisplay dpy, int *major, int *minor);
typedef VAStatus (*pfn_vaTerminate)(VADisplay dpy);
typedef int (*pfn_vaMaxNumEntrypoints)(VADisplay dpy);
typedef VAStatus (*pfn_vaQueryConfigEntrypoints)(
    VADisplay dpy, int32_t profile, int32_t *entrypoint_list, int *num_entrypoints
);
typedef VAStatus (*pfn_vaGetConfigAttributes)(
    VADisplay dpy, int32_t profile, int32_t entrypoint, PulseVAConfigAttrib *attrib_list, int num_attribs
);
typedef VAStatus (*pfn_vaCreateConfig)(
    VADisplay dpy, int32_t profile, int32_t entrypoint,
    PulseVAConfigAttrib *attrib_list, int num_attribs, VAConfigID *config_id
);
typedef VAStatus (*pfn_vaDestroyConfig)(VADisplay dpy, VAConfigID config_id);
typedef VAStatus (*pfn_vaCreateSurfaces)(
    VADisplay dpy, uint32_t format, uint32_t width, uint32_t height,
    VASurfaceID *surfaces, uint32_t num_surfaces,
    PulseVASurfaceAttrib *attrib_list, uint32_t num_attribs
);
typedef VAStatus (*pfn_vaDestroySurfaces)(VADisplay dpy, VASurfaceID *surfaces, int num_surfaces);
typedef VAStatus (*pfn_vaCreateContext)(
    VADisplay dpy, VAConfigID config_id, int picture_width, int picture_height,
    int flag, VASurfaceID *render_targets, int num_render_targets, VAContextID *context
);
typedef VAStatus (*pfn_vaDestroyContext)(VADisplay dpy, VAContextID context);
typedef VAStatus (*pfn_vaCreateBuffer)(
    VADisplay dpy, VAContextID context, uint32_t type, uint32_t size,
    uint32_t num_elements, void *data, VABufferID *buf_id
);
typedef VAStatus (*pfn_vaDestroyBuffer)(VADisplay dpy, VABufferID buffer_id);
typedef VAStatus (*pfn_vaMapBuffer)(VADisplay dpy, VABufferID buf_id, void **pbuf);
typedef VAStatus (*pfn_vaUnmapBuffer)(VADisplay dpy, VABufferID buf_id);
typedef VAStatus (*pfn_vaBeginPicture)(VADisplay dpy, VAContextID context, VASurfaceID render_target);
typedef VAStatus (*pfn_vaRenderPicture)(
    VADisplay dpy, VAContextID context, VABufferID *buffers, int num_buffers
);
typedef VAStatus (*pfn_vaEndPicture)(VADisplay dpy, VAContextID context);
typedef VAStatus (*pfn_vaSyncSurface)(VADisplay dpy, VASurfaceID render_target);
typedef VAStatus (*pfn_vaDeriveImage)(VADisplay dpy, VASurfaceID surface, PulseVAImage *image);
typedef VAStatus (*pfn_vaDestroyImage)(VADisplay dpy, VAImageID image);

struct PulseVAAPIEncoder {
    void *lib_va;
    void *lib_va_drm;

    pfn_vaGetDisplayDRM          vaGetDisplayDRM;
    pfn_vaInitialize             vaInitialize;
    pfn_vaTerminate              vaTerminate;
    pfn_vaMaxNumEntrypoints      vaMaxNumEntrypoints;
    pfn_vaQueryConfigEntrypoints vaQueryConfigEntrypoints;
    pfn_vaGetConfigAttributes    vaGetConfigAttributes;
    pfn_vaCreateConfig           vaCreateConfig;
    pfn_vaDestroyConfig          vaDestroyConfig;
    pfn_vaCreateSurfaces         vaCreateSurfaces;
    pfn_vaDestroySurfaces        vaDestroySurfaces;
    pfn_vaCreateContext          vaCreateContext;
    pfn_vaDestroyContext         vaDestroyContext;
    pfn_vaCreateBuffer           vaCreateBuffer;
    pfn_vaDestroyBuffer          vaDestroyBuffer;
    pfn_vaMapBuffer              vaMapBuffer;
    pfn_vaUnmapBuffer            vaUnmapBuffer;
    pfn_vaBeginPicture           vaBeginPicture;
    pfn_vaRenderPicture          vaRenderPicture;
    pfn_vaEndPicture             vaEndPicture;
    pfn_vaSyncSurface            vaSyncSurface;
    pfn_vaDeriveImage            vaDeriveImage;
    pfn_vaDestroyImage           vaDestroyImage;

    int         drm_fd;
    VADisplay   dpy;
    VAConfigID  config_id;
    VAContextID context_id;
    VASurfaceID recon_surfaces[2];
    VASurfaceID host_surface;
    VABufferID  coded_buf;

    int32_t          entrypoint;
    PulseVAAPIConfig cfg;
    uint32_t         frame_num;
    uint32_t         bitrate_bps;
    int              rate_dirty;
    uint8_t         *out_scratch;
    size_t           out_scratch_cap;
};

static void va_set_err(char *buf, size_t cap, const char *msg) {
    if (buf && cap > 0) {
        snprintf(buf, cap, "%s", msg ? msg : "unknown VAAPI error");
    }
}

static uint64_t va_monotonic_us(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000);
}

static int va_load_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return 0;
    }
    memcpy(out_fn, &sym, sizeof(void *));
    return 1;
}

static int va_ensure_scratch(PulseVAAPIEncoder *enc, size_t needed) {
    if (needed <= enc->out_scratch_cap) {
        return 1;
    }
    size_t next_cap = needed + 4096u;
    uint8_t *p = (uint8_t *)realloc(enc->out_scratch, next_cap);
    if (!p) {
        return 0;
    }
    enc->out_scratch = p;
    enc->out_scratch_cap = next_cap;
    return 1;
}

static int va_select_entrypoint(
    pfn_vaMaxNumEntrypoints max_fn,
    pfn_vaQueryConfigEntrypoints query_fn,
    VADisplay dpy,
    int32_t profile,
    int prefer_lp,
    int32_t *out_ep
) {
    int max_ep = max_fn(dpy);
    if (max_ep <= 0 || max_ep > 64) {
        max_ep = 64;
    }
    int32_t eps[64];
    int count = 0;
    if (query_fn(dpy, profile, eps, &count) != PULSE_VA_STATUS_SUCCESS || count <= 0) {
        return 0;
    }
    int has_lp = 0;
    int has_slice = 0;
    for (int i = 0; i < count && i < max_ep; ++i) {
        if (eps[i] == PULSE_VAEntrypointEncSliceLP) {
            has_lp = 1;
        } else if (eps[i] == PULSE_VAEntrypointEncSlice) {
            has_slice = 1;
        }
    }
    if (prefer_lp && has_lp) {
        *out_ep = PULSE_VAEntrypointEncSliceLP;
        return 1;
    }
    if (has_slice) {
        *out_ep = PULSE_VAEntrypointEncSlice;
        return 1;
    }
    if (has_lp) {
        *out_ep = PULSE_VAEntrypointEncSliceLP;
        return 1;
    }
    return 0;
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
    const char *node = (drm_node && drm_node[0] != '\0') ? drm_node : "/dev/dri/renderD128";
    void *lib_va = dlopen("libva.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!lib_va) {
        va_set_err(err_buf, err_cap, dlerror());
        return 0;
    }
    void *lib_drm = dlopen("libva-drm.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!lib_drm) {
        va_set_err(err_buf, err_cap, dlerror());
        dlclose(lib_va);
        return 0;
    }

    pfn_vaGetDisplayDRM get_dpy = NULL;
    pfn_vaInitialize init_fn = NULL;
    pfn_vaTerminate term_fn = NULL;
    pfn_vaMaxNumEntrypoints max_fn = NULL;
    pfn_vaQueryConfigEntrypoints query_fn = NULL;

    if (!va_load_sym(lib_drm, "vaGetDisplayDRM", &get_dpy) ||
        !va_load_sym(lib_va, "vaInitialize", &init_fn) ||
        !va_load_sym(lib_va, "vaTerminate", &term_fn) ||
        !va_load_sym(lib_va, "vaMaxNumEntrypoints", &max_fn) ||
        !va_load_sym(lib_va, "vaQueryConfigEntrypoints", &query_fn)) {
        va_set_err(err_buf, err_cap, "missing core libva/libva-drm symbols");
        dlclose(lib_drm);
        dlclose(lib_va);
        return 0;
    }

    int fd = open(node, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        va_set_err(err_buf, err_cap, "failed to open DRM render node");
        dlclose(lib_drm);
        dlclose(lib_va);
        return 0;
    }

    VADisplay dpy = get_dpy(fd);
    if (!dpy) {
        va_set_err(err_buf, err_cap, "vaGetDisplayDRM returned NULL");
        close(fd);
        dlclose(lib_drm);
        dlclose(lib_va);
        return 0;
    }

    int major = 0;
    int minor = 0;
    if (init_fn(dpy, &major, &minor) != PULSE_VA_STATUS_SUCCESS) {
        va_set_err(err_buf, err_cap, "vaInitialize failed");
        (void)term_fn(dpy);
        close(fd);
        dlclose(lib_drm);
        dlclose(lib_va);
        return 0;
    }

    if (out_va_major) {
        *out_va_major = major;
    }
    if (out_va_minor) {
        *out_va_minor = minor;
    }

    int32_t ep = 0;
    if (out_has_h264_lp) {
        *out_has_h264_lp = (va_select_entrypoint(max_fn, query_fn, dpy, PULSE_VAProfileH264High, 1, &ep) &&
                            ep == PULSE_VAEntrypointEncSliceLP) ? 1 : 0;
    }
    if (out_has_hevc_lp) {
        *out_has_hevc_lp = (va_select_entrypoint(max_fn, query_fn, dpy, PULSE_VAProfileHEVCMain, 1, &ep) &&
                            ep == PULSE_VAEntrypointEncSliceLP) ? 1 : 0;
    }

    (void)term_fn(dpy);
    close(fd);
    dlclose(lib_drm);
    dlclose(lib_va);
    return 1;
}

PulseVAAPIEncoder *pulse_vaapi_create(const PulseVAAPIConfig *cfg, char *err_buf, size_t err_cap) {
    if (!cfg || cfg->width == 0 || cfg->height == 0 || cfg->fps == 0) {
        va_set_err(err_buf, err_cap, "invalid VAAPI encoder config");
        return NULL;
    }

    PulseVAAPIEncoder *enc = (PulseVAAPIEncoder *)calloc(1, sizeof(PulseVAAPIEncoder));
    if (!enc) {
        va_set_err(err_buf, err_cap, "calloc PulseVAAPIEncoder failed");
        return NULL;
    }
    enc->drm_fd = -1;
    enc->config_id = PULSE_VA_INVALID_ID;
    enc->context_id = PULSE_VA_INVALID_ID;
    enc->recon_surfaces[0] = PULSE_VA_INVALID_SURFACE;
    enc->recon_surfaces[1] = PULSE_VA_INVALID_SURFACE;
    enc->host_surface = PULSE_VA_INVALID_SURFACE;
    enc->coded_buf = PULSE_VA_INVALID_ID;
    enc->cfg = *cfg;
    enc->bitrate_bps = cfg->bitrate_bps;

    enc->lib_va = dlopen("libva.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!enc->lib_va) {
        va_set_err(err_buf, err_cap, dlerror());
        pulse_vaapi_destroy(enc);
        return NULL;
    }
    enc->lib_va_drm = dlopen("libva-drm.so.2", RTLD_LAZY | RTLD_LOCAL);
    if (!enc->lib_va_drm) {
        va_set_err(err_buf, err_cap, dlerror());
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    if (!va_load_sym(enc->lib_va_drm, "vaGetDisplayDRM", &enc->vaGetDisplayDRM) ||
        !va_load_sym(enc->lib_va, "vaInitialize", &enc->vaInitialize) ||
        !va_load_sym(enc->lib_va, "vaTerminate", &enc->vaTerminate) ||
        !va_load_sym(enc->lib_va, "vaMaxNumEntrypoints", &enc->vaMaxNumEntrypoints) ||
        !va_load_sym(enc->lib_va, "vaQueryConfigEntrypoints", &enc->vaQueryConfigEntrypoints) ||
        !va_load_sym(enc->lib_va, "vaGetConfigAttributes", &enc->vaGetConfigAttributes) ||
        !va_load_sym(enc->lib_va, "vaCreateConfig", &enc->vaCreateConfig) ||
        !va_load_sym(enc->lib_va, "vaDestroyConfig", &enc->vaDestroyConfig) ||
        !va_load_sym(enc->lib_va, "vaCreateSurfaces", &enc->vaCreateSurfaces) ||
        !va_load_sym(enc->lib_va, "vaDestroySurfaces", &enc->vaDestroySurfaces) ||
        !va_load_sym(enc->lib_va, "vaCreateContext", &enc->vaCreateContext) ||
        !va_load_sym(enc->lib_va, "vaDestroyContext", &enc->vaDestroyContext) ||
        !va_load_sym(enc->lib_va, "vaCreateBuffer", &enc->vaCreateBuffer) ||
        !va_load_sym(enc->lib_va, "vaDestroyBuffer", &enc->vaDestroyBuffer) ||
        !va_load_sym(enc->lib_va, "vaMapBuffer", &enc->vaMapBuffer) ||
        !va_load_sym(enc->lib_va, "vaUnmapBuffer", &enc->vaUnmapBuffer) ||
        !va_load_sym(enc->lib_va, "vaBeginPicture", &enc->vaBeginPicture) ||
        !va_load_sym(enc->lib_va, "vaRenderPicture", &enc->vaRenderPicture) ||
        !va_load_sym(enc->lib_va, "vaEndPicture", &enc->vaEndPicture) ||
        !va_load_sym(enc->lib_va, "vaSyncSurface", &enc->vaSyncSurface) ||
        !va_load_sym(enc->lib_va, "vaDeriveImage", &enc->vaDeriveImage) ||
        !va_load_sym(enc->lib_va, "vaDestroyImage", &enc->vaDestroyImage)) {
        va_set_err(err_buf, err_cap, "missing required libva.so.2 / libva-drm.so.2 symbols");
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    const char *node = (cfg->drm_node && cfg->drm_node[0] != '\0') ? cfg->drm_node : "/dev/dri/renderD128";
    enc->drm_fd = open(node, O_RDWR | O_CLOEXEC);
    if (enc->drm_fd < 0) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "open(%s) failed", node);
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    enc->dpy = enc->vaGetDisplayDRM(enc->drm_fd);
    if (!enc->dpy) {
        va_set_err(err_buf, err_cap, "vaGetDisplayDRM returned NULL");
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    int major = 0;
    int minor = 0;
    if (enc->vaInitialize(enc->dpy, &major, &minor) != PULSE_VA_STATUS_SUCCESS) {
        va_set_err(err_buf, err_cap, "vaInitialize failed");
        (void)enc->vaTerminate(enc->dpy);
        enc->dpy = NULL;
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    if (!va_select_entrypoint(
            enc->vaMaxNumEntrypoints,
            enc->vaQueryConfigEntrypoints,
            enc->dpy,
            cfg->profile,
            cfg->prefer_low_power,
            &enc->entrypoint)) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "no VAAPI encode entrypoint for profile %d", (int)cfg->profile);
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    PulseVAConfigAttrib attribs[2];
    attribs[0].type = PULSE_VAConfigAttribRTFormat;
    attribs[0].value = cfg->rt_format ? cfg->rt_format : PULSE_VA_RT_FORMAT_YUV420;
    attribs[1].type = PULSE_VAConfigAttribRateControl;
    attribs[1].value = PULSE_VA_RC_CBR;

    PulseVAConfigAttrib queried[2] = {attribs[0], attribs[1]};
    if (enc->vaGetConfigAttributes(enc->dpy, cfg->profile, enc->entrypoint, queried, 2) == PULSE_VA_STATUS_SUCCESS) {
        if (queried[1].value != PULSE_VA_ATTRIB_NOT_SUPPORTED && (queried[1].value & PULSE_VA_RC_CBR) == 0) {
            if ((queried[1].value & PULSE_VA_RC_VBR) != 0) {
                attribs[1].value = PULSE_VA_RC_VBR;
            } else {
                attribs[1].value = PULSE_VA_RC_CQP;
            }
        }
    }

    VAStatus st = enc->vaCreateConfig(enc->dpy, cfg->profile, enc->entrypoint, attribs, 2, &enc->config_id);
    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaCreateConfig failed (status=%d)", (int)st);
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    st = enc->vaCreateSurfaces(
        enc->dpy,
        attribs[0].value,
        cfg->width,
        cfg->height,
        enc->recon_surfaces,
        2,
        NULL,
        0
    );
    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaCreateSurfaces(recon) failed (status=%d)", (int)st);
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    st = enc->vaCreateContext(
        enc->dpy,
        enc->config_id,
        (int)cfg->width,
        (int)cfg->height,
        0x01, /* VA_PROGRESSIVE */
        enc->recon_surfaces,
        2,
        &enc->context_id
    );
    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaCreateContext failed (status=%d)", (int)st);
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    uint32_t coded_size = cfg->width * cfg->height * 2u;
    if (coded_size < 1024u * 1024u) {
        coded_size = 1024u * 1024u;
    }
    st = enc->vaCreateBuffer(
        enc->dpy,
        enc->context_id,
        PULSE_VAEncCodedBufferType,
        coded_size,
        1,
        NULL,
        &enc->coded_buf
    );
    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaCreateBuffer(coded) failed (status=%d)", (int)st);
        pulse_vaapi_destroy(enc);
        return NULL;
    }

    return enc;
}

int32_t pulse_vaapi_entrypoint(const PulseVAAPIEncoder *enc) {
    return enc ? enc->entrypoint : 0;
}

static int va_is_hevc_profile(int32_t profile) {
    return profile == PULSE_VAProfileHEVCMain ||
           profile == PULSE_VAProfileHEVCMain10 ||
           profile == PULSE_VAProfileHEVCMain444;
}

static int va_submit_and_collect(
    PulseVAAPIEncoder *enc,
    VASurfaceID input_surface,
    uint64_t pts_us,
    int force_idr,
    PulseVAAPIEncodeResult *out,
    char *err_buf,
    size_t err_cap
) {
    uint64_t t0 = va_monotonic_us();
    int is_idr = (enc->frame_num == 0 || force_idr != 0) ? 1 : 0;
    if (is_idr) {
        enc->frame_num = 0;
    }
    int is_hevc = va_is_hevc_profile(enc->cfg.profile);

    VABufferID bufs[8];
    int nbufs = 0;

    if (is_idr || enc->rate_dirty) {
        if (is_hevc) {
            PulseVAEncSequenceParameterBufferHEVC seq;
            memset(&seq, 0, sizeof(seq));
            seq.general_profile_idc = (enc->cfg.profile == PULSE_VAProfileHEVCMain444) ? 4u : 1u;
            seq.general_level_idc = 123u;
            seq.intra_period = enc->cfg.intra_period > 0 ? enc->cfg.intra_period : (enc->cfg.fps * 2u);
            seq.intra_idr_period = seq.intra_period;
            seq.ip_period = 1u; /* Zero B-frames (low-delay IPPP...). */
            seq.bits_per_second = enc->bitrate_bps;
            seq.pic_width_in_luma_samples = (uint16_t)((enc->cfg.width + 7u) & ~7u);
            seq.pic_height_in_luma_samples = (uint16_t)((enc->cfg.height + 7u) & ~7u);
            seq.seq_fields = (enc->cfg.profile == PULSE_VAProfileHEVCMain444) ? 3u : 1u;
            seq.log2_min_luma_coding_block_size_minus3 = 0u;
            seq.log2_diff_max_min_luma_coding_block_size = 2u;
            seq.vui_parameters_present_flag = 1u;
            seq.vui_num_units_in_tick = 1u;
            seq.vui_time_scale = enc->cfg.fps;

            VABufferID seq_buf = PULSE_VA_INVALID_ID;
            if (enc->vaCreateBuffer(
                    enc->dpy, enc->context_id, PULSE_VAEncSequenceParameterBufferType,
                    (uint32_t)sizeof(seq), 1, &seq, &seq_buf) == PULSE_VA_STATUS_SUCCESS) {
                bufs[nbufs++] = seq_buf;
            }
        } else {
            PulseVAEncSequenceParameterBufferH264 seq;
            memset(&seq, 0, sizeof(seq));
            seq.level_idc = 42;
            seq.intra_period = enc->cfg.intra_period > 0 ? enc->cfg.intra_period : (enc->cfg.fps * 2u);
            seq.intra_idr_period = seq.intra_period;
            seq.ip_period = 1u; /* Zero B-frames (low-delay IPPP...). */
            seq.bits_per_second = enc->bitrate_bps;
            seq.max_num_ref_frames = 1u;
            seq.picture_width_in_mbs = (uint16_t)((enc->cfg.width + 15u) / 16u);
            seq.picture_height_in_mbs = (uint16_t)((enc->cfg.height + 15u) / 16u);
            seq.seq_fields = 0x1u /* chroma_format_idc=1 */ | (1u << 2) /* frame_mbs_only_flag */;
            seq.vui_parameters_present_flag = 1u;
            seq.num_units_in_tick = 1u;
            seq.time_scale = enc->cfg.fps * 2u;

            VABufferID seq_buf = PULSE_VA_INVALID_ID;
            if (enc->vaCreateBuffer(
                    enc->dpy, enc->context_id, PULSE_VAEncSequenceParameterBufferType,
                    (uint32_t)sizeof(seq), 1, &seq, &seq_buf) == PULSE_VA_STATUS_SUCCESS) {
                bufs[nbufs++] = seq_buf;
            }
        }

        struct {
            uint32_t type;
            PulseVAEncMiscParameterRateControl rc;
        } rc_misc;
        memset(&rc_misc, 0, sizeof(rc_misc));
        rc_misc.type = PULSE_VAEncMiscParameterTypeRateControl;
        rc_misc.rc.bits_per_second = enc->bitrate_bps;
        rc_misc.rc.target_percentage = 95u;
        rc_misc.rc.window_size = 500u;
        rc_misc.rc.initial_qp = 22u;
        rc_misc.rc.min_qp = 12u;
        rc_misc.rc.max_qp = 42u;

        VABufferID rc_buf = PULSE_VA_INVALID_ID;
        if (enc->vaCreateBuffer(
                enc->dpy, enc->context_id, PULSE_VAEncMiscParameterBufferType,
                (uint32_t)sizeof(rc_misc), 1, &rc_misc, &rc_buf) == PULSE_VA_STATUS_SUCCESS) {
            bufs[nbufs++] = rc_buf;
        }
        enc->rate_dirty = 0;
    }

    uint32_t cur_slot = enc->frame_num & 1u;
    uint32_t ref_slot = cur_slot ^ 1u;

    if (is_hevc) {
        PulseVAEncPictureParameterBufferHEVC pic;
        memset(&pic, 0, sizeof(pic));
        pic.decoded_curr_pic.picture_id = enc->recon_surfaces[cur_slot];
        pic.decoded_curr_pic.pic_order_cnt = (int32_t)enc->frame_num;
        for (int i = 0; i < 15; ++i) {
            pic.reference_frames[i].picture_id = PULSE_VA_INVALID_SURFACE;
        }
        if (!is_idr) {
            pic.reference_frames[0].picture_id = enc->recon_surfaces[ref_slot];
            pic.reference_frames[0].pic_order_cnt = (int32_t)(enc->frame_num - 1u);
        }
        pic.coded_buf = enc->coded_buf;
        pic.pic_init_qp = 22u;
        pic.nal_unit_type = is_idr ? 19u /* IDR_W_RADL */ : 1u /* TRAIL_R */;
        pic.pic_fields = (uint32_t)(is_idr ? 1u : 0u);

        VABufferID pic_buf = PULSE_VA_INVALID_ID;
        if (enc->vaCreateBuffer(
                enc->dpy, enc->context_id, PULSE_VAEncPictureParameterBufferType,
                (uint32_t)sizeof(pic), 1, &pic, &pic_buf) == PULSE_VA_STATUS_SUCCESS) {
            bufs[nbufs++] = pic_buf;
        }

        PulseVAEncSliceParameterBufferHEVC slice;
        memset(&slice, 0, sizeof(slice));
        slice.slice_segment_address = 0u;
        slice.num_ctu_in_slice = ((enc->cfg.width + 31u) / 32u) * ((enc->cfg.height + 31u) / 32u);
        slice.slice_type = is_idr ? 2u /* I */ : 1u /* P */;
        slice.max_num_merge_cand = 5u;
        for (int i = 0; i < 15; ++i) {
            slice.ref_pic_list0[i].picture_id = PULSE_VA_INVALID_SURFACE;
            slice.ref_pic_list1[i].picture_id = PULSE_VA_INVALID_SURFACE;
        }
        if (!is_idr) {
            slice.ref_pic_list0[0] = pic.reference_frames[0];
        }

        VABufferID slice_buf = PULSE_VA_INVALID_ID;
        if (enc->vaCreateBuffer(
                enc->dpy, enc->context_id, PULSE_VAEncSliceParameterBufferType,
                (uint32_t)sizeof(slice), 1, &slice, &slice_buf) == PULSE_VA_STATUS_SUCCESS) {
            bufs[nbufs++] = slice_buf;
        }
    } else {
        PulseVAEncPictureParameterBufferH264 pic;
        memset(&pic, 0, sizeof(pic));
        pic.CurrPic.picture_id = enc->recon_surfaces[cur_slot];
        pic.CurrPic.frame_idx = enc->frame_num;
        pic.CurrPic.TopFieldOrderCnt = (int32_t)(enc->frame_num * 2u);
        pic.CurrPic.BottomFieldOrderCnt = pic.CurrPic.TopFieldOrderCnt;
        for (int i = 0; i < 16; ++i) {
            pic.ReferenceFrames[i].picture_id = PULSE_VA_INVALID_SURFACE;
        }
        if (!is_idr) {
            pic.ReferenceFrames[0].picture_id = enc->recon_surfaces[ref_slot];
            pic.ReferenceFrames[0].frame_idx = enc->frame_num - 1u;
        }
        pic.coded_buf = enc->coded_buf;
        pic.frame_num = (uint16_t)(is_idr ? 0u : enc->frame_num);
        pic.pic_init_qp = 22u;
        pic.pic_fields = (uint32_t)(is_idr ? 1u : 0u) /* idr_pic_flag */ | (1u << 1) /* reference_pic_flag */;

        VABufferID pic_buf = PULSE_VA_INVALID_ID;
        if (enc->vaCreateBuffer(
                enc->dpy, enc->context_id, PULSE_VAEncPictureParameterBufferType,
                (uint32_t)sizeof(pic), 1, &pic, &pic_buf) == PULSE_VA_STATUS_SUCCESS) {
            bufs[nbufs++] = pic_buf;
        }

        PulseVAEncSliceParameterBufferH264 slice;
        memset(&slice, 0, sizeof(slice));
        slice.macroblock_address = 0;
        slice.num_macroblocks = ((enc->cfg.width + 15u) / 16u) * ((enc->cfg.height + 15u) / 16u);
        slice.slice_type = is_idr ? 2u /* I */ : 0u /* P */;
        for (int i = 0; i < 32; ++i) {
            slice.RefPicList0[i].picture_id = PULSE_VA_INVALID_SURFACE;
            slice.RefPicList1[i].picture_id = PULSE_VA_INVALID_SURFACE;
        }
        if (!is_idr) {
            slice.RefPicList0[0] = pic.ReferenceFrames[0];
        }

        VABufferID slice_buf = PULSE_VA_INVALID_ID;
        if (enc->vaCreateBuffer(
                enc->dpy, enc->context_id, PULSE_VAEncSliceParameterBufferType,
                (uint32_t)sizeof(slice), 1, &slice, &slice_buf) == PULSE_VA_STATUS_SUCCESS) {
            bufs[nbufs++] = slice_buf;
        }
    }

    VAStatus st = enc->vaBeginPicture(enc->dpy, enc->context_id, input_surface);
    if (st == PULSE_VA_STATUS_SUCCESS && nbufs > 0) {
        st = enc->vaRenderPicture(enc->dpy, enc->context_id, bufs, nbufs);
    }
    if (st == PULSE_VA_STATUS_SUCCESS) {
        st = enc->vaEndPicture(enc->dpy, enc->context_id);
    }
    if (st == PULSE_VA_STATUS_SUCCESS) {
        st = enc->vaSyncSurface(enc->dpy, input_surface);
    }

    for (int i = 0; i < nbufs; ++i) {
        (void)enc->vaDestroyBuffer(enc->dpy, bufs[i]);
    }

    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "VAAPI picture encode failed (status=%d)", (int)st);
        return -1;
    }

    PulseVACodedBufferSegment *seg = NULL;
    st = enc->vaMapBuffer(enc->dpy, enc->coded_buf, (void **)&seg);
    if (st != PULSE_VA_STATUS_SUCCESS || !seg) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaMapBuffer(coded_buf) failed (status=%d)", (int)st);
        return -1;
    }

    size_t total = 0;
    for (const PulseVACodedBufferSegment *cur = seg; cur != NULL; cur = (const PulseVACodedBufferSegment *)cur->next) {
        total += cur->size;
    }
    if (!va_ensure_scratch(enc, total)) {
        (void)enc->vaUnmapBuffer(enc->dpy, enc->coded_buf);
        va_set_err(err_buf, err_cap, "out of memory collecting VAAPI Annex-B bitstream");
        return -1;
    }
    size_t offset = 0;
    for (const PulseVACodedBufferSegment *cur = seg; cur != NULL; cur = (const PulseVACodedBufferSegment *)cur->next) {
        if (cur->size > 0 && cur->buf) {
            memcpy(enc->out_scratch + offset, cur->buf, cur->size);
            offset += cur->size;
        }
    }
    (void)enc->vaUnmapBuffer(enc->dpy, enc->coded_buf);

    uint64_t t1 = va_monotonic_us();
    enc->frame_num++;

    out->data = enc->out_scratch;
    out->size = (uint32_t)total;
    out->is_keyframe = (uint32_t)is_idr;
    out->encode_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0u;
    out->pts_us = pts_us;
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
    if (!enc || !enc->dpy || !desc || !out || desc->num_objects == 0 || desc->num_layers == 0) {
        va_set_err(err_buf, err_cap, "invalid arguments to pulse_vaapi_encode_dmabuf");
        return -1;
    }

    PulseVADRMPRIMESurfaceDescriptor prime = *desc;
    PulseVASurfaceAttrib attribs[2];
    memset(attribs, 0, sizeof(attribs));

    attribs[0].type = PULSE_VASurfaceAttribMemoryType;
    attribs[0].flags = PULSE_VA_SURFACE_ATTRIB_SETTABLE;
    attribs[0].value.type = PULSE_VAGenericValueTypeInteger;
    attribs[0].value.value.i = (int32_t)PULSE_VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2;

    attribs[1].type = PULSE_VASurfaceAttribExternalBufferDescriptor;
    attribs[1].flags = PULSE_VA_SURFACE_ATTRIB_SETTABLE;
    attribs[1].value.type = PULSE_VAGenericValueTypePointer;
    attribs[1].value.value.p = &prime;

    VASurfaceID imported = PULSE_VA_INVALID_SURFACE;
    VAStatus st = enc->vaCreateSurfaces(
        enc->dpy,
        enc->cfg.rt_format ? enc->cfg.rt_format : PULSE_VA_RT_FORMAT_YUV420,
        prime.width,
        prime.height,
        &imported,
        1,
        attribs,
        2
    );
    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaCreateSurfaces(DRM_PRIME_2) failed (status=%d)", (int)st);
        return -1;
    }

    int rc = va_submit_and_collect(enc, imported, pts_us, force_idr, out, err_buf, err_cap);
    (void)enc->vaDestroySurfaces(enc->dpy, &imported, 1);
    return rc;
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
    if (!enc || !enc->dpy || !y_plane || !out) {
        va_set_err(err_buf, err_cap, "invalid arguments to pulse_vaapi_encode_nv12");
        return -1;
    }

    if (enc->host_surface == PULSE_VA_INVALID_SURFACE) {
        VAStatus st = enc->vaCreateSurfaces(
            enc->dpy,
            PULSE_VA_RT_FORMAT_YUV420,
            enc->cfg.width,
            enc->cfg.height,
            &enc->host_surface,
            1,
            NULL,
            0
        );
        if (st != PULSE_VA_STATUS_SUCCESS) {
            if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaCreateSurfaces(host) failed (status=%d)", (int)st);
            return -1;
        }
    }

    PulseVAImage img;
    memset(&img, 0, sizeof(img));
    VAStatus st = enc->vaDeriveImage(enc->dpy, enc->host_surface, &img);
    if (st != PULSE_VA_STATUS_SUCCESS) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaDeriveImage failed (status=%d)", (int)st);
        return -1;
    }

    uint8_t *mapped = NULL;
    st = enc->vaMapBuffer(enc->dpy, img.buf, (void **)&mapped);
    if (st != PULSE_VA_STATUS_SUCCESS || !mapped) {
        (void)enc->vaDestroyImage(enc->dpy, img.image_id);
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "vaMapBuffer(image) failed (status=%d)", (int)st);
        return -1;
    }

    uint32_t w = enc->cfg.width;
    uint32_t h = enc->cfg.height;
    uint32_t uv_h = (h + 1u) / 2u;
    if (img.num_planes < 1 || img.pitches[0] < w ||
        (uint64_t)img.offsets[0] + (uint64_t)h * (uint64_t)img.pitches[0] > (uint64_t)img.data_size) {
        (void)enc->vaUnmapBuffer(enc->dpy, img.buf);
        (void)enc->vaDestroyImage(enc->dpy, img.image_id);
        va_set_err(err_buf, err_cap, "VAImage Y plane bounds exceed derived buffer");
        return -1;
    }
    if (uv_plane && img.num_planes >= 2) {
        if (img.pitches[1] < w ||
            (uint64_t)img.offsets[1] + (uint64_t)uv_h * (uint64_t)img.pitches[1] > (uint64_t)img.data_size) {
            (void)enc->vaUnmapBuffer(enc->dpy, img.buf);
            (void)enc->vaDestroyImage(enc->dpy, img.image_id);
            va_set_err(err_buf, err_cap, "VAImage UV plane bounds exceed derived buffer");
            return -1;
        }
    }
    uint32_t ys = y_stride ? y_stride : w;
    for (uint32_t row = 0; row < h; ++row) {
        memcpy(mapped + img.offsets[0] + (size_t)row * img.pitches[0], y_plane + (size_t)row * ys, w);
    }
    if (uv_plane && img.num_planes >= 2) {
        uint32_t uvs = uv_stride ? uv_stride : w;
        for (uint32_t row = 0; row < uv_h; ++row) {
            memcpy(mapped + img.offsets[1] + (size_t)row * img.pitches[1], uv_plane + (size_t)row * uvs, w);
        }
    }

    (void)enc->vaUnmapBuffer(enc->dpy, img.buf);
    (void)enc->vaDestroyImage(enc->dpy, img.image_id);

    return va_submit_and_collect(enc, enc->host_surface, pts_us, force_idr, out, err_buf, err_cap);
}

int pulse_vaapi_update_rate(
    PulseVAAPIEncoder *enc,
    uint32_t bitrate_bps,
    char *err_buf,
    size_t err_cap
) {
    if (!enc || bitrate_bps == 0) {
        va_set_err(err_buf, err_cap, "invalid arguments to pulse_vaapi_update_rate");
        return -1;
    }
    enc->bitrate_bps = bitrate_bps;
    enc->rate_dirty = 1;
    return 0;
}

void pulse_vaapi_destroy(PulseVAAPIEncoder *enc) {
    if (!enc) {
        return;
    }
    if (enc->dpy) {
        if (enc->coded_buf != PULSE_VA_INVALID_ID && enc->vaDestroyBuffer) {
            (void)enc->vaDestroyBuffer(enc->dpy, enc->coded_buf);
        }
        if (enc->context_id != PULSE_VA_INVALID_ID && enc->vaDestroyContext) {
            (void)enc->vaDestroyContext(enc->dpy, enc->context_id);
        }
        if (enc->host_surface != PULSE_VA_INVALID_SURFACE && enc->vaDestroySurfaces) {
            (void)enc->vaDestroySurfaces(enc->dpy, &enc->host_surface, 1);
        }
        if (enc->recon_surfaces[0] != PULSE_VA_INVALID_SURFACE && enc->vaDestroySurfaces) {
            (void)enc->vaDestroySurfaces(enc->dpy, enc->recon_surfaces, 2);
        }
        if (enc->config_id != PULSE_VA_INVALID_ID && enc->vaDestroyConfig) {
            (void)enc->vaDestroyConfig(enc->dpy, enc->config_id);
        }
        if (enc->vaTerminate) {
            (void)enc->vaTerminate(enc->dpy);
        }
    }
    if (enc->drm_fd >= 0) {
        close(enc->drm_fd);
    }
    if (enc->lib_va_drm) {
        dlclose(enc->lib_va_drm);
    }
    if (enc->lib_va) {
        dlclose(enc->lib_va);
    }
    free(enc->out_scratch);
    free(enc);
}
