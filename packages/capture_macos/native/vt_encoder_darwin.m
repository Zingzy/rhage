#import <CoreFoundation/CoreFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "metal_prep_darwin.h"
#include "vt_encoder_darwin.h"

static inline uint64_t monotonic_now_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

@class RhageVTEncoder;

typedef struct VTFrameCallbackCtx {
    void *enc_ptr;
    OSStatus status;
    int32_t dropped;
    int32_t has_output;
    int32_t is_keyframe;
    int32_t out_size;
    uint64_t done_ns;
} VTFrameCallbackCtx;

@interface RhageVTEncoder : NSObject {
@public
    pthread_mutex_t mu;
    VTCompressionSessionRef session;
    CVPixelBufferPoolRef bgra_pool;
    VTFrameCallbackCtx active_ctx;
    int32_t width;
    int32_t height;
    int32_t fps;
    int32_t codec_type;
    int32_t chroma_mode;
    int32_t bitrate_kbps;
    int32_t max_bitrate_kbps;
    int32_t low_latency;
    int32_t using_hw;
    int32_t max_delay_status;
    char encoder_id[128];
    uint64_t frame_count;
    uint8_t *out_buf;
    size_t out_cap;
    size_t out_len;
    uint8_t *scratch_buf;
    size_t scratch_cap;
}
@property (nonatomic, strong) dispatch_semaphore_t frameSem;
@end

@implementation RhageVTEncoder

- (instancetype)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&mu, NULL);
    }
    return self;
}

- (void)dealloc {
    pthread_mutex_lock(&mu);
    if (session) {
        VTCompressionSessionCompleteFrames(session, kCMTimeInvalid);
        VTCompressionSessionInvalidate(session);
        CFRelease(session);
        session = NULL;
    }
    if (bgra_pool) {
        CVPixelBufferPoolRelease(bgra_pool);
        bgra_pool = NULL;
    }
    free(out_buf);
    out_buf = NULL;
    free(scratch_buf);
    scratch_buf = NULL;
    pthread_mutex_unlock(&mu);
    pthread_mutex_destroy(&mu);
}

@end

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t bit_pos;
} VTBitReader;

static uint32_t vt_br_bits(VTBitReader *br, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) {
        size_t byte_i = br->bit_pos >> 3;
        int bit_i = 7 - (int)(br->bit_pos & 7);
        uint32_t b = (byte_i < br->len) ? ((br->buf[byte_i] >> bit_i) & 1u) : 0u;
        v = (v << 1) | b;
        br->bit_pos++;
    }
    return v;
}

static uint32_t vt_br_ue(VTBitReader *br) {
    int zeros = 0;
    while (br->bit_pos < br->len * 8 && vt_br_bits(br, 1) == 0 && zeros < 31) {
        zeros++;
    }
    if (zeros == 0) return 0;
    return ((1u << zeros) - 1u) + vt_br_bits(br, zeros);
}

static int32_t vt_br_se(VTBitReader *br) {
    uint32_t v = vt_br_ue(br);
    return (v & 1u) ? (int32_t)((v + 1u) >> 1) : -(int32_t)(v >> 1);
}

static size_t vt_strip_epb(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    size_t out = 0;
    for (size_t i = 0; i < src_len && out < dst_cap; i++) {
        if (i + 2 < src_len && src[i] == 0 && src[i + 1] == 0 && src[i + 2] == 3) {
            dst[out++] = 0;
            if (out < dst_cap) dst[out++] = 0;
            i += 2;
        } else {
            dst[out++] = src[i];
        }
    }
    return out;
}

static size_t vt_add_epb(const uint8_t *rbsp, size_t rlen, uint8_t *dst, size_t dst_cap) {
    size_t out = 0;
    int zeros = 0;
    for (size_t i = 0; i < rlen; i++) {
        uint8_t b = rbsp[i];
        if (zeros >= 2 && b <= 3) {
            if (out >= dst_cap) return 0;
            dst[out++] = 0x03;
            zeros = 0;
        }
        if (out >= dst_cap) return 0;
        dst[out++] = b;
        zeros = (b == 0) ? (zeros + 1) : 0;
    }
    return out;
}

typedef struct {
    uint8_t *buf;
    size_t cap_bytes;
    size_t bit_pos;
    int overflow;
} VTBitWriter;

static void vt_bw_bit(VTBitWriter *bw, uint32_t bit) {
    size_t byte_i = bw->bit_pos >> 3;
    if (byte_i >= bw->cap_bytes) {
        bw->overflow = 1;
        return;
    }
    int shift = 7 - (int)(bw->bit_pos & 7);
    if ((bw->bit_pos & 7) == 0) {
        bw->buf[byte_i] = 0;
    }
    if (bit & 1u) {
        bw->buf[byte_i] |= (uint8_t)(1u << shift);
    }
    bw->bit_pos++;
}

static void vt_bw_bits(VTBitWriter *bw, uint32_t val, int n) {
    for (int i = n - 1; i >= 0; i--) {
        vt_bw_bit(bw, (val >> i) & 1u);
    }
}

static void vt_bw_ue(VTBitWriter *bw, uint32_t val) {
    uint32_t v = val + 1;
    int bits = 0;
    uint32_t tmp = v;
    while (tmp > 0) {
        bits++;
        tmp >>= 1;
    }
    for (int i = 0; i < bits - 1; i++) {
        vt_bw_bit(bw, 0);
    }
    vt_bw_bits(bw, v, bits);
}

static int vt_skip_h264_sps_to_vui(VTBitReader *br, size_t total_bits, uint32_t *out_max_ref) {
    uint32_t prof = vt_br_bits(br, 8);
    (void)vt_br_bits(br, 8);
    (void)vt_br_bits(br, 8);
    (void)vt_br_ue(br);

    if (prof == 100 || prof == 110 || prof == 122 || prof == 244 ||
        prof == 44 || prof == 83 || prof == 86 || prof == 118 ||
        prof == 128 || prof == 138 || prof == 139 || prof == 134) {
        uint32_t chroma = vt_br_ue(br);
        if (chroma == 3) {
            (void)vt_br_bits(br, 1);
        }
        (void)vt_br_ue(br);
        (void)vt_br_ue(br);
        (void)vt_br_bits(br, 1);
        if (vt_br_bits(br, 1)) {
            int cnt = (chroma == 3) ? 12 : 8;
            for (int i = 0; i < cnt; i++) {
                if (vt_br_bits(br, 1)) {
                    int sz = (i < 6) ? 16 : 64;
                    int last_s = 8, next_s = 8;
                    for (int j = 0; j < sz; j++) {
                        if (next_s != 0) {
                            next_s = (last_s + vt_br_se(br) + 256) % 256;
                        }
                        last_s = (next_s == 0) ? last_s : next_s;
                    }
                }
            }
        }
    }

    (void)vt_br_ue(br);
    uint32_t poc = vt_br_ue(br);
    if (poc == 0) {
        (void)vt_br_ue(br);
    } else if (poc == 1) {
        (void)vt_br_bits(br, 1);
        (void)vt_br_se(br);
        (void)vt_br_se(br);
        uint32_t n_ref = vt_br_ue(br);
        for (uint32_t i = 0; i < n_ref && br->bit_pos < total_bits; i++) {
            (void)vt_br_se(br);
        }
    }
    uint32_t max_ref = vt_br_ue(br);
    if (out_max_ref) *out_max_ref = max_ref;
    (void)vt_br_bits(br, 1);
    (void)vt_br_ue(br);
    (void)vt_br_ue(br);
    if (!vt_br_bits(br, 1)) {
        (void)vt_br_bits(br, 1);
    }
    (void)vt_br_bits(br, 1);
    if (vt_br_bits(br, 1)) {
        (void)vt_br_ue(br);
        (void)vt_br_ue(br);
        (void)vt_br_ue(br);
        (void)vt_br_ue(br);
    }
    return (br->bit_pos < total_bits) ? 1 : 0;
}

