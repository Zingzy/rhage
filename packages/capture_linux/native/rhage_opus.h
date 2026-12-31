#ifndef RHAGE_OPUS_H
#define RHAGE_OPUS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RhageOpusHandle RhageOpusHandle;

int rhage_opus_probe(void);
RhageOpusHandle *rhage_opus_open(int sample_rate, int channels, int bitrate_bps);
int rhage_opus_encode(
    RhageOpusHandle *h,
    const uint8_t *pcm16,
    int frame_samples_per_ch,
    uint8_t *out,
    int out_cap
);
void rhage_opus_close(RhageOpusHandle *h);

#ifdef __cplusplus
}
#endif

#endif
