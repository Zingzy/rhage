#define _POSIX_C_SOURCE 200809L

#include "pipewire_loader.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* Minimal SPA buffer ABI structs matching <spa/buffer/buffer.h> and <pipewire/stream.h>. */
typedef struct PulseSPAChunk {
    uint32_t offset;
    uint32_t size;
    int32_t  stride;
    int32_t  flags;
} PulseSPAChunk;

typedef struct PulseSPAData {
    uint32_t       type;
    uint32_t       flags;
    int64_t        fd;
    uint32_t       mapoffset;
    uint32_t       maxsize;
    void          *data;
    PulseSPAChunk *chunk;
} PulseSPAData;

typedef struct PulseSPABuffer {
    uint32_t      n_metas;
    uint32_t      n_datas;
    void         *metas;
    PulseSPAData *datas;
} PulseSPABuffer;

typedef struct PulsePWBuffer {
    PulseSPABuffer *buffer;
    void           *user_data;
    uint64_t        size;
    uint64_t        requested;
} PulsePWBuffer;

/* PipeWire 0.3 dynamic symbols resolved via dlopen("libpipewire-0.3.so.0"). */
typedef void (*pfn_pw_init)(int *argc, char ***argv);
typedef void *(*pfn_pw_thread_loop_new)(const char *name, const void *props);
typedef int (*pfn_pw_thread_loop_start)(void *loop);
typedef void (*pfn_pw_thread_loop_stop)(void *loop);
typedef void (*pfn_pw_thread_loop_lock)(void *loop);
typedef void (*pfn_pw_thread_loop_unlock)(void *loop);
typedef void (*pfn_pw_thread_loop_destroy)(void *loop);
typedef void *(*pfn_pw_thread_loop_get_loop)(void *loop);
typedef void *(*pfn_pw_context_new)(void *main_loop, void *props, size_t user_data_size);
typedef void *(*pfn_pw_context_connect_fd)(void *context, int fd, void *props, size_t user_data_size);
typedef void (*pfn_pw_context_destroy)(void *context);
typedef int (*pfn_pw_core_disconnect)(void *core);
typedef void *(*pfn_pw_stream_new)(void *core, const char *name, void *props);
typedef int (*pfn_pw_stream_connect)(
    void *stream, uint32_t direction, uint32_t target_id, uint32_t flags,
    const void **params, uint32_t n_params
);
typedef int (*pfn_pw_stream_disconnect)(void *stream);
typedef void (*pfn_pw_stream_destroy)(void *stream);
typedef PulsePWBuffer *(*pfn_pw_stream_dequeue_buffer)(void *stream);
typedef int (*pfn_pw_stream_queue_buffer)(void *stream, PulsePWBuffer *buffer);

#define PULSE_SPA_DIRECTION_INPUT 0u
#define PULSE_PW_STREAM_FLAG_AUTOCONNECT (1u << 0)
#define PULSE_PW_STREAM_FLAG_MAP_BUFFERS (1u << 2)

/* Verified PipeWire SPA POD binary ABI constants (<spa/utils/type.h>, <spa/param/format.h>, <spa/param/video/raw.h>). */
#define PULSE_SPA_TYPE_Id             3u
#define PULSE_SPA_TYPE_Long           5u
#define PULSE_SPA_TYPE_Rectangle      10u
#define PULSE_SPA_TYPE_Fraction       11u
#define PULSE_SPA_TYPE_Object         15u
#define PULSE_SPA_TYPE_Choice         19u
#define PULSE_SPA_TYPE_OBJECT_Format  0x40003u

#define PULSE_SPA_PARAM_EnumFormat    3u

#define PULSE_SPA_FORMAT_mediaType       1u
#define PULSE_SPA_FORMAT_mediaSubtype    2u
#define PULSE_SPA_FORMAT_VIDEO_format    0x20001u
#define PULSE_SPA_FORMAT_VIDEO_modifier  0x20002u
#define PULSE_SPA_FORMAT_VIDEO_size      0x20003u
#define PULSE_SPA_FORMAT_VIDEO_framerate 0x20004u

#define PULSE_SPA_MEDIA_TYPE_video       2u
#define PULSE_SPA_MEDIA_SUBTYPE_raw      1u
#define PULSE_SPA_VIDEO_FORMAT_BGRx      8u
#define PULSE_SPA_VIDEO_FORMAT_BGRA      12u

#define PULSE_SPA_CHOICE_Range           1u
#define PULSE_SPA_CHOICE_Enum            3u

