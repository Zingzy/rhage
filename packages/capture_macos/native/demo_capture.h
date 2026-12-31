#ifndef RHAGE_DEMO_CAPTURE_H
#define RHAGE_DEMO_CAPTURE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VTDemoPoolHandle VTDemoPoolHandle;

VTDemoPoolHandle *vt_demo_pool_create(int32_t width, int32_t height);
VTDemoPoolHandle *vt_demo_pool_create_fmt(int32_t width, int32_t height, int32_t is_nv12);
void vt_demo_pool_destroy(VTDemoPoolHandle *pool);

void *vt_demo_pool_next_frame(
    VTDemoPoolHandle *pool,
    uint64_t frame_idx,
    uint64_t wall_unix_us,
    uint32_t *out_gen_us
);

void *vt_demo_bgra_frame_create(int32_t width, int32_t height, uint64_t frame_idx);

#ifdef __cplusplus
}
#endif

#endif