size_t vt_patch_h264_sps_zero_reorder(
    const uint8_t *nalu,
    size_t nalu_len,
    uint8_t *out_nalu,
    size_t out_cap
) {
    if (!nalu || nalu_len < 6 || (nalu[0] & 0x1fu) != 7 || out_cap < nalu_len + 16) {
        return 0;
    }
    uint8_t rbsp[256];
    if (nalu_len - 1 > sizeof(rbsp)) {
        return 0;
    }
    size_t rlen = vt_strip_epb(nalu + 1, nalu_len - 1, rbsp, sizeof(rbsp));
    VTBitReader br = { rbsp, rlen, 0 };
    size_t total_bits = rlen * 8;
    uint32_t max_ref = 1;
    if (!vt_skip_h264_sps_to_vui(&br, total_bits, &max_ref)) {
        return 0;
    }

    size_t copy_until_bit = 0;
    int has_vui = (int)vt_br_bits(&br, 1);
    if (has_vui) {
        if (vt_br_bits(&br, 1)) {
            if (vt_br_bits(&br, 8) == 255) {
                br.bit_pos += 32;
            }
        }
        if (vt_br_bits(&br, 1)) {
            (void)vt_br_bits(&br, 1);
        }
        if (vt_br_bits(&br, 1)) {
            br.bit_pos += 4;
            if (vt_br_bits(&br, 1)) {
                br.bit_pos += 24;
            }
        }
        if (vt_br_bits(&br, 1)) {
            (void)vt_br_ue(&br);
            (void)vt_br_ue(&br);
        }
        if (vt_br_bits(&br, 1)) {
            br.bit_pos += 65;
        }
        if (br.bit_pos + 4 > total_bits) return 0;
        if (vt_br_bits(&br, 1)) return 0;
        if (vt_br_bits(&br, 1)) return 0;
        (void)vt_br_bits(&br, 1);
        copy_until_bit = br.bit_pos;
        if (vt_br_bits(&br, 1)) return 0;
    } else {
        copy_until_bit = br.bit_pos - 1;
    }

    uint8_t new_rbsp[288];
    VTBitWriter bw = { new_rbsp, sizeof(new_rbsp), 0, 0 };
    for (size_t i = 0; i < copy_until_bit; i++) {
        uint32_t b = (rbsp[i >> 3] >> (7 - (int)(i & 7))) & 1u;
        vt_bw_bit(&bw, b);
    }
    if (!has_vui) {
        vt_bw_bit(&bw, 1);
        vt_bw_bits(&bw, 0, 8);
    }
    vt_bw_bit(&bw, 1);
    vt_bw_bit(&bw, 1);
    vt_bw_ue(&bw, 0);
    vt_bw_ue(&bw, 0);
    vt_bw_ue(&bw, 11);
    vt_bw_ue(&bw, 11);
    vt_bw_ue(&bw, 0);
    vt_bw_ue(&bw, (max_ref > 0) ? max_ref : 1);
    vt_bw_bit(&bw, 1);
    while ((bw.bit_pos & 7) != 0) {
        vt_bw_bit(&bw, 0);
    }
    if (bw.overflow) return 0;

    out_nalu[0] = nalu[0];
    size_t epb_len = vt_add_epb(new_rbsp, bw.bit_pos >> 3, out_nalu + 1, out_cap - 1);
    if (epb_len == 0) return 0;
    return 1 + epb_len;
}

static size_t vt_next_start_code(const uint8_t *buf, size_t len, size_t start, size_t *out_sc_len) {
    for (size_t i = start; i + 3 <= len; i++) {
        if (buf[i] == 0 && buf[i + 1] == 0) {
            if (buf[i + 2] == 1) {
                if (out_sc_len) *out_sc_len = 3;
                return i;
            }
            if (i + 4 <= len && buf[i + 2] == 0 && buf[i + 3] == 1) {
                if (out_sc_len) *out_sc_len = 4;
                return i;
            }
        }
    }
    if (out_sc_len) *out_sc_len = 0;
    return len;
}

static void vt_parse_h264_sps(const uint8_t *nalu, size_t len, int32_t *out_profile, int32_t *out_chroma) {
    if (!nalu || len < 4) return;
    uint8_t rbsp[256];
    size_t rlen = vt_strip_epb(nalu + 1, len - 1, rbsp, sizeof(rbsp));
    VTBitReader br = { rbsp, rlen, 0 };
    uint32_t profile_idc = vt_br_bits(&br, 8);
    (void)vt_br_bits(&br, 8);
    (void)vt_br_bits(&br, 8);
    (void)vt_br_ue(&br);
    int32_t chroma_idc = 1;
    if (profile_idc == 100 || profile_idc == 110 || profile_idc == 122 || profile_idc == 244 ||
        profile_idc == 44 || profile_idc == 83 || profile_idc == 86 || profile_idc == 118 || profile_idc == 128) {
        chroma_idc = (int32_t)vt_br_ue(&br);
    }
    if (out_profile) *out_profile = (int32_t)profile_idc;
    if (out_chroma) *out_chroma = chroma_idc;
}