#define PULSE_SPA_POD_PROP_FLAG_MANDATORY   (1u << 3)
#define PULSE_SPA_POD_PROP_FLAG_DONT_FIXATE (1u << 4)

typedef struct PulseSPAPod {
    uint32_t size;
    uint32_t type;
} PulseSPAPod;

_Static_assert(sizeof(PulseSPAPod) == 8, "PulseSPAPod must match struct spa_pod");

typedef struct PulseSPAPodBuilder {
    uint8_t *buf;
    size_t   cap;
    size_t   pos;
    int      overflow;
} PulseSPAPodBuilder;

static void spa_pod_put_u32(PulseSPAPodBuilder *b, uint32_t v) {
    if (b->overflow || b->pos + sizeof(v) > b->cap) {
        b->overflow = 1;
        return;
    }
    memcpy(b->buf + b->pos, &v, sizeof(v));
    b->pos += sizeof(v);
}

static void spa_pod_put_u64(PulseSPAPodBuilder *b, uint64_t v) {
    if (b->overflow || b->pos + sizeof(v) > b->cap) {
        b->overflow = 1;
        return;
    }
    memcpy(b->buf + b->pos, &v, sizeof(v));
    b->pos += sizeof(v);
}

static void spa_pod_align8(PulseSPAPodBuilder *b) {
    size_t rem = b->pos & 7u;
    if (rem == 0) {
        return;
    }
    size_t pad = 8u - rem;
    if (b->overflow || b->pos + pad > b->cap) {
        b->overflow = 1;
        return;
    }
    memset(b->buf + b->pos, 0, pad);
    b->pos += pad;
}

static int build_dmabuf_video_enum_format_pod(
    uint8_t *buf,
    size_t cap,
    uint32_t width,
    uint32_t height,
    uint32_t fps,
    uint64_t drm_modifier
) {
    PulseSPAPodBuilder b = {buf, cap, 0, 0};

    /* struct spa_pod_object header: { pod.size (patched), pod.type = Object, body.type = Format, body.id = EnumFormat } */
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Object);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_OBJECT_Format);
    spa_pod_put_u32(&b, PULSE_SPA_PARAM_EnumFormat);

    /* SPA_FORMAT_mediaType = Id(video) */
    spa_pod_put_u32(&b, PULSE_SPA_FORMAT_mediaType);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 4u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Id);
    spa_pod_put_u32(&b, PULSE_SPA_MEDIA_TYPE_video);
    spa_pod_align8(&b);

    /* SPA_FORMAT_mediaSubtype = Id(raw) */
    spa_pod_put_u32(&b, PULSE_SPA_FORMAT_mediaSubtype);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 4u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Id);
    spa_pod_put_u32(&b, PULSE_SPA_MEDIA_SUBTYPE_raw);
    spa_pod_align8(&b);

    /* SPA_FORMAT_VIDEO_format = Choice(Enum, Id, [BGRx, BGRx, BGRA]) */
    spa_pod_put_u32(&b, PULSE_SPA_FORMAT_VIDEO_format);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 16u + 3u * 4u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Choice);
    spa_pod_put_u32(&b, PULSE_SPA_CHOICE_Enum);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 4u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Id);
    spa_pod_put_u32(&b, PULSE_SPA_VIDEO_FORMAT_BGRx);
    spa_pod_put_u32(&b, PULSE_SPA_VIDEO_FORMAT_BGRx);
    spa_pod_put_u32(&b, PULSE_SPA_VIDEO_FORMAT_BGRA);
    spa_pod_align8(&b);

    /* SPA_FORMAT_VIDEO_modifier = Choice(Enum, Long, [drm_modifier, drm_modifier]) for DMA-BUF negotiation */
    uint32_t mod_flags = PULSE_SPA_POD_PROP_FLAG_DONT_FIXATE |
        (drm_modifier != 0u ? PULSE_SPA_POD_PROP_FLAG_MANDATORY : 0u);
    spa_pod_put_u32(&b, PULSE_SPA_FORMAT_VIDEO_modifier);
    spa_pod_put_u32(&b, mod_flags);
    spa_pod_put_u32(&b, 16u + 2u * 8u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Choice);
    spa_pod_put_u32(&b, PULSE_SPA_CHOICE_Enum);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 8u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Long);
    spa_pod_put_u64(&b, drm_modifier);
    spa_pod_put_u64(&b, drm_modifier);
    spa_pod_align8(&b);

    /* SPA_FORMAT_VIDEO_size = Choice(Range, Rectangle, [default(w,h), min(1,1), max(8192,8192)]) */
    uint32_t max_w = width > 8192u ? width : 8192u;
    uint32_t max_h = height > 8192u ? height : 8192u;
    spa_pod_put_u32(&b, PULSE_SPA_FORMAT_VIDEO_size);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 16u + 3u * 8u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Choice);
    spa_pod_put_u32(&b, PULSE_SPA_CHOICE_Range);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 8u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Rectangle);
    spa_pod_put_u32(&b, width);
    spa_pod_put_u32(&b, height);
    spa_pod_put_u32(&b, 1u);
    spa_pod_put_u32(&b, 1u);
    spa_pod_put_u32(&b, max_w);
    spa_pod_put_u32(&b, max_h);
    spa_pod_align8(&b);

    /* SPA_FORMAT_VIDEO_framerate = Choice(Range, Fraction, [default(fps,1), min(0,1), max(240,1)]) */
    uint32_t max_fps = fps > 240u ? fps : 240u;
    spa_pod_put_u32(&b, PULSE_SPA_FORMAT_VIDEO_framerate);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 16u + 3u * 8u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Choice);
    spa_pod_put_u32(&b, PULSE_SPA_CHOICE_Range);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 8u);
    spa_pod_put_u32(&b, PULSE_SPA_TYPE_Fraction);
    spa_pod_put_u32(&b, fps);
    spa_pod_put_u32(&b, 1u);
    spa_pod_put_u32(&b, 0u);
    spa_pod_put_u32(&b, 1u);
    spa_pod_put_u32(&b, max_fps);
    spa_pod_put_u32(&b, 1u);
    spa_pod_align8(&b);

    if (b.overflow || b.pos < sizeof(PulseSPAPod)) {
        return 0;
    }
    uint32_t body_size = (uint32_t)(b.pos - sizeof(PulseSPAPod));
    memcpy(buf, &body_size, sizeof(body_size));
    return 1;
}

