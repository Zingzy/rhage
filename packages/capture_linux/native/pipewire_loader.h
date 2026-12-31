#ifndef PULSE_PIPEWIRE_LOADER_H
#define PULSE_PIPEWIRE_LOADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PULSE_SPA_DATA_Invalid 0u
#define PULSE_SPA_DATA_MemPtr  1u
#define PULSE_SPA_DATA_MemFd   2u
#define PULSE_SPA_DATA_DmaBuf  3u
#define PULSE_SPA_DATA_MemId   4u

typedef struct PulsePWFrame {
    int      dmabuf_fd;
    uint32_t data_type;
    uint32_t offset;
    uint32_t stride;
    uint32_t size;
    uint32_t width;
    uint32_t height;
    uint32_t drm_fourcc;
    uint64_t drm_modifier;
    uint64_t pts_us;
    uint64_t sequence;
    void    *pw_buffer_handle;
} PulsePWFrame;

typedef struct PulsePipeWireStream PulsePipeWireStream;

int pulse_pw_probe(char *err_buf, size_t err_cap);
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
);
int pulse_pw_dequeue_frame(
    PulsePipeWireStream *stream,
    int timeout_ms,
    PulsePWFrame *out_frame,
    char *err_buf,
    size_t err_cap
);
void pulse_pw_release_frame(PulsePipeWireStream *stream, void *pw_buffer_handle);
void pulse_pw_destroy(PulsePipeWireStream *stream);

#ifdef __cplusplus
}
#endif

#endif