static void vt_parse_hevc_sps(const uint8_t *nalu, size_t len, int32_t *out_profile, int32_t *out_chroma) {
    if (!nalu || len < 16) return;
    uint8_t rbsp[256];
    size_t rlen = vt_strip_epb(nalu + 2, len - 2, rbsp, sizeof(rbsp));
    VTBitReader br = { rbsp, rlen, 0 };
    (void)vt_br_bits(&br, 4);
    uint32_t max_sub = vt_br_bits(&br, 3);
    (void)vt_br_bits(&br, 1);
    (void)vt_br_bits(&br, 2);
    (void)vt_br_bits(&br, 1);
    uint32_t profile_idc = vt_br_bits(&br, 5);
    br.bit_pos += 32 + 48 + 8;
    uint32_t sl_prof[8] = {0}, sl_lvl[8] = {0};
    for (uint32_t i = 0; i < max_sub && i < 8; i++) {
        sl_prof[i] = vt_br_bits(&br, 1);
        sl_lvl[i] = vt_br_bits(&br, 1);
    }
    if (max_sub > 0) {
        for (uint32_t i = max_sub; i < 8; i++) br.bit_pos += 2;
    }
    for (uint32_t i = 0; i < max_sub && i < 8; i++) {
        if (sl_prof[i]) br.bit_pos += 88;
        if (sl_lvl[i]) br.bit_pos += 8;
    }
    (void)vt_br_ue(&br);
    int32_t chroma_idc = (int32_t)vt_br_ue(&br);
    if (out_profile) *out_profile = (int32_t)profile_idc;
    if (out_chroma) *out_chroma = chroma_idc;
}

int32_t vt_h264_sps_zero_reorder_info(
    const uint8_t *annexb,
    size_t annexb_len,
    int32_t *out_has_restriction,
    int32_t *out_max_reorder_frames
) {
    if (out_has_restriction) *out_has_restriction = 0;
    if (out_max_reorder_frames) *out_max_reorder_frames = -1;
    if (!annexb || annexb_len < 8) return 0;

    size_t sc_len = 0;
    size_t pos = vt_next_start_code(annexb, annexb_len, 0, &sc_len);
    while (pos < annexb_len) {
        size_t nalu_start = pos + sc_len;
        size_t next_sc_len = 0;
        size_t next_pos = vt_next_start_code(annexb, annexb_len, nalu_start, &next_sc_len);
        size_t nalu_len = next_pos - nalu_start;
        if (nalu_len >= 6 && (annexb[nalu_start] & 0x1fu) == 7) {
            uint8_t rbsp[256];
            if (nalu_len - 1 > sizeof(rbsp)) return 0;
            size_t rlen = vt_strip_epb(annexb + nalu_start + 1, nalu_len - 1, rbsp, sizeof(rbsp));
            VTBitReader br = { rbsp, rlen, 0 };
            size_t total_bits = rlen * 8;
            if (!vt_skip_h264_sps_to_vui(&br, total_bits, NULL)) return 0;
            if (!vt_br_bits(&br, 1)) return 1;
            if (vt_br_bits(&br, 1)) {
                if (vt_br_bits(&br, 8) == 255) br.bit_pos += 32;
            }
            if (vt_br_bits(&br, 1)) (void)vt_br_bits(&br, 1);
            if (vt_br_bits(&br, 1)) {
                br.bit_pos += 4;
                if (vt_br_bits(&br, 1)) br.bit_pos += 24;
            }
            if (vt_br_bits(&br, 1)) {
                (void)vt_br_ue(&br);
                (void)vt_br_ue(&br);
            }
            if (vt_br_bits(&br, 1)) br.bit_pos += 65;
            if (vt_br_bits(&br, 1)) return 1;
            if (vt_br_bits(&br, 1)) return 1;
            (void)vt_br_bits(&br, 1);
            if (vt_br_bits(&br, 1)) {
                if (out_has_restriction) *out_has_restriction = 1;
                (void)vt_br_bits(&br, 1);
                (void)vt_br_ue(&br);
                (void)vt_br_ue(&br);
                (void)vt_br_ue(&br);
                (void)vt_br_ue(&br);
                int32_t reorder = (int32_t)vt_br_ue(&br);
                if (out_max_reorder_frames) *out_max_reorder_frames = reorder;
            }
            return 1;
        }
        pos = next_pos;
        sc_len = next_sc_len;
    }
    return 0;
}

int32_t vt_find_sps_chroma_idc(
    const uint8_t *annexb,
    size_t annexb_len,
    int32_t codec_type,
    int32_t *out_profile_idc,
    int32_t *out_chroma_idc
) {
    if (out_profile_idc) *out_profile_idc = -1;
    if (out_chroma_idc) *out_chroma_idc = -1;
    if (!annexb || annexb_len < 6) return 0;

    size_t sc_len = 0;
    size_t pos = vt_next_start_code(annexb, annexb_len, 0, &sc_len);
    while (pos < annexb_len) {
        size_t nalu_start = pos + sc_len;
        size_t next_sc_len = 0;
        size_t next_pos = vt_next_start_code(annexb, annexb_len, nalu_start, &next_sc_len);
        size_t nalu_len = next_pos - nalu_start;
        if (codec_type == VT_CODEC_HEVC) {
            if (nalu_len >= 16 && ((annexb[nalu_start] >> 1) & 0x3fu) == 33) {
                vt_parse_hevc_sps(annexb + nalu_start, nalu_len, out_profile_idc, out_chroma_idc);
                return 1;
            }
        } else {
            if (nalu_len >= 4 && (annexb[nalu_start] & 0x1fu) == 7) {
                vt_parse_h264_sps(annexb + nalu_start, nalu_len, out_profile_idc, out_chroma_idc);
                return 1;
            }
        }
        pos = next_pos;
        sc_len = next_sc_len;
    }
    return 0;
}

static int ensure_buffer_cap(uint8_t **buf, size_t *cap, size_t need) {
    if (need <= *cap) return 1;
    size_t next = (*cap == 0) ? 65536 : *cap;
    while (next < need) next *= 2;
    uint8_t *grown = (uint8_t *)realloc(*buf, next);
    if (!grown) return 0;
    *buf = grown;
    *cap = next;
    return 1;
}

static int append_annexb_nalu(RhageVTEncoder *enc, const uint8_t *nalu, size_t nalu_len) {
    if (!nalu || nalu_len == 0) return 1;
    size_t need = enc->out_len + 4 + nalu_len;
    if (!ensure_buffer_cap(&enc->out_buf, &enc->out_cap, need)) return 0;
    uint8_t *dst = enc->out_buf + enc->out_len;
    dst[0] = 0x00;
    dst[1] = 0x00;
    dst[2] = 0x00;
    dst[3] = 0x01;
    memcpy(dst + 4, nalu, nalu_len);
    enc->out_len = need;
    return 1;
}

static uint32_t read_be_uint(const uint8_t *p, int len) {
    uint32_t v = 0;
    for (int i = 0; i < len; i++) {
        v = (v << 8) | (uint32_t)p[i];
    }
    return v;
}

