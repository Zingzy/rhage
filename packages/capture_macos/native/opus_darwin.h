#ifndef RHAGE_OPUS_DARWIN_H
#define RHAGE_OPUS_DARWIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RhageOpusHandle RhageOpusHandle;

int32_t rhage_darwin_opus_available(void);
RhageOpusHandle *rhage_darwin_opus_open(int32_t sample_rate, int32_t channels, int32_t bitrate_bps);
int32_t rhage_darwin_opus_encode(
    RhageOpusHandle *h,
    const uint8_t *pcm16_bytes,
    int32_t pcm16_len,
    uint8_t *out,
    int32_t out_cap
);
void rhage_darwin_opus_close(RhageOpusHandle *h);

#ifdef __cplusplus
}
#endif

#endif