struct PulsePipeWireStream {
    void *lib_pw;

    pfn_pw_init                  pw_init;
    pfn_pw_thread_loop_new       pw_thread_loop_new;
    pfn_pw_thread_loop_start     pw_thread_loop_start;
    pfn_pw_thread_loop_stop      pw_thread_loop_stop;
    pfn_pw_thread_loop_lock      pw_thread_loop_lock;
    pfn_pw_thread_loop_unlock    pw_thread_loop_unlock;
    pfn_pw_thread_loop_destroy   pw_thread_loop_destroy;
    pfn_pw_thread_loop_get_loop  pw_thread_loop_get_loop;
    pfn_pw_context_new           pw_context_new;
    pfn_pw_context_connect_fd    pw_context_connect_fd;
    pfn_pw_context_destroy       pw_context_destroy;
    pfn_pw_core_disconnect       pw_core_disconnect;
    pfn_pw_stream_new            pw_stream_new;
    pfn_pw_stream_connect        pw_stream_connect;
    pfn_pw_stream_disconnect     pw_stream_disconnect;
    pfn_pw_stream_destroy        pw_stream_destroy;
    pfn_pw_stream_dequeue_buffer pw_stream_dequeue_buffer;
    pfn_pw_stream_queue_buffer   pw_stream_queue_buffer;

    void    *thread_loop;
    int      loop_started;
    int      pending_fd;
    void    *context;
    void    *core;
    void    *stream;
    uint32_t width;
    uint32_t height;
    uint32_t fps;
    uint32_t drm_fourcc;
    uint64_t drm_modifier;
    uint64_t sequence;
};

static void pw_set_err(char *buf, size_t cap, const char *msg) {
    if (buf && cap > 0) {
        snprintf(buf, cap, "%s", msg ? msg : "unknown PipeWire error");
    }
}

static int pw_load_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return 0;
    }
    memcpy(out_fn, &sym, sizeof(void *));
    return 1;
}

static uint64_t pw_monotonic_us(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0;
    }
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)(ts.tv_nsec / 1000);
}