static void vt_output_callback(
    void *outputCallbackRefCon,
    void *sourceFrameRefCon,
    OSStatus status,
    VTEncodeInfoFlags infoFlags,
    CMSampleBufferRef sampleBuffer
) {
    (void)outputCallbackRefCon;
    VTFrameCallbackCtx *ctx = (VTFrameCallbackCtx *)sourceFrameRefCon;
    if (!ctx || !ctx->enc_ptr) return;
    RhageVTEncoder *enc = (__bridge RhageVTEncoder *)ctx->enc_ptr;

    if (status != noErr) {
        ctx->status = status;
        ctx->done_ns = monotonic_now_ns();
        if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
        return;
    }
    if ((infoFlags & kVTEncodeInfo_FrameDropped) != 0 || sampleBuffer == NULL) {
        ctx->dropped = 1;
        ctx->done_ns = monotonic_now_ns();
        if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
        return;
    }
    if (!CMSampleBufferDataIsReady(sampleBuffer)) {
        ctx->status = kCMSampleBufferError_RequiredParameterMissing;
        ctx->done_ns = monotonic_now_ns();
        if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
        return;
    }

    int32_t is_keyframe = 1;
    CFArrayRef attachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, false);
    if (attachments != NULL && CFArrayGetCount(attachments) > 0) {
        CFDictionaryRef dict = (CFDictionaryRef)CFArrayGetValueAtIndex(attachments, 0);
        if (dict != NULL) {
            CFBooleanRef notSync = (CFBooleanRef)CFDictionaryGetValue(dict, kCMSampleAttachmentKey_NotSync);
            if (notSync != NULL && CFBooleanGetValue(notSync)) {
                is_keyframe = 0;
            }
        }
    }

    enc->out_len = 0;
    CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sampleBuffer);
    int nal_hdr_len = 4;
    if (fmt != NULL) {
        size_t param_count = 0;
        if (enc->codec_type == VT_CODEC_HEVC) {
            if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 0, NULL, NULL, &param_count, &nal_hdr_len) != noErr) {
                nal_hdr_len = 4;
                param_count = 0;
            }
            if (is_keyframe && param_count > 0) {
                for (size_t i = 0; i < param_count; i++) {
                    const uint8_t *param_ptr = NULL;
                    size_t param_size = 0;
                    if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, i, &param_ptr, &param_size, NULL, NULL) == noErr) {
                        if (!append_annexb_nalu(enc, param_ptr, param_size)) {
                            ctx->status = memFullErr;
                            ctx->done_ns = monotonic_now_ns();
                            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
                            return;
                        }
                    }
                }
            }
        } else {
            if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, NULL, NULL, &param_count, &nal_hdr_len) != noErr) {
                nal_hdr_len = 4;
                param_count = 0;
            }
            if (is_keyframe && param_count > 0) {
                for (size_t i = 0; i < param_count; i++) {
                    const uint8_t *param_ptr = NULL;
                    size_t param_size = 0;
                    if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, i, &param_ptr, &param_size, NULL, NULL) == noErr) {
                        uint8_t patched_sps[320];
                        if (param_ptr && param_size > 0 && (param_ptr[0] & 0x1fu) == 7) {
                            size_t patched_len = vt_patch_h264_sps_zero_reorder(
                                param_ptr, param_size, patched_sps, sizeof(patched_sps)
                            );
                            if (patched_len > 0) {
                                param_ptr = patched_sps;
                                param_size = patched_len;
                            }
                        }
                        if (!append_annexb_nalu(enc, param_ptr, param_size)) {
                            ctx->status = memFullErr;
                            ctx->done_ns = monotonic_now_ns();
                            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
                            return;
                        }
                    }
                }
            }
        }
    }
    if (nal_hdr_len != 1 && nal_hdr_len != 2 && nal_hdr_len != 4) {
        nal_hdr_len = 4;
    }

    CMBlockBufferRef block_buf = CMSampleBufferGetDataBuffer(sampleBuffer);
    if (block_buf == NULL) {
        ctx->status = kCMSampleBufferError_RequiredParameterMissing;
        ctx->done_ns = monotonic_now_ns();
        if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
        return;
    }

    size_t total_len = CMBlockBufferGetDataLength(block_buf);
    if (total_len == 0) {
        ctx->dropped = 1;
        ctx->done_ns = monotonic_now_ns();
        if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
        return;
    }

    const uint8_t *data_ptr = NULL;
    if (CMBlockBufferIsRangeContiguous(block_buf, 0, total_len)) {
        size_t len_at_offset = 0;
        char *raw_ptr = NULL;
        OSStatus bp = CMBlockBufferGetDataPointer(block_buf, 0, &len_at_offset, &total_len, &raw_ptr);
        if (bp != noErr || raw_ptr == NULL || len_at_offset < total_len) {
            ctx->status = (bp != noErr) ? bp : kCMBlockBufferBadLengthParameterErr;
            ctx->done_ns = monotonic_now_ns();
            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
            return;
        }
        data_ptr = (const uint8_t *)raw_ptr;
    } else {
        if (!ensure_buffer_cap(&enc->scratch_buf, &enc->scratch_cap, total_len)) {
            ctx->status = memFullErr;
            ctx->done_ns = monotonic_now_ns();
            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
            return;
        }
        OSStatus cp = CMBlockBufferCopyDataBytes(block_buf, 0, total_len, enc->scratch_buf);
        if (cp != noErr) {
            ctx->status = cp;
            ctx->done_ns = monotonic_now_ns();
            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
            return;
        }
        data_ptr = enc->scratch_buf;
    }

    size_t pos = 0;
    while (pos + (size_t)nal_hdr_len <= total_len) {
        uint32_t nalu_len = read_be_uint(data_ptr + pos, nal_hdr_len);
        pos += (size_t)nal_hdr_len;
        if (nalu_len == 0) continue;
        if (pos + (size_t)nalu_len > total_len) {
            ctx->status = kCMBlockBufferBadLengthParameterErr;
            ctx->done_ns = monotonic_now_ns();
            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
            return;
        }
        if (!append_annexb_nalu(enc, data_ptr + pos, (size_t)nalu_len)) {
            ctx->status = memFullErr;
            ctx->done_ns = monotonic_now_ns();
            if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
            return;
        }
        pos += (size_t)nalu_len;
    }

    ctx->status = noErr;
    ctx->has_output = (enc->out_len > 0) ? 1 : 0;
    ctx->is_keyframe = is_keyframe;
    ctx->out_size = (int32_t)enc->out_len;
    ctx->done_ns = monotonic_now_ns();
    if (enc.frameSem) dispatch_semaphore_signal(enc.frameSem);
}

static OSStatus set_cf_int32(VTCompressionSessionRef session, CFStringRef key, int32_t val) {
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &val);
    if (!num) return memFullErr;
    OSStatus s = VTSessionSetProperty(session, key, num);
    CFRelease(num);
    return s;
}

static OSStatus set_cf_float64(VTCompressionSessionRef session, CFStringRef key, double val) {
    CFNumberRef num = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat64Type, &val);
    if (!num) return memFullErr;
    OSStatus s = VTSessionSetProperty(session, key, num);
    CFRelease(num);
    return s;
}

