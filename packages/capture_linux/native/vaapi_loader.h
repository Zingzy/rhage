#ifndef PULSE_VAAPI_LOADER_H
#define PULSE_VAAPI_LOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void    *VADisplay;
typedef int32_t  VAStatus;
typedef uint32_t VAGenericID;
typedef VAGenericID VAConfigID;
typedef VAGenericID VAContextID;
typedef VAGenericID VASurfaceID;
typedef VAGenericID VABufferID;
typedef VAGenericID VAImageID;

#define PULSE_VA_STATUS_SUCCESS  0x00000000
#define PULSE_VA_INVALID_ID      0xffffffffu
#define PULSE_VA_INVALID_SURFACE PULSE_VA_INVALID_ID

typedef enum PulseVAProfile {
    PULSE_VAProfileH264Main    = 6,
    PULSE_VAProfileH264High    = 7,
    PULSE_VAProfileHEVCMain    = 17,
    PULSE_VAProfileHEVCMain10  = 18,
    PULSE_VAProfileHEVCMain444 = 26
} PulseVAProfile;

typedef enum PulseVAEntrypoint {
    PULSE_VAEntrypointEncSlice   = 6,
    PULSE_VAEntrypointEncSliceLP = 8
} PulseVAEntrypoint;

#define PULSE_VA_RT_FORMAT_YUV420 0x00000001u
#define PULSE_VA_RT_FORMAT_YUV444 0x00000004u
#define PULSE_VA_RT_FORMAT_RGB32  0x00020000u

#define PULSE_VA_RC_CQP 0x00000001u
#define PULSE_VA_RC_CBR 0x00000002u
#define PULSE_VA_RC_VBR 0x00000004u

#define PULSE_VA_ATTRIB_NOT_SUPPORTED 0x80000000u

typedef enum PulseVAConfigAttribType {
    PULSE_VAConfigAttribRTFormat    = 0,
    PULSE_VAConfigAttribRateControl = 1
} PulseVAConfigAttribType;

typedef struct PulseVAConfigAttrib {
    uint32_t type;
    uint32_t value;
} PulseVAConfigAttrib;

typedef enum PulseVASurfaceAttribType {
    PULSE_VASurfaceAttribPixelFormat              = 1,
    PULSE_VASurfaceAttribMemoryType               = 4,
    PULSE_VASurfaceAttribExternalBufferDescriptor = 5
} PulseVASurfaceAttribType;

typedef enum PulseVAGenericValueType {
    PULSE_VAGenericValueTypeInteger = 1,
    PULSE_VAGenericValueTypePointer = 3
} PulseVAGenericValueType;

#define PULSE_VA_SURFACE_ATTRIB_SETTABLE             0x00000002u
#define PULSE_VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2 0x40000000u

typedef struct PulseVAGenericValue {
    uint32_t type;
    union {
        int32_t i;
        float   f;
        void   *p;
        void (*fn)(void);
    } value;
} PulseVAGenericValue;

typedef struct PulseVASurfaceAttrib {
    uint32_t            type;
    uint32_t            flags;
    PulseVAGenericValue value;
} PulseVASurfaceAttrib;

typedef struct PulseVADRMPRIMESurfaceDescriptor {
    uint32_t fourcc;
    uint32_t width;
    uint32_t height;
    uint32_t num_objects;
    struct {
        int      fd;
        uint32_t size;
        uint64_t drm_format_modifier;
    } objects[4];
    uint32_t num_layers;
    struct {
        uint32_t drm_format;
        uint32_t num_planes;
        uint32_t object_index[4];
        uint32_t offset[4];
        uint32_t pitch[4];
    } layers[4];
} PulseVADRMPRIMESurfaceDescriptor;

typedef enum PulseVABufferType {
    PULSE_VAEncCodedBufferType             = 21,
    PULSE_VAEncSequenceParameterBufferType = 22,
    PULSE_VAEncPictureParameterBufferType  = 23,
    PULSE_VAEncSliceParameterBufferType    = 24,
    PULSE_VAEncMiscParameterBufferType     = 27
} PulseVABufferType;

typedef struct PulseVACodedBufferSegment {
    uint32_t size;
    uint32_t bit_offset;
    uint32_t status;
    uint32_t reserved;
    void    *buf;
    void    *next;
    uint32_t va_reserved[4];
} PulseVACodedBufferSegment;

typedef struct PulseVAImageFormat {
    uint32_t fourcc;
    uint32_t byte_order;
    uint32_t bits_per_pixel;
    uint32_t depth;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t alpha_mask;
    uint32_t va_reserved[4];
} PulseVAImageFormat;

typedef struct PulseVAImage {
    VAImageID          image_id;
    PulseVAImageFormat format;
    VABufferID         buf;
    uint16_t           width;
    uint16_t           height;
    uint32_t           data_size;
    uint32_t           num_planes;
    uint32_t           pitches[3];
    uint32_t           offsets[3];
    int32_t            num_palette_entries;
    int32_t            entry_bytes;
    int8_t             component_order[4];
    uint32_t           va_reserved[4];
} PulseVAImage;

typedef struct PulseVAAPIConfig {
    const char *drm_node;
    int32_t     profile;
    uint32_t    rt_format;
    uint32_t    width;
    uint32_t    height;
    uint32_t    fps;
    uint32_t    bitrate_bps;
    uint32_t    intra_period;
    int         prefer_low_power;
} PulseVAAPIConfig;

typedef struct PulseVAAPIEncodeResult {
    uint8_t *data;
    uint32_t size;
    uint32_t is_keyframe;
    uint32_t encode_us;
    uint64_t pts_us;
} PulseVAAPIEncodeResult;

typedef struct PulseVAAPIEncoder PulseVAAPIEncoder;

int pulse_vaapi_probe(
    const char *drm_node,
    int *out_va_major,
    int *out_va_minor,
    int *out_has_h264_lp,
    int *out_has_hevc_lp,
    char *err_buf,
    size_t err_cap
);
PulseVAAPIEncoder *pulse_vaapi_create(const PulseVAAPIConfig *cfg, char *err_buf, size_t err_cap);
int32_t pulse_vaapi_entrypoint(const PulseVAAPIEncoder *enc);
int pulse_vaapi_encode_dmabuf(
    PulseVAAPIEncoder *enc,
    const PulseVADRMPRIMESurfaceDescriptor *desc,
    uint64_t pts_us,
    int force_idr,
    PulseVAAPIEncodeResult *out,
    char *err_buf,
    size_t err_cap
);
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
);
int pulse_vaapi_update_rate(
    PulseVAAPIEncoder *enc,
    uint32_t bitrate_bps,
    char *err_buf,
    size_t err_cap
);
void pulse_vaapi_destroy(PulseVAAPIEncoder *enc);

#ifdef __cplusplus
}
#endif

#endif