int pulse_pw_probe(char *err_buf, size_t err_cap) {
    void *lib = dlopen("libpipewire-0.3.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) {
        pw_set_err(err_buf, err_cap, dlerror());
        return 0;
    }
    pfn_pw_init init_fn = NULL;
    if (!pw_load_sym(lib, "pw_init", &init_fn)) {
        pw_set_err(err_buf, err_cap, "missing pw_init in libpipewire-0.3.so.0");
        dlclose(lib);
        return 0;
    }
    dlclose(lib);
    return 1;
}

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
) {
    if (pipewire_fd < 0 || width == 0 || height == 0) {
        if (pipewire_fd >= 0) {
            close(pipewire_fd);
        }
        pw_set_err(err_buf, err_cap, "invalid PipeWire fd or dimensions");
        return NULL;
    }

    PulsePipeWireStream *s = (PulsePipeWireStream *)calloc(1, sizeof(PulsePipeWireStream));
    if (!s) {
        close(pipewire_fd);
        pw_set_err(err_buf, err_cap, "calloc PulsePipeWireStream failed");
        return NULL;
    }
    s->pending_fd = pipewire_fd;
    s->width = width;
    s->height = height;
    s->fps = fps > 0 ? fps : 60u;
    s->drm_fourcc = drm_fourcc;
    s->drm_modifier = drm_modifier;

    s->lib_pw = dlopen("libpipewire-0.3.so.0", RTLD_LAZY | RTLD_LOCAL);
    if (!s->lib_pw) {
        pw_set_err(err_buf, err_cap, dlerror());
        pulse_pw_destroy(s);
        return NULL;
    }

    if (!pw_load_sym(s->lib_pw, "pw_init", &s->pw_init) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_new", &s->pw_thread_loop_new) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_start", &s->pw_thread_loop_start) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_stop", &s->pw_thread_loop_stop) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_lock", &s->pw_thread_loop_lock) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_unlock", &s->pw_thread_loop_unlock) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_destroy", &s->pw_thread_loop_destroy) ||
        !pw_load_sym(s->lib_pw, "pw_thread_loop_get_loop", &s->pw_thread_loop_get_loop) ||
        !pw_load_sym(s->lib_pw, "pw_context_new", &s->pw_context_new) ||
        !pw_load_sym(s->lib_pw, "pw_context_connect_fd", &s->pw_context_connect_fd) ||
        !pw_load_sym(s->lib_pw, "pw_context_destroy", &s->pw_context_destroy) ||
        !pw_load_sym(s->lib_pw, "pw_core_disconnect", &s->pw_core_disconnect) ||
        !pw_load_sym(s->lib_pw, "pw_stream_new", &s->pw_stream_new) ||
        !pw_load_sym(s->lib_pw, "pw_stream_connect", &s->pw_stream_connect) ||
        !pw_load_sym(s->lib_pw, "pw_stream_disconnect", &s->pw_stream_disconnect) ||
        !pw_load_sym(s->lib_pw, "pw_stream_destroy", &s->pw_stream_destroy) ||
        !pw_load_sym(s->lib_pw, "pw_stream_dequeue_buffer", &s->pw_stream_dequeue_buffer) ||
        !pw_load_sym(s->lib_pw, "pw_stream_queue_buffer", &s->pw_stream_queue_buffer)) {
        pw_set_err(err_buf, err_cap, "missing required libpipewire-0.3.so.0 symbols");
        pulse_pw_destroy(s);
        return NULL;
    }

    s->pw_init(NULL, NULL);
    s->thread_loop = s->pw_thread_loop_new("pulse-pw-dmabuf", NULL);
    if (!s->thread_loop) {
        pw_set_err(err_buf, err_cap, "pw_thread_loop_new failed");
        pulse_pw_destroy(s);
        return NULL;
    }

    void *loop = s->pw_thread_loop_get_loop(s->thread_loop);
    s->context = s->pw_context_new(loop, NULL, 0);
    if (!s->context) {
        pw_set_err(err_buf, err_cap, "pw_context_new failed");
        pulse_pw_destroy(s);
        return NULL;
    }

    int connect_fd = s->pending_fd;
    s->pending_fd = -1;
    s->core = s->pw_context_connect_fd(s->context, connect_fd, NULL, 0);
    if (!s->core) {
        pw_set_err(err_buf, err_cap, "pw_context_connect_fd failed");
        pulse_pw_destroy(s);
        return NULL;
    }

    s->stream = s->pw_stream_new(s->core, "pulse-screencast-dmabuf", NULL);
    if (!s->stream) {
        pw_set_err(err_buf, err_cap, "pw_stream_new failed");
        pulse_pw_destroy(s);
        return NULL;
    }

    _Alignas(8) uint8_t pod_buf[512];
    if (!build_dmabuf_video_enum_format_pod(pod_buf, sizeof(pod_buf), s->width, s->height, s->fps, s->drm_modifier)) {
        pw_set_err(err_buf, err_cap, "failed to build SPA_PARAM_EnumFormat pod");
        pulse_pw_destroy(s);
        return NULL;
    }
    const void *params[1] = {pod_buf};

    /* Omit PW_STREAM_FLAG_MAP_BUFFERS so SPA_DATA_DmaBuf stays unmapped in GPU VRAM (zero CPU memcpy). */
    int rc = s->pw_stream_connect(
        s->stream,
        PULSE_SPA_DIRECTION_INPUT,
        node_id,
        PULSE_PW_STREAM_FLAG_AUTOCONNECT,
        params,
        1u
    );
    if (rc < 0) {
        if (err_buf && err_cap > 0) snprintf(err_buf, err_cap, "pw_stream_connect(node=%u) failed (rc=%d)", node_id, rc);
        pulse_pw_destroy(s);
        return NULL;
    }

    if (s->pw_thread_loop_start(s->thread_loop) < 0) {
        pw_set_err(err_buf, err_cap, "pw_thread_loop_start failed");
        pulse_pw_destroy(s);
        return NULL;
    }
    s->loop_started = 1;

    return s;
}

