#ifndef PULSE_NVENC_LOADER_H
#define PULSE_NVENC_LOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PULSE_NVENC_MAJOR_VERSION 12u
#define PULSE_NVENC_MINOR_VERSION 2u
#define PULSE_NVENC_API_VERSION (PULSE_NVENC_MAJOR_VERSION | (PULSE_NVENC_MINOR_VERSION << 24))
#define PULSE_NVENC_STRUCT_VERSION(ver) \
    ((uint32_t)PULSE_NVENC_API_VERSION | (((uint32_t)(ver) & 0xFFu) << 16) | (0x7u << 28))

#define PULSE_NVENC_INFINITE_GOPLENGTH 0xFFFFFFFFu

typedef struct PulseGUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} PulseGUID;

typedef enum PulseNVENCStatus {
    PULSE_NV_ENC_SUCCESS                       = 0,
    PULSE_NV_ENC_ERR_NO_ENCODE_DEVICE          = 1,
    PULSE_NV_ENC_ERR_UNSUPPORTED_DEVICE        = 2,
    PULSE_NV_ENC_ERR_INVALID_ENCODERDEVICE     = 3,
    PULSE_NV_ENC_ERR_INVALID_DEVICE            = 4,
    PULSE_NV_ENC_ERR_DEVICE_NOT_EXIST          = 5,
    PULSE_NV_ENC_ERR_INVALID_PTR               = 6,
    PULSE_NV_ENC_ERR_INVALID_EVENT             = 7,
    PULSE_NV_ENC_ERR_INVALID_PARAM             = 8,
    PULSE_NV_ENC_ERR_INVALID_CALL              = 9,
    PULSE_NV_ENC_ERR_OUT_OF_MEMORY             = 10,
    PULSE_NV_ENC_ERR_ENCODER_NOT_INITIALIZED   = 11,
    PULSE_NV_ENC_ERR_UNSUPPORTED_PARAM         = 12,
    PULSE_NV_ENC_ERR_LOCK_BUSY                 = 13,
    PULSE_NV_ENC_ERR_NOT_ENOUGH_BUFFER         = 14,
    PULSE_NV_ENC_ERR_INVALID_VERSION           = 15,
    PULSE_NV_ENC_ERR_MAP_FAILED                = 16,
    PULSE_NV_ENC_ERR_NEED_MORE_INPUT           = 17,
    PULSE_NV_ENC_ERR_ENCODER_BUSY              = 18,
    PULSE_NV_ENC_ERR_EVENT_NOT_REGISTERD       = 19,
    PULSE_NV_ENC_ERR_GENERIC                   = 20,
    PULSE_NV_ENC_ERR_RESOURCE_NOT_REGISTERED   = 23,
    PULSE_NV_ENC_ERR_RESOURCE_NOT_MAPPED       = 24
} PulseNVENCStatus;

typedef enum PulseNVENCTuningInfo {
    PULSE_NV_ENC_TUNING_INFO_UNDEFINED         = 0,
    PULSE_NV_ENC_TUNING_INFO_HIGH_QUALITY      = 1,
    PULSE_NV_ENC_TUNING_INFO_LOW_LATENCY       = 2,
    PULSE_NV_ENC_TUNING_INFO_ULTRA_LOW_LATENCY = 3,
    PULSE_NV_ENC_TUNING_INFO_LOSSLESS          = 4
} PulseNVENCTuningInfo;

typedef enum PulseNVENCBufferFormat {
    PULSE_NV_ENC_BUFFER_FORMAT_NV12   = 0x00000001,
    PULSE_NV_ENC_BUFFER_FORMAT_YUV444 = 0x00001000,
    PULSE_NV_ENC_BUFFER_FORMAT_ARGB   = 0x01000000,
    PULSE_NV_ENC_BUFFER_FORMAT_ABGR   = 0x10000000
} PulseNVENCBufferFormat;

typedef enum PulseNVENCRateControlMode {
    PULSE_NV_ENC_PARAMS_RC_CONSTQP = 0x00,
    PULSE_NV_ENC_PARAMS_RC_VBR     = 0x01,
    PULSE_NV_ENC_PARAMS_RC_CBR     = 0x02
} PulseNVENCRateControlMode;

typedef enum PulseNVENCDeviceType {
    PULSE_NV_ENC_DEVICE_TYPE_CUDA = 0x01
} PulseNVENCDeviceType;

typedef enum PulseNVENCInputResourceType {
    PULSE_NV_ENC_INPUT_RESOURCE_TYPE_CUDADEVICEPTR = 0x01,
    PULSE_NV_ENC_INPUT_RESOURCE_TYPE_CUDAARRAY     = 0x02
} PulseNVENCInputResourceType;

typedef enum PulseNVENCPicFlags {
    PULSE_NV_ENC_PIC_FLAG_FORCEINTRA         = 0x01,
    PULSE_NV_ENC_PIC_FLAG_FORCEIDR           = 0x02,
    PULSE_NV_ENC_PIC_FLAG_OUTPUT_SPSPPS      = 0x04
} PulseNVENCPicFlags;

typedef enum PulseNVENCPicStruct {
    PULSE_NV_ENC_PIC_STRUCT_FRAME = 0x01
} PulseNVENCPicStruct;

typedef enum PulseNVENCPicType {
    PULSE_NV_ENC_PIC_TYPE_P   = 0x0,
    PULSE_NV_ENC_PIC_TYPE_B   = 0x1,
    PULSE_NV_ENC_PIC_TYPE_I   = 0x2,
    PULSE_NV_ENC_PIC_TYPE_IDR = 0x3
} PulseNVENCPicType;

typedef enum PulseNVENCCodecKind {
    PULSE_NVENC_CODEC_H264 = 0,
    PULSE_NVENC_CODEC_HEVC = 1
} PulseNVENCCodecKind;

typedef struct PulseNVENCConfig {
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t codec;
    uint32_t is_444;
    uint32_t buffer_format;
    uint32_t bitrate_kbps;
    uint32_t max_bitrate_kbps;
    uint32_t intra_refresh_period;
    uint32_t intra_refresh_count;
    uint32_t cuda_device_index;
} PulseNVENCConfig;

typedef struct PulseNVENCEncodeResult {
    uint8_t *data;
    uint32_t size;
    uint32_t is_keyframe;
    uint32_t encode_us;
    uint64_t pts_us;
} PulseNVENCEncodeResult;

typedef struct PulseNVENCEncoder PulseNVENCEncoder;

int pulse_nvenc_probe(uint32_t *out_max_version, char *err_buf, size_t err_cap);
PulseNVENCEncoder *pulse_nvenc_create(const PulseNVENCConfig *cfg, char *err_buf, size_t err_cap);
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
);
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
);
int pulse_nvenc_update_rate(
    PulseNVENCEncoder *enc,
    uint32_t bitrate_kbps,
    uint32_t max_bitrate_kbps,
    char *err_buf,
    size_t err_cap
);
void pulse_nvenc_destroy(PulseNVENCEncoder *enc);

#ifdef __cplusplus
}
#endif

#endif
