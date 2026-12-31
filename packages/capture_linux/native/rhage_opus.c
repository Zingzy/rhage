#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "rhage_opus.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

typedef struct OpusEncoder OpusEncoder;
typedef OpusEncoder *(*opus_encoder_create_fn)(int32_t fs, int channels, int application, int *error);
typedef void (*opus_encoder_destroy_fn)(OpusEncoder *st);
typedef int32_t (*opus_encode_fn)(
    OpusEncoder *st,
    const int16_t *pcm,
    int frame_size,
    unsigned char *data,
    int32_t max_data_bytes
);
typedef int (*opus_encoder_ctl_fn)(OpusEncoder *st, int request, ...);

static const int RHAGE_OPUS_APP_LOWDELAY = 2051;
static const int RHAGE_OPUS_SET_BITRATE = 4002;
static const int RHAGE_OPUS_SET_COMPLEXITY = 4010;

struct RhageOpusHandle {
    void *lib;
    OpusEncoder *enc;
    opus_encoder_destroy_fn destroy_fn;
    opus_encode_fn encode_fn;
    int sample_rate;
    int channels;
};

static int load_opus_sym(void *lib, const char *name, void *out_fn) {
    void *sym = dlsym(lib, name);
    if (!sym) {
        return 0;
    }
    memcpy(out_fn, &sym, sizeof(void *));
    return 1;
}

static void *dlopen_opus(void) {
    static const char *candidates[] = {
#if defined(__APPLE__)
        "/opt/homebrew/lib/libopus.dylib",
        "/usr/local/lib/libopus.dylib",
        "libopus.0.dylib",
        "libopus.dylib",
#else
        "libopus.so.0",
        "libopus.so",
        "/usr/lib/x86_64-linux-gnu/libopus.so.0",
        "/usr/lib/aarch64-linux-gnu/libopus.so.0",
#endif
        NULL
    };
    for (int i = 0; candidates[i] != NULL; i++) {
        void *lib = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
        if (lib != NULL) {
            return lib;
        }
    }
    return NULL;
}

int rhage_opus_probe(void) {
    void *lib = dlopen_opus();
    if (!lib) {
        return 0;
    }
    opus_encoder_create_fn create_fn = NULL;
    opus_encoder_destroy_fn destroy_fn = NULL;
    opus_encode_fn encode_fn = NULL;
    int ok = load_opus_sym(lib, "opus_encoder_create", &create_fn) &&
             load_opus_sym(lib, "opus_encoder_destroy", &destroy_fn) &&
             load_opus_sym(lib, "opus_encode", &encode_fn);
    dlclose(lib);
    return ok ? 1 : 0;
}

RhageOpusHandle *rhage_opus_open(int sample_rate, int channels, int bitrate_bps) {
    if (sample_rate <= 0 || channels <= 0) {
        return NULL;
    }
    void *lib = dlopen_opus();
    if (!lib) {
        return NULL;
    }

    opus_encoder_create_fn create_fn = NULL;
    opus_encoder_destroy_fn destroy_fn = NULL;
    opus_encode_fn encode_fn = NULL;
    opus_encoder_ctl_fn ctl_fn = NULL;
    if (!load_opus_sym(lib, "opus_encoder_create", &create_fn) ||
        !load_opus_sym(lib, "opus_encoder_destroy", &destroy_fn) ||
        !load_opus_sym(lib, "opus_encode", &encode_fn)) {
        dlclose(lib);
        return NULL;
    }
    (void)load_opus_sym(lib, "opus_encoder_ctl", &ctl_fn);

    int err = 0;
    OpusEncoder *enc = create_fn((int32_t)sample_rate, channels, RHAGE_OPUS_APP_LOWDELAY, &err);
    if (!enc || err != 0) {
        dlclose(lib);
        return NULL;
    }
    if (ctl_fn) {
        if (bitrate_bps > 0) {
            (void)ctl_fn(enc, RHAGE_OPUS_SET_BITRATE, (int32_t)bitrate_bps);
        }
        (void)ctl_fn(enc, RHAGE_OPUS_SET_COMPLEXITY, (int32_t)5);
    }

    RhageOpusHandle *h = (RhageOpusHandle *)calloc(1, sizeof(RhageOpusHandle));
    if (!h) {
        destroy_fn(enc);
        dlclose(lib);
        return NULL;
    }
    h->lib = lib;
    h->enc = enc;
    h->destroy_fn = destroy_fn;
    h->encode_fn = encode_fn;
    h->sample_rate = sample_rate;
    h->channels = channels;
    return h;
}

int rhage_opus_encode(
    RhageOpusHandle *h,
    const uint8_t *pcm16,
    int frame_samples_per_ch,
    uint8_t *out,
    int out_cap
) {
    if (!h || !h->enc || !h->encode_fn || !pcm16 || !out ||
        frame_samples_per_ch <= 0 || out_cap <= 0) {
        return -1;
    }
    return (int)h->encode_fn(
        h->enc,
        (const int16_t *)pcm16,
        frame_samples_per_ch,
        (unsigned char *)out,
        (int32_t)out_cap
    );
}

void rhage_opus_close(RhageOpusHandle *h) {
    if (!h) {
        return;
    }
    if (h->enc && h->destroy_fn) {
        h->destroy_fn(h->enc);
    }
    if (h->lib) {
        dlclose(h->lib);
    }
    free(h);
}
