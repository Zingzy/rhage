#import <CoreFoundation/CoreFoundation.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "demo_capture.h"

static inline uint64_t demo_now_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

struct VTDemoPoolHandle {
    CVPixelBufferPoolRef pool;
    int32_t width;
    int32_t height;
    int32_t is_nv12;
    uint32_t *base_bgra;
    uint8_t *base_y;
    uint8_t *base_uv;
};

static CVPixelBufferPoolRef create_demo_iosurface_pool(int32_t width, int32_t height, OSType fmt) {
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

static void build_barcode_bytes(uint64_t frame_idx, uint64_t wall_unix_us, uint8_t payload[10]) {
    payload[0] = 0xA5u;
    uint32_t f24 = (uint32_t)(frame_idx & 0xFFFFFFu);
    payload[1] = (uint8_t)(f24 >> 16);
    payload[2] = (uint8_t)(f24 >> 8);
    payload[3] = (uint8_t)(f24);
    uint32_t wall_ms = (uint32_t)(wall_unix_us / 1000ULL);
    payload[4] = (uint8_t)(wall_ms >> 24);
    payload[5] = (uint8_t)(wall_ms >> 16);
    payload[6] = (uint8_t)(wall_ms >> 8);
    payload[7] = (uint8_t)(wall_ms);
    payload[8] = (uint8_t)((wall_unix_us % 1000ULL) / 4ULL);
    uint8_t cksum = 0x5Au;
    for (int i = 0; i < 9; i++) {
        cksum ^= payload[i];
        cksum = (uint8_t)((cksum << 1) | (cksum >> 7));
    }
    payload[9] = cksum;
}

static void stamp_barcode_nv12(
    uint8_t *y_dst,
    size_t y_stride,
    uint8_t *uv_dst,
    size_t uv_stride,
    int32_t w,
    int32_t h,
    uint64_t frame_idx,
    uint64_t wall_unix_us
) {
    if (!y_dst || w < 336 || h < 40) return;
    uint8_t payload[10];
    build_barcode_bytes(frame_idx, wall_unix_us, payload);
    for (int32_t y = 0; y < 40; y++) {
        memset(y_dst + (size_t)y * y_stride, 0, 336);
    }
    if (uv_dst) {
        for (int32_t y = 0; y < 20; y++) {
            memset(uv_dst + (size_t)y * uv_stride, 128, 336);
        }
    }
    for (int bit = 0; bit < 80; bit++) {
        uint8_t bit_val = (payload[bit >> 3] >> (7 - (bit & 7))) & 1u;
        uint8_t luma = bit_val ? 255u : 0u;
        int row = bit / 40;
        int col = bit % 40;
        int32_t x0 = 8 + col * 8;
        int32_t y0 = 8 + row * 12;
        for (int32_t dy = 0; dy < 12; dy++) {
            memset(y_dst + (size_t)(y0 + dy) * y_stride + x0, luma, 8);
        }
    }
}

static void stamp_barcode_bgra(
    uint8_t *base,
    size_t stride,
    int32_t w,
    int32_t h,
    uint64_t frame_idx,
    uint64_t wall_unix_us
) {
    if (!base || w < 336 || h < 40) return;
    uint8_t payload[10];
    build_barcode_bytes(frame_idx, wall_unix_us, payload);
    const uint32_t px_black = 0xFF000000u;
    const uint32_t px_white = 0xFFFFFFFFu;
    for (int32_t y = 0; y < 40; y++) {
        uint32_t *row = (uint32_t *)(base + (size_t)y * stride);
        for (int32_t x = 0; x < 336; x++) row[x] = px_black;
    }
    for (int bit = 0; bit < 80; bit++) {
        uint8_t bit_val = (payload[bit >> 3] >> (7 - (bit & 7))) & 1u;
        uint32_t px = bit_val ? px_white : px_black;
        int row_i = bit / 40;
        int col_i = bit % 40;
        int32_t x0 = 8 + col_i * 8;
        int32_t y0 = 8 + row_i * 12;
        for (int32_t dy = 0; dy < 12; dy++) {
            uint32_t *row = (uint32_t *)(base + (size_t)(y0 + dy) * stride);
            for (int32_t dx = 0; dx < 8; dx++) row[x0 + dx] = px;
        }
    }
    if (w >= 424 && h >= 40) {
        for (int32_t y = 8; y < 32; y++) {
            uint32_t *row = (uint32_t *)(base + (size_t)y * stride);
            for (int32_t x = 352; x < 416; x++) {
                row[x] = (x & 1) ? 0xFFE040E0u : 0xFF40D040u;
            }
        }
    }
}

VTDemoPoolHandle *vt_demo_pool_create(int32_t width, int32_t height) {
    return vt_demo_pool_create_fmt(width, height, 0);
}

VTDemoPoolHandle *vt_demo_pool_create_fmt(int32_t width, int32_t height, int32_t is_nv12) {
    if (width < 64 || height < 64 || (width & 1) != 0 || (height & 1) != 0) return NULL;
    VTDemoPoolHandle *h = (VTDemoPoolHandle *)calloc(1, sizeof(VTDemoPoolHandle));
    if (!h) return NULL;
    h->width = width;
    h->height = height;
    h->is_nv12 = is_nv12 ? 1 : 0;
    OSType fmt = h->is_nv12 ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange : kCVPixelFormatType_32BGRA;
    h->pool = create_demo_iosurface_pool(width, height, fmt);
    if (!h->pool) {
        free(h);
        return NULL;
    }
    if (h->is_nv12) {
        size_t uv_rows = (size_t)((height + 1) / 2);
        h->base_y = (uint8_t *)malloc((size_t)width * (size_t)height);
        h->base_uv = (uint8_t *)malloc((size_t)width * uv_rows);
        if (h->base_y && h->base_uv) {
            for (int32_t y = 0; y < height; y++) {
                uint8_t *yrow = h->base_y + (size_t)y * (size_t)width;
                for (int32_t x = 0; x < width; x++) {
                    uint8_t luma = (uint8_t)(28 + (x * 24) / width + (y * 20) / height);
                    if (y < 44) luma = 38;
                    else if (x < 220) luma = 32;
                    else if (((x % 64) == 0) || ((y % 32) == 0)) luma = 54;
                    if (x >= 250 && x < width - 80 && y >= 64 && y < height - 64) {
                        int line = (y - 64) / 20;
                        int py = (y - 64) % 20;
                        int line_len = 160 + ((line * 97) % 480);
                        if (py >= 5 && py <= 13 && (x - 250) < line_len && ((x / 8) % 5 != 0)) {
                            luma = 205;
                        }
                    }
                    yrow[x] = luma;
                }
            }
            memset(h->base_uv, 128, (size_t)width * uv_rows);
        }
        return h;
    }
    h->base_bgra = (uint32_t *)malloc((size_t)width * (size_t)height * sizeof(uint32_t));
    if (h->base_bgra) {
        for (int32_t y = 0; y < height; y++) {
            uint32_t *row = h->base_bgra + (size_t)y * (size_t)width;
            for (int32_t x = 0; x < width; x++) {
                uint8_t r = (uint8_t)(24 + (x * 28) / width);
                uint8_t g = (uint8_t)(26 + (y * 28) / height);
                uint8_t b = 34;
                if (y < 44) { r = 34; g = 36; b = 44; }
                else if (x < 220) { r = 28; g = 30; b = 38; }
                else if (((x % 64) == 0) || ((y % 32) == 0)) { r = 46; g = 50; b = 62; }
                if (x >= 250 && x < width - 80 && y >= 64 && y < height - 64) {
                    int line = (y - 64) / 20;
                    int py = (y - 64) % 20;
                    int line_len = 160 + ((line * 97) % 480);
                    if (py >= 5 && py <= 13 && (x - 250) < line_len && ((x / 8) % 5 != 0)) {
                        if ((line % 3) == 0) { r = 130; g = 210; b = 255; }
                        else if ((line % 3) == 1) { r = 220; g = 225; b = 235; }
                        else { r = 165; g = 230; b = 155; }
                    }
                }
                row[x] = (uint32_t)b | ((uint32_t)g << 8) | ((uint32_t)r << 16) | (0xFFu << 24);
            }
        }
    }
    return h;
}

void vt_demo_pool_destroy(VTDemoPoolHandle *pool) {
    if (!pool) return;
    if (pool->pool) {
        CVPixelBufferPoolRelease(pool->pool);
        pool->pool = NULL;
    }
    free(pool->base_bgra);
    free(pool->base_y);
    free(pool->base_uv);
    free(pool);
}

void *vt_demo_pool_next_frame(
    VTDemoPoolHandle *pool,
    uint64_t frame_idx,
    uint64_t wall_unix_us,
    uint32_t *out_gen_us
) {
    if (!pool || !pool->pool) return NULL;
    uint64_t t0_ns = demo_now_ns();

    CVPixelBufferRef pb = NULL;
    if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool->pool, &pb) != kCVReturnSuccess || pb == NULL) {
        return NULL;
    }

    int32_t w = pool->width;
    int32_t h = pool->height;
    int32_t box_w = w / 5;
    int32_t box_h = h / 5;
    int32_t span_x = (w - box_w - 40 > 1) ? (w - box_w - 40) : 1;
    int32_t span_y = (h - box_h - 90 > 1) ? (h - box_h - 90) : 1;
    int32_t bx = 20 + (int32_t)((frame_idx * 9) % (uint64_t)span_x);
    int32_t by = 56 + (int32_t)((frame_idx * 5) % (uint64_t)span_y);
    int32_t bar_w = (int32_t)((frame_idx * 16) % (uint64_t)w);

    CVPixelBufferLockBaseAddress(pb, 0);
    if (pool->is_nv12) {
        uint8_t *y_dst = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 0);
        size_t y_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 0);
        uint8_t *uv_dst = (uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 1);
        size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
        if (pool->base_y && y_dst) {
            for (int32_t y = 0; y < h; y++) {
                memcpy(y_dst + (size_t)y * y_stride, pool->base_y + (size_t)y * (size_t)w, (size_t)w);
            }
        }
        if (pool->base_uv && uv_dst) {
            int32_t uv_h = (h + 1) / 2;
            for (int32_t y = 0; y < uv_h; y++) {
                memcpy(uv_dst + (size_t)y * uv_stride, pool->base_uv + (size_t)y * (size_t)w, (size_t)w);
            }
        }
        uint8_t box_y = (uint8_t)(130 + ((frame_idx * 5) & 0x5F));
        uint8_t box_u = (uint8_t)(170 - ((frame_idx * 3) & 0x3F));
        uint8_t box_v = (uint8_t)(110 + ((frame_idx * 7) & 0x4F));
        for (int32_t y = by; y < by + box_h && y < h; y++) {
            if (y_dst && bx >= 0 && bx < w) {
                uint8_t *row = y_dst + (size_t)y * y_stride;
                memset(row + bx, box_y, (size_t)((bx + box_w <= w) ? box_w : (w - bx)));
            }
            if ((y & 1) == 0 && uv_dst && bx >= 0 && bx < w) {
                uint8_t *uvrow = uv_dst + (size_t)(y / 2) * uv_stride;
                for (int32_t x = bx & ~1; x + 1 < bx + box_w && x + 1 < w; x += 2) {
                    uvrow[x] = box_u;
                    uvrow[x + 1] = box_v;
                }
            }
        }
        if (y_dst && bar_w > 0) {
            size_t fill_bar = (size_t)((bar_w <= w) ? bar_w : w);
            for (int32_t y = h - 18; y < h - 4 && y >= 0; y++) {
                memset(y_dst + (size_t)y * y_stride, 220, fill_bar);
            }
        }
        stamp_barcode_nv12(y_dst, y_stride, uv_dst, uv_stride, w, h, frame_idx, wall_unix_us);
    } else {
        uint8_t *base = (uint8_t *)CVPixelBufferGetBaseAddress(pb);
        size_t stride = CVPixelBufferGetBytesPerRow(pb);
        if (pool->base_bgra) {
            size_t row_bytes = (size_t)w * 4;
            if (stride == row_bytes) {
                memcpy(base, pool->base_bgra, row_bytes * (size_t)h);
            } else {
                for (int32_t y = 0; y < h; y++) {
                    memcpy(base + (size_t)y * stride, pool->base_bgra + (size_t)y * (size_t)w, row_bytes);
                }
            }
        }
        uint8_t ar = (uint8_t)(60 + ((frame_idx * 7) & 0x7F));
        uint8_t ag = (uint8_t)(140 + ((frame_idx * 3) & 0x5F));
        uint8_t ab = (uint8_t)(240 - ((frame_idx * 5) & 0x7F));
        uint32_t box_px = (uint32_t)ab | ((uint32_t)ag << 8) | ((uint32_t)ar << 16) | (0xFFu << 24);
        uint32_t border_px = 0xFFFFFFFFu;
        for (int32_t y = by; y < by + box_h && y < h; y++) {
            uint32_t *row = (uint32_t *)(base + (size_t)y * stride);
            int is_edge_y = (y < by + 2 || y >= by + box_h - 2);
            for (int32_t x = bx; x < bx + box_w && x < w; x++) {
                int is_edge_x = (x < bx + 2 || x >= bx + box_w - 2);
                row[x] = (is_edge_x || is_edge_y) ? border_px : box_px;
            }
        }
        uint32_t bar_px = (uint32_t)255 | ((uint32_t)195 << 8) | ((uint32_t)55 << 16) | (0xFFu << 24);
        for (int32_t y = h - 18; y < h - 4 && y >= 0; y++) {
            uint32_t *row = (uint32_t *)(base + (size_t)y * stride);
            for (int32_t x = 0; x < bar_w; x++) row[x] = bar_px;
        }
        stamp_barcode_bgra(base, stride, w, h, frame_idx, wall_unix_us);
    }
    CVPixelBufferUnlockBaseAddress(pb, 0);

    if (out_gen_us) {
        *out_gen_us = (uint32_t)((demo_now_ns() - t0_ns) / 1000ULL);
    }
    return (void *)pb;
}

void *vt_demo_bgra_frame_create(int32_t width, int32_t height, uint64_t frame_idx) {
    VTDemoPoolHandle *pool = vt_demo_pool_create_fmt(width, height, 0);
    if (!pool) return NULL;
    void *pb = vt_demo_pool_next_frame(pool, frame_idx, 0, NULL);
    vt_demo_pool_destroy(pool);
    return pb;
}
