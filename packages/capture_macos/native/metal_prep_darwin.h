#ifndef RHAGE_METAL_PREP_DARWIN_H
#define RHAGE_METAL_PREP_DARWIN_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define METAL_DEMO_FMT_BGRA 0
#define METAL_DEMO_FMT_420F 1
#define METAL_DEMO_FMT_444F 2

typedef struct MetalDemoPoolHandle MetalDemoPoolHandle;
typedef struct MetalScalerHandle MetalScalerHandle;

int32_t metal_prep_available(void);
const char *metal_prep_device_name(void);

MetalDemoPoolHandle *metal_demo_pool_create(int32_t width, int32_t height, int32_t fmt_mode);
void metal_demo_pool_destroy(MetalDemoPoolHandle *pool);

void *metal_demo_pool_next_frame(
    MetalDemoPoolHandle *pool,
    uint64_t frame_idx,
    uint64_t wall_unix_us,
    uint32_t *out_gen_us,
    uint32_t *out_gpu_us
);

MetalScalerHandle *metal_scaler_create(int32_t dst_width, int32_t dst_height, int32_t dst_fmt_mode);
void metal_scaler_destroy(MetalScalerHandle *scaler);

void *metal_scaler_convert(
    MetalScalerHandle *scaler,
    void *src_cv_pixel_buffer,
    uint32_t *out_us
);

int32_t metal_inspect_demo_frame(
    void *cv_pixel_buffer,
    uint8_t out_barcode[10],
    int32_t *out_chroma_delta
);

uint32_t metal_pixel_buffer_format(void *cv_pixel_buffer);

#ifdef __cplusplus
}
#endif

#endif
