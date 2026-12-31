#ifndef RHAGE_VT_ENCODER_DARWIN_H
#define RHAGE_VT_ENCODER_DARWIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VT_CODEC_H264 0
#define VT_CODEC_HEVC 1

#define VT_CHROMA_420 0
#define VT_CHROMA_444 1

typedef struct VTEncoderHandle VTEncoderHandle;

typedef struct VTEncodedOutput {
    const uint8_t *data;
    int32_t size;
    int32_t is_keyframe;
    uint32_t encode_us;
    int32_t status;
} VTEncodedOutput;

typedef struct VTChroma444ProbeResult {
    int32_t create_status;
    int32_t profile_status;
    int32_t max_delay_status;
    int32_t prepare_status;
    int32_t encode_status;
    int32_t using_hw;
    int32_t sps_profile_idc;
    int32_t sps_chroma_idc;
    char encoder_id[128];
} VTChroma444ProbeResult;

VTEncoderHandle *vt_encoder_create(
    int32_t width,
    int32_t height,
    int32_t fps,
    int32_t codec_type,
    int32_t chroma_mode,
    int32_t bitrate_kbps,
    int32_t max_bitrate_kbps,
    int32_t low_latency,
    int32_t *out_status
);

void vt_encoder_destroy(VTEncoderHandle *enc);

int32_t vt_encoder_using_hardware(VTEncoderHandle *enc);
int32_t vt_encoder_codec_type(VTEncoderHandle *enc);
int32_t vt_encoder_chroma_mode(VTEncoderHandle *enc);
int32_t vt_encoder_max_delay_status(VTEncoderHandle *enc);
int32_t vt_encoder_copy_id(VTEncoderHandle *enc, char *out_buf, int32_t out_cap);
const char *vt_encoder_id(VTEncoderHandle *enc);

void vt_probe_chroma444(int32_t codec_type, VTChroma444ProbeResult *out);
void vt_probe_chroma444_fmt(int32_t codec_type, uint32_t pixel_format, VTChroma444ProbeResult *out);

size_t vt_patch_h264_sps_zero_reorder(
    const uint8_t *nalu,
    size_t nalu_len,
    uint8_t *out_nalu,
    size_t out_cap
);

int32_t vt_h264_sps_zero_reorder_info(
    const uint8_t *annexb,
    size_t annexb_len,
    int32_t *out_has_restriction,
    int32_t *out_max_reorder_frames
);

int32_t vt_find_sps_chroma_idc(
    const uint8_t *annexb,
    size_t annexb_len,
    int32_t codec_type,
    int32_t *out_profile_idc,
    int32_t *out_chroma_idc
);

int32_t vt_encoder_update_rate(
    VTEncoderHandle *enc,
    int32_t bitrate_kbps,
    int32_t max_bitrate_kbps,
    float quality
);

int32_t vt_encoder_encode_pixel_buffer(
    VTEncoderHandle *enc,
    void *cv_pixel_buffer,
    uint64_t pts_us,
    int32_t force_idr,
    VTEncodedOutput *out
);

int32_t vt_encoder_encode_pb_into(
    VTEncoderHandle *enc,
    void *cv_pixel_buffer,
    uint64_t pts_us,
    int32_t force_idr,
    uint8_t *out_buf,
    int32_t out_cap,
    int32_t *out_is_keyframe,
    uint32_t *out_encode_us,
    int32_t *out_status
);

int32_t vt_encoder_encode_bgra(
    VTEncoderHandle *enc,
    const uint8_t *bgra,
    int32_t stride,
    uint64_t pts_us,
    int32_t force_idr,
    VTEncodedOutput *out
);

int32_t vt_encoder_encode_bgra_into(
    VTEncoderHandle *enc,
    const uint8_t *bgra,
    int32_t stride,
    uint64_t pts_us,
    int32_t force_idr,
    uint8_t *out_buf,
    int32_t out_cap,
    int32_t *out_is_keyframe,
    uint32_t *out_encode_us,
    int32_t *out_status
);

void vt_pixel_buffer_retain(void *cv_pixel_buffer);
void vt_pixel_buffer_release(void *cv_pixel_buffer);
uint64_t vt_pixel_buffer_copy_device_name(char *out_buf, int32_t out_cap);

#ifdef __cplusplus
}
#endif

#endif