static OSStatus apply_rate_properties(
    VTCompressionSessionRef session,
    int32_t bitrate_kbps,
    int32_t max_bitrate_kbps,
    float quality
) {
    OSStatus err = noErr;
    if (bitrate_kbps > 0) {
        int32_t bps = bitrate_kbps * 1000;
        CFNumberRef avg_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &bps);
        if (avg_num) {
            OSStatus s = VTSessionSetProperty(session, kVTCompressionPropertyKey_AverageBitRate, avg_num);
            CFRelease(avg_num);
            if (s != noErr && s != kVTPropertyNotSupportedErr) err = s;
        }
        int32_t cap_kbps = max_bitrate_kbps > 0 ? max_bitrate_kbps : (bitrate_kbps * 3) / 2;
        if (cap_kbps < bitrate_kbps) cap_kbps = bitrate_kbps;
        double bytes_per_sec = ((double)cap_kbps * 1000.0) / 8.0;
        double window_sec = 1.0;
        CFNumberRef n_bytes = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat64Type, &bytes_per_sec);
        CFNumberRef n_secs = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat64Type, &window_sec);
        if (n_bytes && n_secs) {
            const void *vals[2] = { n_bytes, n_secs };
            CFArrayRef limits = CFArrayCreate(kCFAllocatorDefault, vals, 2, &kCFTypeArrayCallBacks);
            if (limits) {
                (void)VTSessionSetProperty(session, kVTCompressionPropertyKey_DataRateLimits, limits);
                CFRelease(limits);
            }
        }
        if (n_bytes) CFRelease(n_bytes);
        if (n_secs) CFRelease(n_secs);
    }
    if (quality > 0.0f && quality <= 1.0f && bitrate_kbps <= 0) {
        CFNumberRef q_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberFloat32Type, &quality);
        if (q_num) {
            OSStatus s = VTSessionSetProperty(session, kVTCompressionPropertyKey_Quality, q_num);
            CFRelease(q_num);
            if (s != noErr && s != kVTPropertyNotSupportedErr) err = s;
        }
    }
    return err;
}

static CVPixelBufferPoolRef create_iosurface_pool(int32_t width, int32_t height, OSType fmt) {
    int32_t align = 64;
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 6, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    if (!attrs) return NULL;
    CFNumberRef cf_fmt = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fmt);
    CFNumberRef cf_w = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &width);
    CFNumberRef cf_h = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &height);
    CFNumberRef cf_align = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &align);
    CFDictionaryRef io_props = CFDictionaryCreate(
        kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    CFDictionarySetValue(attrs, kCVPixelBufferPixelFormatTypeKey, cf_fmt);
    CFDictionarySetValue(attrs, kCVPixelBufferWidthKey, cf_w);
    CFDictionarySetValue(attrs, kCVPixelBufferHeightKey, cf_h);
    CFDictionarySetValue(attrs, kCVPixelBufferBytesPerRowAlignmentKey, cf_align);
    CFDictionarySetValue(attrs, kCVPixelBufferIOSurfacePropertiesKey, io_props);
    CFDictionarySetValue(attrs, kCVPixelBufferMetalCompatibilityKey, kCFBooleanTrue);

    CVPixelBufferPoolRef pool = NULL;
    CVPixelBufferPoolCreate(kCFAllocatorDefault, NULL, attrs, &pool);

    CFRelease(cf_fmt);
    CFRelease(cf_w);
    CFRelease(cf_h);
    CFRelease(cf_align);
    CFRelease(io_props);
    CFRelease(attrs);
    return pool;
}

static CFStringRef select_profile_level(int32_t codec_type, int32_t chroma_mode) {
    if (codec_type == VT_CODEC_HEVC) {
        if (chroma_mode == VT_CHROMA_444) return CFSTR("HEVC_Main444_AutoLevel");
        return kVTProfileLevel_HEVC_Main_AutoLevel;
    }
    if (chroma_mode == VT_CHROMA_444) return CFSTR("H264_High444Predictive_AutoLevel");
    return kVTProfileLevel_H264_High_AutoLevel;
}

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
) {
    if (out_status) *out_status = noErr;
    if (width <= 0 || height <= 0) {
        if (out_status) *out_status = paramErr;
        return NULL;
    }
    if (fps <= 0) fps = 60;
    if (bitrate_kbps <= 0) bitrate_kbps = 8000;

    @autoreleasepool {
        RhageVTEncoder *enc = [[RhageVTEncoder alloc] init];
        if (!enc) {
            if (out_status) *out_status = memFullErr;
            return NULL;
        }
        enc->width = width;
        enc->height = height;
        enc->fps = fps;
        enc->codec_type = (codec_type == VT_CODEC_HEVC) ? VT_CODEC_HEVC : VT_CODEC_H264;
        enc->chroma_mode = (chroma_mode == VT_CHROMA_444) ? VT_CHROMA_444 : VT_CHROMA_420;
        enc->bitrate_kbps = bitrate_kbps;
        enc->max_bitrate_kbps = max_bitrate_kbps;
        enc->low_latency = low_latency ? 1 : 0;
        enc.frameSem = dispatch_semaphore_create(0);

        CMVideoCodecType cm_codec = (enc->codec_type == VT_CODEC_HEVC)
            ? kCMVideoCodecType_HEVC
            : kCMVideoCodecType_H264;

        CFMutableDictionaryRef spec = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        );
        CFDictionarySetValue(spec, kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
        CFDictionarySetValue(spec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);

        int32_t required_hw_succeeded = 0;
        OSStatus status = VTCompressionSessionCreate(
            kCFAllocatorDefault,
            width,
            height,
            cm_codec,
            spec,
            NULL,
            kCFAllocatorDefault,
            vt_output_callback,
            (__bridge void *)enc,
            &enc->session
        );
        if (status == noErr) {
            required_hw_succeeded = 1;
        } else {
            CFDictionaryRemoveValue(spec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder);
            status = VTCompressionSessionCreate(
                kCFAllocatorDefault,
                width,
                height,
                cm_codec,
                spec,
                NULL,
                kCFAllocatorDefault,
                vt_output_callback,
                (__bridge void *)enc,
                &enc->session
            );
        }
        CFRelease(spec);

        if (status != noErr || enc->session == NULL) {
            if (out_status) *out_status = (int32_t)status;
            return NULL;
        }

        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_AllowTemporalCompression, kCFBooleanTrue);
        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_MaximizePowerEfficiency, kCFBooleanFalse);

        CFStringRef prof = select_profile_level(enc->codec_type, enc->chroma_mode);
        OSStatus prof_status = VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_ProfileLevel, prof);
        if (enc->chroma_mode == VT_CHROMA_444 && prof_status != noErr) {
            if (out_status) *out_status = (int32_t)prof_status;
            return NULL;
        }
        if (enc->codec_type == VT_CODEC_H264) {
            VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_H264EntropyMode, kVTH264EntropyMode_CABAC);
        }
        if (enc->low_latency) {
            if (@available(macOS 11.0, *)) {
                VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_PrioritizeEncodingSpeedOverQuality, kCFBooleanTrue);
            }
        }

        set_cf_int32(enc->session, kVTCompressionPropertyKey_MaxKeyFrameInterval, 0);
        set_cf_float64(enc->session, kVTCompressionPropertyKey_MaxKeyFrameIntervalDuration, 0.0);
        set_cf_int32(enc->session, kVTCompressionPropertyKey_ExpectedFrameRate, fps);
        enc->max_delay_status = (int32_t)set_cf_int32(enc->session, kVTCompressionPropertyKey_MaxFrameDelayCount, 0);

        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2);
        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_TransferFunction, kCVImageBufferTransferFunction_ITU_R_709_2);
        VTSessionSetProperty(enc->session, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2);

        apply_rate_properties(enc->session, bitrate_kbps, max_bitrate_kbps, 0.0f);

        status = VTCompressionSessionPrepareToEncodeFrames(enc->session);
        if (status != noErr) {
            if (out_status) *out_status = (int32_t)status;
            return NULL;
        }

        enc->using_hw = required_hw_succeeded;
        CFBooleanRef hw_used = NULL;
        if (VTSessionCopyProperty(
                enc->session,
                kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder,
                kCFAllocatorDefault,
                &hw_used) == noErr && hw_used != NULL) {
            enc->using_hw = CFBooleanGetValue(hw_used) ? 1 : 0;
            CFRelease(hw_used);
        }

        CFStringRef enc_id = NULL;
        if (VTSessionCopyProperty(
                enc->session,
                kVTCompressionPropertyKey_EncoderID,
                kCFAllocatorDefault,
                &enc_id) == noErr && enc_id != NULL) {
            CFStringGetCString(enc_id, enc->encoder_id, (CFIndex)sizeof(enc->encoder_id), kCFStringEncodingUTF8);
            CFRelease(enc_id);
            if (strstr(enc->encoder_id, ".ave.") != NULL || strstr(enc->encoder_id, ".gva.") != NULL) {
                enc->using_hw = 1;
            }
        }

        return (VTEncoderHandle *)CFBridgingRetain(enc);
    }
}