int pulse_pw_dequeue_frame(
    PulsePipeWireStream *stream,
    int timeout_ms,
    PulsePWFrame *out_frame,
    char *err_buf,
    size_t err_cap
) {
    (void)timeout_ms;
    if (!stream || !stream->stream || !out_frame) {
        pw_set_err(err_buf, err_cap, "invalid arguments to pulse_pw_dequeue_frame");
        return -1;
    }

    stream->pw_thread_loop_lock(stream->thread_loop);
    PulsePWBuffer *pw_buf = stream->pw_stream_dequeue_buffer(stream->stream);
    stream->pw_thread_loop_unlock(stream->thread_loop);

    if (!pw_buf || !pw_buf->buffer || pw_buf->buffer->n_datas == 0 || !pw_buf->buffer->datas) {
        return 1; /* No frame ready yet. */
    }

    const PulseSPAData *d0 = &pw_buf->buffer->datas[0];
    if (d0->type != PULSE_SPA_DATA_DmaBuf || d0->fd < 0) {
        pulse_pw_release_frame(stream, pw_buf);
        pw_set_err(err_buf, err_cap, "PipeWire buffer is not SPA_DATA_DmaBuf");
        return -1;
    }

    memset(out_frame, 0, sizeof(*out_frame));
    out_frame->dmabuf_fd = (int)d0->fd;
    out_frame->data_type = d0->type;
    out_frame->offset = d0->chunk ? d0->chunk->offset : d0->mapoffset;
    out_frame->stride = (d0->chunk && d0->chunk->stride > 0)
        ? (uint32_t)d0->chunk->stride
        : (stream->width * 4u);
    out_frame->size = (d0->chunk && d0->chunk->size > 0) ? d0->chunk->size : d0->maxsize;
    out_frame->width = stream->width;
    out_frame->height = stream->height;
    out_frame->drm_fourcc = stream->drm_fourcc;
    out_frame->drm_modifier = stream->drm_modifier;
    out_frame->pts_us = pw_monotonic_us();
    out_frame->sequence = ++stream->sequence;
    out_frame->pw_buffer_handle = pw_buf;
    return 0;
}

void pulse_pw_release_frame(PulsePipeWireStream *stream, void *pw_buffer_handle) {
    if (!stream || !stream->stream || !pw_buffer_handle) {
        return;
    }
    stream->pw_thread_loop_lock(stream->thread_loop);
    (void)stream->pw_stream_queue_buffer(stream->stream, (PulsePWBuffer *)pw_buffer_handle);
    stream->pw_thread_loop_unlock(stream->thread_loop);
}

void pulse_pw_destroy(PulsePipeWireStream *stream) {
    if (!stream) {
        return;
    }
    if (stream->pending_fd >= 0) {
        close(stream->pending_fd);
        stream->pending_fd = -1;
    }
    if (stream->loop_started && stream->thread_loop && stream->pw_thread_loop_stop) {
        stream->pw_thread_loop_stop(stream->thread_loop);
        stream->loop_started = 0;
    }
    if (stream->stream) {
        if (stream->pw_stream_disconnect) {
            (void)stream->pw_stream_disconnect(stream->stream);
        }
        if (stream->pw_stream_destroy) {
            stream->pw_stream_destroy(stream->stream);
        }
    }
    if (stream->core && stream->pw_core_disconnect) {
        (void)stream->pw_core_disconnect(stream->core);
    }
    if (stream->context && stream->pw_context_destroy) {
        stream->pw_context_destroy(stream->context);
    }
    if (stream->thread_loop && stream->pw_thread_loop_destroy) {
        stream->pw_thread_loop_destroy(stream->thread_loop);
    }
    if (stream->lib_pw) {
        dlclose(stream->lib_pw);
    }
    free(stream);
}
