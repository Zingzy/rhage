#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>

#include "opus_darwin.h"

typedef struct OpusEncoder OpusEncoder;
typedef OpusEncoder *(*opus_encoder_create_fn)(int32_t fs, int channels, int application, int *error);
typedef void (*opus_encoder_destroy_fn)(OpusEncoder *st);
typedef int32_t (*opus_encode_fn)(OpusEncoder *st, const int16_t *pcm, int frame_size, unsigned char *data, int32_t max_data_bytes);
typedef int (*opus_encoder_ctl_fn)(OpusEncoder *st, int request, ...);

static const int RHAGE_OPUS_APP_RESTRICTED_LOWDELAY = 2051;
static const int RHAGE_OPUS_SET_BITRATE = 4002;
static const int RHAGE_OPUS_SET_COMPLEXITY = 4010;

struct RhageOpusHandle {
    void *lib;
    OpusEncoder *enc;
    opus_encoder_destroy_fn destroy_fn;
    opus_encode_fn encode_fn;
    int32_t sample_rate;
    int32_t channels;
};

static void *rhage_opus_dlopen(void) {
    static const char *candidates[] = {
        "/opt/homebrew/lib/libopus.dylib",
        "/usr/local/lib/libopus.dylib",
        "libopus.0.dylib",
        "libopus.dylib",
        NULL
    };
    for (int i = 0; candidates[i] != NULL; i++) {
        void *lib = dlopen(candidates[i], RTLD_NOW | RTLD_LOCAL);
        if (lib != NULL) return lib;
    }
    return NULL;
}

int32_t rhage_darwin_opus_available(void) {
    void *lib = rhage_opus_dlopen();
    if (!lib) return 0;
    void *create_fn = dlsym(lib, "opus_encoder_create");
    void *destroy_fn = dlsym(lib, "opus_encoder_destroy");
    void *encode_fn = dlsym(lib, "opus_encode");
    dlclose(lib);
    return (create_fn && destroy_fn && encode_fn) ? 1 : 0;
}

RhageOpusHandle *rhage_darwin_opus_open(int32_t sample_rate, int32_t channels, int32_t bitrate_bps) {
    if (sample_rate <= 0) sample_rate = 48000;
    if (channels <= 0) channels = 2;
    if (bitrate_bps <= 0) bitrate_bps = 96000;

    void *lib = rhage_opus_dlopen();
    if (!lib) return NULL;

    opus_encoder_create_fn create_fn = (opus_encoder_create_fn)dlsym(lib, "opus_encoder_create");
    opus_encoder_destroy_fn destroy_fn = (opus_encoder_destroy_fn)dlsym(lib, "opus_encoder_destroy");
    opus_encode_fn encode_fn = (opus_encode_fn)dlsym(lib, "opus_encode");
    opus_encoder_ctl_fn ctl_fn = (opus_encoder_ctl_fn)dlsym(lib, "opus_encoder_ctl");
    if (!create_fn || !destroy_fn || !encode_fn) {
        dlclose(lib);
        return NULL;
    }

    int err = 0;
    OpusEncoder *enc = create_fn(sample_rate, channels, RHAGE_OPUS_APP_RESTRICTED_LOWDELAY, &err);
    if (!enc || err != 0) {
        dlclose(lib);
        return NULL;
    }
    if (ctl_fn) {
        (void)ctl_fn(enc, RHAGE_OPUS_SET_BITRATE, bitrate_bps);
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

int32_t rhage_darwin_opus_encode(
    RhageOpusHandle *h,
    const uint8_t *pcm16_bytes,
    int32_t pcm16_len,
    uint8_t *out,
    int32_t out_cap
) {
    if (!h || !h->enc || !h->encode_fn || !pcm16_bytes || !out || pcm16_len <= 0 || out_cap <= 0) {
        return -1;
    }
    int32_t bytes_per_frame = h->channels * 2;
    if (bytes_per_frame <= 0 || (pcm16_len % bytes_per_frame) != 0) {
        return -1;
    }
    int frame_samples_per_ch = pcm16_len / bytes_per_frame;
    return h->encode_fn(h->enc, (const int16_t *)pcm16_bytes, frame_samples_per_ch, out, out_cap);
}

void rhage_darwin_opus_close(RhageOpusHandle *h) {
    if (!h) return;
    if (h->enc && h->destroy_fn) h->destroy_fn(h->enc);
    if (h->lib) dlclose(h->lib);
    free(h);
}