@interface RhageVTProbeCtx : NSObject {
@public
    int32_t is_hevc;
    OSStatus status;
    uint8_t sps[256];
    size_t sps_len;
}
@property (nonatomic, strong) dispatch_semaphore_t sem;
@end

@implementation RhageVTProbeCtx
@end

static void vt_probe_cb(
    void *ref,
    void *fref,
    OSStatus status,
    VTEncodeInfoFlags flags,
    CMSampleBufferRef sbuf
) {
    (void)ref;
    (void)flags;
    RhageVTProbeCtx *ctx = (__bridge RhageVTProbeCtx *)fref;
    if (!ctx) return;
    ctx->status = status;
    if (status == noErr && sbuf) {
        CMFormatDescriptionRef fmt = CMSampleBufferGetFormatDescription(sbuf);
        if (fmt) {
            const uint8_t *p = NULL;
            size_t sz = 0;
            if (ctx->is_hevc) {
                if (CMVideoFormatDescriptionGetHEVCParameterSetAtIndex(fmt, 1, &p, &sz, NULL, NULL) == noErr &&
                    p && sz < sizeof(ctx->sps)) {
                    memcpy(ctx->sps, p, sz);
                    ctx->sps_len = sz;
                }
            } else {
                if (CMVideoFormatDescriptionGetH264ParameterSetAtIndex(fmt, 0, &p, &sz, NULL, NULL) == noErr &&
                    p && sz < sizeof(ctx->sps)) {
                    memcpy(ctx->sps, p, sz);
                    ctx->sps_len = sz;
                }
            }
        }
    }
    if (ctx.sem) dispatch_semaphore_signal(ctx.sem);
}

void vt_probe_chroma444(int32_t codec_type, VTChroma444ProbeResult *out) {
    OSType fmt = (codec_type == VT_CODEC_HEVC)
        ? kCVPixelFormatType_444YpCbCr8BiPlanarFullRange
        : kCVPixelFormatType_32BGRA;
    vt_probe_chroma444_fmt(codec_type, (uint32_t)fmt, out);
}

void vt_probe_chroma444_fmt(int32_t codec_type, uint32_t pixel_format, VTChroma444ProbeResult *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->sps_profile_idc = -1;
    out->sps_chroma_idc = -1;

    @autoreleasepool {
        int32_t is_hevc = (codec_type == VT_CODEC_HEVC) ? 1 : 0;
        CMVideoCodecType cm_codec = is_hevc ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;

        CFMutableDictionaryRef spec = CFDictionaryCreateMutable(
            kCFAllocatorDefault, 3, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        );
        CFDictionarySetValue(spec, kVTVideoEncoderSpecification_EnableHardwareAcceleratedVideoEncoder, kCFBooleanTrue);
        CFDictionarySetValue(spec, kVTVideoEncoderSpecification_RequireHardwareAcceleratedVideoEncoder, kCFBooleanTrue);

        VTCompressionSessionRef sess = NULL;
        OSStatus st = VTCompressionSessionCreate(
            kCFAllocatorDefault, 1920, 1080, cm_codec, spec, NULL, kCFAllocatorDefault, vt_probe_cb, NULL, &sess
        );
        CFRelease(spec);
        out->create_status = (int32_t)st;
        if (st != noErr || !sess) return;

        VTSessionSetProperty(sess, kVTCompressionPropertyKey_RealTime, kCFBooleanTrue);
        VTSessionSetProperty(sess, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse);
        set_cf_int32(sess, kVTCompressionPropertyKey_ExpectedFrameRate, 120);
        out->max_delay_status = (int32_t)set_cf_int32(sess, kVTCompressionPropertyKey_MaxFrameDelayCount, 0);

        CFStringRef prof = select_profile_level(codec_type, VT_CHROMA_444);
        out->profile_status = (int32_t)VTSessionSetProperty(sess, kVTCompressionPropertyKey_ProfileLevel, prof);
        out->prepare_status = (int32_t)VTCompressionSessionPrepareToEncodeFrames(sess);

        CFBooleanRef hw_used = NULL;
        if (VTSessionCopyProperty(
                sess, kVTCompressionPropertyKey_UsingHardwareAcceleratedVideoEncoder, kCFAllocatorDefault, &hw_used
            ) == noErr && hw_used) {
            out->using_hw = CFBooleanGetValue(hw_used) ? 1 : 0;
            CFRelease(hw_used);
        }
        CFStringRef enc_id = NULL;
        if (VTSessionCopyProperty(sess, kVTCompressionPropertyKey_EncoderID, kCFAllocatorDefault, &enc_id) == noErr && enc_id) {
            CFStringGetCString(enc_id, out->encoder_id, (CFIndex)sizeof(out->encoder_id), kCFStringEncodingUTF8);
            CFRelease(enc_id);
            if (strstr(out->encoder_id, ".ave.") != NULL || strstr(out->encoder_id, ".gva.") != NULL) {
                out->using_hw = 1;
            }
        }

        if (out->profile_status == noErr && out->prepare_status == noErr) {
            OSType fmt = (pixel_format != 0) ? (OSType)pixel_format : kCVPixelFormatType_32BGRA;
            CVPixelBufferPoolRef pool = create_iosurface_pool(1920, 1080, fmt);
            CVPixelBufferRef pb = NULL;
            if (pool && CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pb) == kCVReturnSuccess && pb) {
                CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
                CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
                CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
                RhageVTProbeCtx *ctx = [[RhageVTProbeCtx alloc] init];
                ctx.sem = dispatch_semaphore_create(0);
                ctx->is_hevc = is_hevc;
                OSStatus eSt = VTCompressionSessionEncodeFrame(
                    sess, pb, CMTimeMake(0, 1000000), CMTimeMake(8333, 1000000), NULL, (__bridge void *)ctx, NULL
                );
                if (eSt == noErr) {
                    if (dispatch_semaphore_wait(ctx.sem, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) != 0) {
                        VTCompressionSessionCompleteFrames(sess, kCMTimeInvalid);
                    }
                    out->encode_status = (int32_t)ctx->status;
                    if (ctx->status == noErr && ctx->sps_len > 0) {
                        if (is_hevc) {
                            vt_parse_hevc_sps(ctx->sps, ctx->sps_len, &out->sps_profile_idc, &out->sps_chroma_idc);
                        } else {
                            vt_parse_h264_sps(ctx->sps, ctx->sps_len, &out->sps_profile_idc, &out->sps_chroma_idc);
                        }
                    }
                } else {
                    out->encode_status = (int32_t)eSt;
                }
                VTCompressionSessionInvalidate(sess);
                CFRelease(sess);
                sess = NULL;
                CVPixelBufferRelease(pb);
            } else {
                out->encode_status = kCVReturnInvalidPixelFormat;
            }
            if (pool) CVPixelBufferPoolRelease(pool);
        }

        if (sess) {
            VTCompressionSessionInvalidate(sess);
            CFRelease(sess);
        }
    }
}

void vt_encoder_destroy(VTEncoderHandle *enc) {
    if (!enc) return;
    @autoreleasepool {
        RhageVTEncoder *e = CFBridgingRelease(enc);
        (void)e;
    }
}

int32_t vt_encoder_using_hardware(VTEncoderHandle *enc) {
    if (!enc) return 0;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    return e->using_hw;
}

int32_t vt_encoder_codec_type(VTEncoderHandle *enc) {
    if (!enc) return VT_CODEC_H264;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    return e->codec_type;
}

int32_t vt_encoder_chroma_mode(VTEncoderHandle *enc) {
    if (!enc) return VT_CHROMA_420;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    return e->chroma_mode;
}

int32_t vt_encoder_max_delay_status(VTEncoderHandle *enc) {
    if (!enc) return paramErr;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    return e->max_delay_status;
}

const char *vt_encoder_id(VTEncoderHandle *enc) {
    if (!enc) return "";
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    return e->encoder_id;
}

int32_t vt_encoder_copy_id(VTEncoderHandle *enc, char *out_buf, int32_t out_cap) {
    if (!enc || !out_buf || out_cap <= 0) return 0;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    size_t len = strlen(e->encoder_id);
    if (len >= (size_t)out_cap) len = (size_t)out_cap - 1;
    memcpy(out_buf, e->encoder_id, len);
    out_buf[len] = '\0';
    return (int32_t)len;
}

int32_t vt_encoder_update_rate(
    VTEncoderHandle *enc,
    int32_t bitrate_kbps,
    int32_t max_bitrate_kbps,
    float quality
) {
    if (!enc) return paramErr;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    pthread_mutex_lock(&e->mu);
    if (!e->session) {
        pthread_mutex_unlock(&e->mu);
        return paramErr;
    }
    OSStatus err = apply_rate_properties(e->session, bitrate_kbps, max_bitrate_kbps, quality);
    if (err == noErr && bitrate_kbps > 0) {
        e->bitrate_kbps = bitrate_kbps;
        e->max_bitrate_kbps = max_bitrate_kbps;
    }
    pthread_mutex_unlock(&e->mu);
    return (int32_t)err;
}

static int32_t vt_encode_pb_locked(
    RhageVTEncoder *e,
    void *cv_pixel_buffer,
    uint64_t pts_us,
    int32_t force_idr,
    VTEncodedOutput *out
) {
    memset(out, 0, sizeof(*out));
    if (!e->session) {
        out->status = paramErr;
        return paramErr;
    }

    CVPixelBufferRef pb = (CVPixelBufferRef)cv_pixel_buffer;
    uint64_t t0_ns = monotonic_now_ns();

    int64_t pts_val = (pts_us > 0) ? (int64_t)pts_us : (int64_t)(e->frame_count * (1000000ULL / (uint64_t)e->fps));
    CMTime pts = CMTimeMake(pts_val, 1000000);
    CMTime duration = CMTimeMake(1000000 / e->fps, 1000000);

    CFDictionaryRef frame_props = NULL;
    if (force_idr || e->frame_count == 0) {
        const void *keys[1] = { kVTEncodeFrameOptionKey_ForceKeyFrame };
        const void *vals[1] = { kCFBooleanTrue };
        frame_props = CFDictionaryCreate(
            kCFAllocatorDefault, keys, vals, 1,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        );
    }

    memset(&e->active_ctx, 0, sizeof(e->active_ctx));
    e->active_ctx.enc_ptr = (__bridge void *)e;
    e->active_ctx.status = noErr;

    VTEncodeInfoFlags info_flags = 0;
    OSStatus status = VTCompressionSessionEncodeFrame(
        e->session,
        pb,
        pts,
        duration,
        frame_props,
        &e->active_ctx,
        &info_flags
    );
    if (frame_props) CFRelease(frame_props);

    if (status == noErr) {
        dispatch_time_t wait_limit = dispatch_time(DISPATCH_TIME_NOW, (int64_t)(200 * NSEC_PER_MSEC));
        if (dispatch_semaphore_wait(e.frameSem, wait_limit) != 0) {
            OSStatus comp = VTCompressionSessionCompleteFrames(e->session, pts);
            if (comp != noErr && e->active_ctx.status == noErr) {
                status = comp;
            }
            dispatch_semaphore_wait(e.frameSem, DISPATCH_TIME_NOW);
        }
    }

    uint64_t done_ns = (e->active_ctx.done_ns > t0_ns) ? e->active_ctx.done_ns : monotonic_now_ns();
    uint64_t elapsed_us = (done_ns - t0_ns) / 1000ULL;
    e->frame_count++;

    if (status != noErr) {
        out->status = (int32_t)status;
        out->encode_us = (uint32_t)elapsed_us;
        return (int32_t)status < 0 ? (int32_t)status : -1;
    }
    if (e->active_ctx.status != noErr) {
        out->status = (int32_t)e->active_ctx.status;
        out->encode_us = (uint32_t)elapsed_us;
        return (int32_t)e->active_ctx.status < 0 ? (int32_t)e->active_ctx.status : -1;
    }
    if (e->active_ctx.dropped || !e->active_ctx.has_output) {
        out->encode_us = (uint32_t)elapsed_us;
        return 0;
    }

    int32_t out_size = e->active_ctx.out_size;
    out->data = e->out_buf;
    out->size = out_size;
    out->is_keyframe = e->active_ctx.is_keyframe;
    out->encode_us = (uint32_t)elapsed_us;
    out->status = noErr;
    return out_size;
}

int32_t vt_encoder_encode_pixel_buffer(
    VTEncoderHandle *enc,
    void *cv_pixel_buffer,
    uint64_t pts_us,
    int32_t force_idr,
    VTEncodedOutput *out
) {
    if (!enc || !cv_pixel_buffer || !out) return paramErr;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    pthread_mutex_lock(&e->mu);
    int32_t out_size = vt_encode_pb_locked(e, cv_pixel_buffer, pts_us, force_idr, out);
    pthread_mutex_unlock(&e->mu);
    return out_size;
}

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
) {
    if (out_is_keyframe) *out_is_keyframe = 0;
    if (out_encode_us) *out_encode_us = 0;
    if (out_status) *out_status = noErr;
    if (!enc || !cv_pixel_buffer) {
        if (out_status) *out_status = paramErr;
        return paramErr;
    }

    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    VTEncodedOutput res;
    pthread_mutex_lock(&e->mu);
    int32_t rc = vt_encode_pb_locked(e, cv_pixel_buffer, pts_us, force_idr, &res);
    if (out_is_keyframe) *out_is_keyframe = res.is_keyframe;
    if (out_encode_us) *out_encode_us = res.encode_us;
    if (out_status) *out_status = res.status;
    if (rc <= 0 || !res.data || res.size <= 0) {
        pthread_mutex_unlock(&e->mu);
        return rc;
    }
    if (!out_buf || out_cap < res.size) {
        if (out_status) *out_status = res.size;
        pthread_mutex_unlock(&e->mu);
        return -2;
    }
    memcpy(out_buf, res.data, (size_t)res.size);
    int32_t copied = res.size;
    pthread_mutex_unlock(&e->mu);
    return copied;
}

static int32_t vt_prepare_bgra_pb(
    RhageVTEncoder *e,
    const uint8_t *bgra,
    int32_t stride,
    CVPixelBufferRef *out_pb
) {
    *out_pb = NULL;
    pthread_mutex_lock(&e->mu);
    if (!e->bgra_pool) {
        e->bgra_pool = create_iosurface_pool(e->width, e->height, kCVPixelFormatType_32BGRA);
    }
    CVPixelBufferPoolRef pool = e->bgra_pool;
    int32_t w = e->width;
    int32_t h = e->height;
    if (pool) CVPixelBufferPoolRetain(pool);
    pthread_mutex_unlock(&e->mu);

    if (!pool) return memFullErr;
    if (stride <= 0) stride = w * 4;
    if (stride < w * 4) {
        CVPixelBufferPoolRelease(pool);
        return paramErr;
    }

    CVPixelBufferRef pb = NULL;
    CVReturn cr = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool, &pb);
    CVPixelBufferPoolRelease(pool);
    if (cr != kCVReturnSuccess || pb == NULL) return (int32_t)cr;

    CVPixelBufferLockBaseAddress(pb, 0);
    uint8_t *dst = (uint8_t *)CVPixelBufferGetBaseAddress(pb);
    size_t dst_stride = CVPixelBufferGetBytesPerRow(pb);
    size_t row_bytes = (size_t)w * 4;
    if (!dst || dst_stride < row_bytes) {
        CVPixelBufferUnlockBaseAddress(pb, 0);
        CVPixelBufferRelease(pb);
        return memFullErr;
    }
    if ((size_t)stride == dst_stride && dst_stride == row_bytes) {
        memcpy(dst, bgra, row_bytes * (size_t)h);
    } else {
        for (int32_t y = 0; y < h; y++) {
            memcpy(dst + (size_t)y * dst_stride, bgra + (size_t)y * (size_t)stride, row_bytes);
        }
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);
    *out_pb = pb;
    return noErr;
}

int32_t vt_encoder_encode_bgra(
    VTEncoderHandle *enc,
    const uint8_t *bgra,
    int32_t stride,
    uint64_t pts_us,
    int32_t force_idr,
    VTEncodedOutput *out
) {
    if (!enc || !bgra || !out) return paramErr;
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    CVPixelBufferRef pb = NULL;
    int32_t prep_rc = vt_prepare_bgra_pb(e, bgra, stride, &pb);
    if (prep_rc != noErr || pb == NULL) {
        memset(out, 0, sizeof(*out));
        out->status = prep_rc;
        return prep_rc;
    }
    int32_t rc = vt_encoder_encode_pixel_buffer(enc, pb, pts_us, force_idr, out);
    CVPixelBufferRelease(pb);
    return rc;
}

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
) {
    if (out_is_keyframe) *out_is_keyframe = 0;
    if (out_encode_us) *out_encode_us = 0;
    if (out_status) *out_status = noErr;
    if (!enc || !bgra) {
        if (out_status) *out_status = paramErr;
        return paramErr;
    }
    RhageVTEncoder *e = (__bridge RhageVTEncoder *)enc;
    CVPixelBufferRef pb = NULL;
    int32_t prep_rc = vt_prepare_bgra_pb(e, bgra, stride, &pb);
    if (prep_rc != noErr || pb == NULL) {
        if (out_status) *out_status = prep_rc;
        return prep_rc;
    }
    int32_t rc = vt_encoder_encode_pb_into(
        enc, pb, pts_us, force_idr, out_buf, out_cap, out_is_keyframe, out_encode_us, out_status
    );
    CVPixelBufferRelease(pb);
    return rc;
}

void vt_pixel_buffer_retain(void *cv_pixel_buffer) {
    if (cv_pixel_buffer) CVPixelBufferRetain((CVPixelBufferRef)cv_pixel_buffer);
}

void vt_pixel_buffer_release(void *cv_pixel_buffer) {
    if (cv_pixel_buffer) CVPixelBufferRelease((CVPixelBufferRef)cv_pixel_buffer);
}

uint64_t vt_pixel_buffer_copy_device_name(char *out_buf, int32_t out_cap) {
    if (!out_buf || out_cap <= 0) return 0;
    const char *nm = metal_prep_device_name();
    if (!nm) {
        out_buf[0] = '\0';
        return 0;
    }
    size_t len = strlen(nm);
    if (len >= (size_t)out_cap) len = (size_t)out_cap - 1;
    memcpy(out_buf, nm, len);
    out_buf[len] = '\0';
    return (uint64_t)len;
}
