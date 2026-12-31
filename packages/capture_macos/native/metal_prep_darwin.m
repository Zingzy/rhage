#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <IOSurface/IOSurface.h>
#import <Metal/Metal.h>

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "metal_prep_darwin.h"

static inline uint64_t metal_now_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static NSString *const kRhageMetalPrepSource = @R"(
#include <metal_stdlib>
using namespace metal;

struct InitParams {
    uint width;
    uint height;
};

struct OverlayParams {
    uint width;
    uint height;
    uint box_x;
    uint box_y;
    uint box_w;
    uint box_h;
    uint old_x;
    uint old_y;
    uint old_w;
    uint old_h;
    uint bar_w;
    uint old_bar_w;
    uint box_r;
    uint box_g;
    uint box_b;
    uint box_y_val;
    uint box_u_val;
    uint box_v_val;
    uint barcode_lo;
    uint barcode_mid;
    uint barcode_hi;
};

static inline float3 rgb_to_ycbcr_709_full(float3 rgb) {
    float y  =  0.2126f * rgb.r + 0.7152f * rgb.g + 0.0722f * rgb.b;
    float cb = -0.114572106f * rgb.r - 0.385427894f * rgb.g + 0.5f * rgb.b + 0.5f;
    float cr =  0.5f * rgb.r - 0.454152908f * rgb.g - 0.045847092f * rgb.b + 0.5f;
    return clamp(float3(y, cb, cr), 0.0f, 1.0f);
}

static inline float3 static_desktop_rgb(uint x, uint y, uint width, uint height) {
    float r = (24.0f + float((x * 28u) / width)) / 255.0f;
    float g = (26.0f + float((y * 28u) / height)) / 255.0f;
    float b = 34.0f / 255.0f;
    if (y < 44u) {
        r = 34.0f / 255.0f; g = 36.0f / 255.0f; b = 44.0f / 255.0f;
    } else if (x < 220u) {
        r = 28.0f / 255.0f; g = 30.0f / 255.0f; b = 38.0f / 255.0f;
    } else if ((x & 63u) == 0u || (y & 31u) == 0u) {
        r = 46.0f / 255.0f; g = 50.0f / 255.0f; b = 62.0f / 255.0f;
    }
    if (x >= 250u && x + 80u < width && y >= 64u && y + 64u < height) {
        uint dy = y - 64u;
        uint line = dy / 20u;
        uint py = dy - line * 20u;
        uint line_len = 160u + ((line * 97u) % 480u);
        if (py >= 5u && py <= 13u && (x - 250u) < line_len && (((x >> 3) % 5u) != 0u)) {
            uint m = line % 3u;
            if (m == 0u) {
                r = 130.0f / 255.0f; g = 210.0f / 255.0f; b = 1.0f;
            } else if (m == 1u) {
                r = 220.0f / 255.0f; g = 225.0f / 255.0f; b = 235.0f / 255.0f;
            } else {
                r = 165.0f / 255.0f; g = 230.0f / 255.0f; b = 155.0f / 255.0f;
            }
        }
    }
    if (width >= 424u && height >= 40u && x >= 352u && x < 416u && y >= 8u && y < 32u) {
        if ((x & 1u) != 0u) {
            r = 224.0f / 255.0f; g = 64.0f / 255.0f; b = 224.0f / 255.0f;
        } else {
            r = 64.0f / 255.0f; g = 208.0f / 255.0f; b = 64.0f / 255.0f;
        }
    }
    return float3(r, g, b);
}

static inline float barcode_luma(uint x, uint y, constant OverlayParams &p) {
    if (x >= 8u && x < 328u && y >= 8u && y < 32u) {
        uint col = (x - 8u) >> 3;
        uint row = (y - 8u) / 12u;
        uint bit = row * 40u + col;
        uint bit_val = 0u;
        if (bit < 32u) {
            bit_val = (p.barcode_lo >> (31u - bit)) & 1u;
        } else if (bit < 64u) {
            bit_val = (p.barcode_mid >> (63u - bit)) & 1u;
        } else {
            bit_val = (p.barcode_hi >> (31u - (bit - 64u))) & 1u;
        }
        return bit_val ? 1.0f : 0.0f;
    }
    return 0.0f;
}

kernel void init_static_444f(
    texture2d<float, access::write> texY  [[texture(0)]],
    texture2d<float, access::write> texUV [[texture(1)]],
    constant InitParams &p                [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.x >= p.width || gid.y >= p.height) return;
    float3 yuv = rgb_to_ycbcr_709_full(static_desktop_rgb(gid.x, gid.y, p.width, p.height));
    texY.write(float4(yuv.x, 0.0f, 0.0f, 1.0f), gid);
    texUV.write(float4(yuv.y, yuv.z, 0.0f, 1.0f), gid);
}

kernel void restore_rect_444f(
    texture2d<float, access::read>  srcY  [[texture(0)]],
    texture2d<float, access::read>  srcUV [[texture(1)]],
    texture2d<float, access::write> dstY  [[texture(2)]],
    texture2d<float, access::write> dstUV [[texture(3)]],
    constant OverlayParams &p             [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.x >= p.old_w || gid.y >= p.old_h) return;
    uint2 pos = uint2(p.old_x + gid.x, p.old_y + gid.y);
    if (pos.x >= p.width || pos.y >= p.height) return;
    dstY.write(srcY.read(pos), pos);
    dstUV.write(srcUV.read(pos), pos);
}

kernel void overlay_box_444f(
    texture2d<float, access::write> dstY  [[texture(2)]],
    texture2d<float, access::write> dstUV [[texture(3)]],
    constant OverlayParams &p             [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.x >= p.box_w || gid.y >= p.box_h) return;
    uint2 pos = uint2(p.box_x + gid.x, p.box_y + gid.y);
    if (pos.x >= p.width || pos.y >= p.height) return;
    bool edge = (gid.x < 2u) || (gid.x + 2u >= p.box_w) || (gid.y < 2u) || (gid.y + 2u >= p.box_h);
    if (edge) {
        dstY.write(float4(1.0f, 0.0f, 0.0f, 1.0f), pos);
        dstUV.write(float4(0.5f, 0.5f, 0.0f, 1.0f), pos);
    } else {
        dstY.write(float4(float(p.box_y_val) / 255.0f, 0.0f, 0.0f, 1.0f), pos);
        dstUV.write(float4(float(p.box_u_val) / 255.0f, float(p.box_v_val) / 255.0f, 0.0f, 1.0f), pos);
    }
}

kernel void overlay_barcode_bar_444f(
    texture2d<float, access::read>  srcY  [[texture(0)]],
    texture2d<float, access::read>  srcUV [[texture(1)]],
    texture2d<float, access::write> dstY  [[texture(2)]],
    texture2d<float, access::write> dstUV [[texture(3)]],
    constant OverlayParams &p             [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.y < 40u) {
        if (gid.x >= 336u || gid.x >= p.width || gid.y >= p.height) return;
        float luma = barcode_luma(gid.x, gid.y, p);
        dstY.write(float4(luma, 0.0f, 0.0f, 1.0f), gid);
        dstUV.write(float4(0.5f, 0.5f, 0.0f, 1.0f), gid);
    } else {
        if (p.height < 18u) return;
        uint by = p.height - 18u + (gid.y - 40u);
        uint max_bar = max(p.bar_w, p.old_bar_w);
        if (gid.x >= max_bar || gid.x >= p.width || by >= p.height) return;
        uint2 pos = uint2(gid.x, by);
        if (gid.x < p.bar_w) {
            dstY.write(float4(0.665f, 0.0f, 0.0f, 1.0f), pos);
            dstUV.write(float4(0.684f, 0.341f, 0.0f, 1.0f), pos);
        } else {
            dstY.write(srcY.read(pos), pos);
            dstUV.write(srcUV.read(pos), pos);
        }
    }
}

kernel void init_static_420f(
    texture2d<float, access::write> texY  [[texture(0)]],
    texture2d<float, access::write> texUV [[texture(1)]],
    constant InitParams &p                [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.x >= p.width || gid.y >= p.height) return;
    float3 yuv = rgb_to_ycbcr_709_full(static_desktop_rgb(gid.x, gid.y, p.width, p.height));
    texY.write(float4(yuv.x, 0.0f, 0.0f, 1.0f), gid);
    if (((gid.x | gid.y) & 1u) == 0u) {
        texUV.write(float4(yuv.y, yuv.z, 0.0f, 1.0f), gid >> 1);
    }
}

kernel void restore_rect_420f(
    texture2d<float, access::read>  srcY  [[texture(0)]],
    texture2d<float, access::read>  srcUV [[texture(1)]],
    texture2d<float, access::write> dstY  [[texture(2)]],
    texture2d<float, access::write> dstUV [[texture(3)]],
    constant OverlayParams &p             [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.x >= p.old_w || gid.y >= p.old_h) return;
    uint2 pos = uint2(p.old_x + gid.x, p.old_y + gid.y);
    if (pos.x >= p.width || pos.y >= p.height) return;
    dstY.write(srcY.read(pos), pos);
    uint2 uvPos = pos >> 1;
    dstUV.write(srcUV.read(uvPos), uvPos);
}

kernel void overlay_box_420f(
    texture2d<float, access::write> dstY  [[texture(2)]],
    texture2d<float, access::write> dstUV [[texture(3)]],
    constant OverlayParams &p             [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.x >= p.box_w || gid.y >= p.box_h) return;
    uint2 pos = uint2(p.box_x + gid.x, p.box_y + gid.y);
    if (pos.x >= p.width || pos.y >= p.height) return;
    bool edge = (gid.x < 2u) || (gid.x + 2u >= p.box_w) || (gid.y < 2u) || (gid.y + 2u >= p.box_h);
    if (edge) {
        dstY.write(float4(1.0f, 0.0f, 0.0f, 1.0f), pos);
        if (((pos.x | pos.y) & 1u) == 0u) {
            dstUV.write(float4(0.5f, 0.5f, 0.0f, 1.0f), pos >> 1);
        }
    } else {
        dstY.write(float4(float(p.box_y_val) / 255.0f, 0.0f, 0.0f, 1.0f), pos);
        if (((pos.x | pos.y) & 1u) == 0u) {
            dstUV.write(float4(float(p.box_u_val) / 255.0f, float(p.box_v_val) / 255.0f, 0.0f, 1.0f), pos >> 1);
        }
    }
}

kernel void overlay_barcode_bar_420f(
    texture2d<float, access::read>  srcY  [[texture(0)]],
    texture2d<float, access::read>  srcUV [[texture(1)]],
    texture2d<float, access::write> dstY  [[texture(2)]],
    texture2d<float, access::write> dstUV [[texture(3)]],
    constant OverlayParams &p             [[buffer(0)]],
    uint2 gid                             [[thread_position_in_grid]]
) {
    if (gid.y < 40u) {
        if (gid.x >= 336u || gid.x >= p.width || gid.y >= p.height) return;
        float luma = barcode_luma(gid.x, gid.y, p);
        dstY.write(float4(luma, 0.0f, 0.0f, 1.0f), gid);
        if (((gid.x | gid.y) & 1u) == 0u) {
            dstUV.write(float4(0.5f, 0.5f, 0.0f, 1.0f), gid >> 1);
        }
    } else {
        if (p.height < 18u) return;
        uint by = p.height - 18u + (gid.y - 40u);
        uint max_bar = max(p.bar_w, p.old_bar_w);
        if (gid.x >= max_bar || gid.x >= p.width || by >= p.height) return;
        uint2 pos = uint2(gid.x, by);
        if (gid.x < p.bar_w) {
            dstY.write(float4(0.665f, 0.0f, 0.0f, 1.0f), pos);
            if (((pos.x | pos.y) & 1u) == 0u) {
                dstUV.write(float4(0.684f, 0.341f, 0.0f, 1.0f), pos >> 1);
            }
        } else {
            dstY.write(srcY.read(pos), pos);
            if (((pos.x | pos.y) & 1u) == 0u) {
                dstUV.write(srcUV.read(pos >> 1), pos >> 1);
            }
        }
    }
}

kernel void init_static_bgra(
    texture2d<float, access::write> texBGRA [[texture(0)]],
    constant InitParams &p                  [[buffer(0)]],
    uint2 gid                               [[thread_position_in_grid]]
) {
    if (gid.x >= p.width || gid.y >= p.height) return;
    float3 rgb = static_desktop_rgb(gid.x, gid.y, p.width, p.height);
    texBGRA.write(float4(rgb.r, rgb.g, rgb.b, 1.0f), gid);
}

kernel void restore_rect_bgra(
    texture2d<float, access::read>  srcBGRA [[texture(0)]],
    texture2d<float, access::write> dstBGRA [[texture(2)]],
    constant OverlayParams &p               [[buffer(0)]],
    uint2 gid                               [[thread_position_in_grid]]
) {
    if (gid.x >= p.old_w || gid.y >= p.old_h) return;
    uint2 pos = uint2(p.old_x + gid.x, p.old_y + gid.y);
    if (pos.x >= p.width || pos.y >= p.height) return;
    dstBGRA.write(srcBGRA.read(pos), pos);
}

kernel void overlay_box_bgra(
    texture2d<float, access::write> dstBGRA [[texture(2)]],
    constant OverlayParams &p               [[buffer(0)]],
    uint2 gid                               [[thread_position_in_grid]]
) {
    if (gid.x >= p.box_w || gid.y >= p.box_h) return;
    uint2 pos = uint2(p.box_x + gid.x, p.box_y + gid.y);
    if (pos.x >= p.width || pos.y >= p.height) return;
    bool edge = (gid.x < 2u) || (gid.x + 2u >= p.box_w) || (gid.y < 2u) || (gid.y + 2u >= p.box_h);
    if (edge) {
        dstBGRA.write(float4(1.0f, 1.0f, 1.0f, 1.0f), pos);
    } else {
        dstBGRA.write(float4(float(p.box_r)/255.0f, float(p.box_g)/255.0f, float(p.box_b)/255.0f, 1.0f), pos);
    }
}

kernel void overlay_barcode_bar_bgra(
    texture2d<float, access::read>  srcBGRA [[texture(0)]],
    texture2d<float, access::write> dstBGRA [[texture(2)]],
    constant OverlayParams &p               [[buffer(0)]],
    uint2 gid                               [[thread_position_in_grid]]
) {
    if (gid.y < 40u) {
        if (gid.x >= 336u || gid.x >= p.width || gid.y >= p.height) return;
        float v = barcode_luma(gid.x, gid.y, p);
        dstBGRA.write(float4(v, v, v, 1.0f), gid);
    } else {
        if (p.height < 18u) return;
        uint by = p.height - 18u + (gid.y - 40u);
        uint max_bar = max(p.bar_w, p.old_bar_w);
        if (gid.x >= max_bar || gid.x >= p.width || by >= p.height) return;
        uint2 pos = uint2(gid.x, by);
        if (gid.x < p.bar_w) {
            dstBGRA.write(float4(55.0f/255.0f, 195.0f/255.0f, 1.0f, 1.0f), pos);
        } else {
            dstBGRA.write(srcBGRA.read(pos), pos);
        }
    }
}

struct ScaleParams {
    uint dst_w;
    uint dst_h;
};

kernel void csc_bgra_to_444f(
    texture2d<half, access::read>  srcBGRA [[texture(0)]],
    texture2d<half, access::write> dstY    [[texture(1)]],
    texture2d<half, access::write> dstUV   [[texture(2)]],
    constant ScaleParams &p                [[buffer(0)]],
    uint2 gid                              [[thread_position_in_grid]]
) {
    uint x0 = gid.x * 4u;
    uint y = gid.y;
    if (x0 >= p.dst_w || y >= p.dst_h) return;
    uint lim = min(4u, p.dst_w - x0);
    for (uint i = 0u; i < lim; i++) {
        uint2 pos = uint2(x0 + i, y);
        half3 rgb = srcBGRA.read(pos).rgb;
        half ly = clamp(half(0.2126h) * rgb.r + half(0.7152h) * rgb.g + half(0.0722h) * rgb.b, 0.0h, 1.0h);
        half cb = clamp(half(-0.114572106h) * rgb.r + half(-0.385427894h) * rgb.g + half(0.5h) * rgb.b + half(0.5h), 0.0h, 1.0h);
        half cr = clamp(half(0.5h) * rgb.r + half(-0.454152908h) * rgb.g + half(-0.045847092h) * rgb.b + half(0.5h), 0.0h, 1.0h);
        dstY.write(half4(ly, 0.0h, 0.0h, 1.0h), pos);
        dstUV.write(half4(cb, cr, 0.0h, 1.0h), pos);
    }
}

kernel void scale_bgra_to_444f(
    texture2d<float, access::sample> srcBGRA [[texture(0)]],
    texture2d<float, access::write>  dstY    [[texture(1)]],
    texture2d<float, access::write>  dstUV   [[texture(2)]],
    constant ScaleParams &p                  [[buffer(0)]],
    uint2 gid                                [[thread_position_in_grid]]
) {
    if (gid.x >= p.dst_w || gid.y >= p.dst_h) return;
    constexpr sampler s(coord::normalized, filter::linear, address::clamp_to_edge);
    float2 uv = (float2(gid) + 0.5f) / float2(float(p.dst_w), float(p.dst_h));
    float4 rgba = srcBGRA.sample(s, uv);
    float3 yuv = rgb_to_ycbcr_709_full(rgba.rgb);
    dstY.write(float4(yuv.x, 0.0f, 0.0f, 1.0f), gid);
    dstUV.write(float4(yuv.y, yuv.z, 0.0f, 1.0f), gid);
}

kernel void scale_bgra_to_420f(
    texture2d<float, access::sample> srcBGRA [[texture(0)]],
    texture2d<float, access::write>  dstY    [[texture(1)]],
    texture2d<float, access::write>  dstUV   [[texture(2)]],
    constant ScaleParams &p                  [[buffer(0)]],
    uint2 gid                                [[thread_position_in_grid]]
) {
    if (gid.x >= p.dst_w || gid.y >= p.dst_h) return;
    constexpr sampler s(coord::normalized, filter::linear, address::clamp_to_edge);
    float2 uv = (float2(gid) + 0.5f) / float2(float(p.dst_w), float(p.dst_h));
    float4 rgba = srcBGRA.sample(s, uv);
    float3 yuv = rgb_to_ycbcr_709_full(rgba.rgb);
    dstY.write(float4(yuv.x, 0.0f, 0.0f, 1.0f), gid);
    if (((gid.x | gid.y) & 1u) == 0u) {
        dstUV.write(float4(yuv.y, yuv.z, 0.0f, 1.0f), gid >> 1);
    }
}

kernel void scale_biplanar_to_444f(
    texture2d<float, access::sample> srcY  [[texture(0)]],
    texture2d<float, access::sample> srcUV [[texture(1)]],
    texture2d<float, access::write>  dstY  [[texture(2)]],
    texture2d<float, access::write>  dstUV [[texture(3)]],
    constant ScaleParams &p                [[buffer(0)]],
    uint2 gid                              [[thread_position_in_grid]]
) {
    if (gid.x >= p.dst_w || gid.y >= p.dst_h) return;
    constexpr sampler s(coord::normalized, filter::linear, address::clamp_to_edge);
    float2 uv = (float2(gid) + 0.5f) / float2(float(p.dst_w), float(p.dst_h));
    float y = srcY.sample(s, uv).r;
    float2 c = srcUV.sample(s, uv).rg;
    dstY.write(float4(y, 0.0f, 0.0f, 1.0f), gid);
    dstUV.write(float4(c.x, c.y, 0.0f, 1.0f), gid);
}

kernel void scale_biplanar_to_420f(
    texture2d<float, access::sample> srcY  [[texture(0)]],
    texture2d<float, access::sample> srcUV [[texture(1)]],
    texture2d<float, access::write>  dstY  [[texture(2)]],
    texture2d<float, access::write>  dstUV [[texture(3)]],
    constant ScaleParams &p                [[buffer(0)]],
    uint2 gid                              [[thread_position_in_grid]]
) {
    if (gid.x >= p.dst_w || gid.y >= p.dst_h) return;
    constexpr sampler s(coord::normalized, filter::linear, address::clamp_to_edge);
    float2 uv = (float2(gid) + 0.5f) / float2(float(p.dst_w), float(p.dst_h));
    float y = srcY.sample(s, uv).r;
    dstY.write(float4(y, 0.0f, 0.0f, 1.0f), gid);
    if (((gid.x | gid.y) & 1u) == 0u) {
        float2 c = srcUV.sample(s, uv).rg;
        dstUV.write(float4(c.x, c.y, 0.0f, 1.0f), gid >> 1);
    }
}
)";

typedef struct {
    uint32_t width;
    uint32_t height;
} MetalInitParams;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t box_x;
    uint32_t box_y;
    uint32_t box_w;
    uint32_t box_h;
    uint32_t old_x;
    uint32_t old_y;
    uint32_t old_w;
    uint32_t old_h;
    uint32_t bar_w;
    uint32_t old_bar_w;
    uint32_t box_r;
    uint32_t box_g;
    uint32_t box_b;
    uint32_t box_y_val;
    uint32_t box_u_val;
    uint32_t box_v_val;
    uint32_t barcode_lo;
    uint32_t barcode_mid;
    uint32_t barcode_hi;
} MetalOverlayParams;

typedef struct {
    uint32_t dst_w;
    uint32_t dst_h;
} MetalScaleParams;

static pthread_mutex_t g_metal_mu = PTHREAD_MUTEX_INITIALIZER;
static id<MTLDevice> g_metal_dev = nil;
static id<MTLLibrary> g_metal_lib = nil;
static char g_metal_dev_name[128] = {0};
static int32_t g_metal_init_done = 0;

static int metal_ensure_shared(void) {
    pthread_mutex_lock(&g_metal_mu);
    if (!g_metal_init_done) {
        g_metal_init_done = 1;
        @autoreleasepool {
            id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
            if (dev != nil) {
                NSError *err = nil;
                id<MTLLibrary> lib = [dev newLibraryWithSource:kRhageMetalPrepSource options:nil error:&err];
                if (lib != nil) {
                    g_metal_dev = dev;
                    g_metal_lib = lib;
                    const char *nm = [[dev name] UTF8String];
                    if (nm) {
                        snprintf(g_metal_dev_name, sizeof(g_metal_dev_name), "%s", nm);
                    }
                }
            }
        }
    }
    int ok = (g_metal_dev != nil && g_metal_lib != nil) ? 1 : 0;
    pthread_mutex_unlock(&g_metal_mu);
    return ok;
}

int32_t metal_prep_available(void) {
    return metal_ensure_shared();
}

const char *metal_prep_device_name(void) {
    metal_ensure_shared();
    return g_metal_dev_name;
}

static void attach_rec709(CVPixelBufferRef pb) {
    CVBufferSetAttachment(pb, kCVImageBufferColorPrimariesKey, kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferTransferFunctionKey, kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
    CVBufferSetAttachment(pb, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
}

static CVPixelBufferPoolRef create_metal_iosurface_pool(int32_t width, int32_t height, OSType fmt) {
    int32_t align = 64;
    CFMutableDictionaryRef attrs = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 6, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    if (!attrs) return NULL;
    CFNumberRef cf_fmt = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &fmt);
    CFNumberRef cf_w = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &width);
    CFNumberRef cf_h = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &height);
    CFNumberRef cf_align = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &align);
    CFDictionaryRef io = CFDictionaryCreate(
        kCFAllocatorDefault, NULL, NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    CFDictionarySetValue(attrs, kCVPixelBufferPixelFormatTypeKey, cf_fmt);
    CFDictionarySetValue(attrs, kCVPixelBufferWidthKey, cf_w);
    CFDictionarySetValue(attrs, kCVPixelBufferHeightKey, cf_h);
    CFDictionarySetValue(attrs, kCVPixelBufferBytesPerRowAlignmentKey, cf_align);
    CFDictionarySetValue(attrs, kCVPixelBufferIOSurfacePropertiesKey, io);
    CFDictionarySetValue(attrs, kCVPixelBufferMetalCompatibilityKey, kCFBooleanTrue);

    CVPixelBufferPoolRef pool = NULL;
    CVPixelBufferPoolCreate(kCFAllocatorDefault, NULL, attrs, &pool);

    CFRelease(cf_fmt);
    CFRelease(cf_w);
    CFRelease(cf_h);
    CFRelease(cf_align);
    CFRelease(io);
    CFRelease(attrs);
    return pool;
}

static void build_barcode_u32(
    uint64_t frame_idx,
    uint64_t wall_unix_us,
    uint32_t *out_lo,
    uint32_t *out_mid,
    uint32_t *out_hi
) {
    uint8_t payload[10];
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

    *out_lo = ((uint32_t)payload[0] << 24) | ((uint32_t)payload[1] << 16) |
              ((uint32_t)payload[2] << 8) | (uint32_t)payload[3];
    *out_mid = ((uint32_t)payload[4] << 24) | ((uint32_t)payload[5] << 16) |
               ((uint32_t)payload[6] << 8) | (uint32_t)payload[7];
    *out_hi = ((uint32_t)payload[8] << 24) | ((uint32_t)payload[9] << 16);
}

static id<MTLComputePipelineState> make_pso(NSString *name) {
    id<MTLFunction> fn = [g_metal_lib newFunctionWithName:name];
    if (!fn) return nil;
    NSError *err = nil;
    return [g_metal_dev newComputePipelineStateWithFunction:fn error:&err];
}

@interface RhageMetalSurfaceSlot : NSObject
@property (nonatomic, assign) IOSurfaceID sid;
@property (nonatomic, strong) id<MTLTexture> tex0;
@property (nonatomic, strong) id<MTLTexture> tex1;
@property (nonatomic, assign) uint32_t oldX;
@property (nonatomic, assign) uint32_t oldY;
@property (nonatomic, assign) uint32_t oldW;
@property (nonatomic, assign) uint32_t oldH;
@property (nonatomic, assign) uint32_t oldBarW;
@end

@implementation RhageMetalSurfaceSlot
@end

@interface RhageMetalDemoPool : NSObject {
@public
    pthread_mutex_t mu;
    int32_t width;
    int32_t height;
    int32_t fmtMode;
    CVPixelBufferPoolRef pool;
}
@property (nonatomic, strong) id<MTLCommandQueue> queue;
@property (nonatomic, strong) id<MTLComputePipelineState> psoInit;
@property (nonatomic, strong) id<MTLComputePipelineState> psoRestore;
@property (nonatomic, strong) id<MTLComputePipelineState> psoBox;
@property (nonatomic, strong) id<MTLComputePipelineState> psoBar;
@property (nonatomic, strong) id<MTLTexture> static0;
@property (nonatomic, strong) id<MTLTexture> static1;
@property (nonatomic, strong) MTLTextureDescriptor *desc0;
@property (nonatomic, strong) MTLTextureDescriptor *desc1;
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, RhageMetalSurfaceSlot *> *slots;
@end

@implementation RhageMetalDemoPool

- (instancetype)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&mu, NULL);
        _slots = [NSMutableDictionary dictionaryWithCapacity:8];
    }
    return self;
}

- (void)dealloc {
    pthread_mutex_lock(&mu);
    [_slots removeAllObjects];
    if (pool) {
        CVPixelBufferPoolRelease(pool);
        pool = NULL;
    }
    pthread_mutex_unlock(&mu);
    pthread_mutex_destroy(&mu);
}

@end

MetalDemoPoolHandle *metal_demo_pool_create(int32_t width, int32_t height, int32_t fmt_mode) {
    if (width <= 0 || height <= 0) return NULL;
    if (!metal_ensure_shared()) return NULL;

    @autoreleasepool {
        RhageMetalDemoPool *h = [[RhageMetalDemoPool alloc] init];
        if (!h) return NULL;
        h->width = width;
        h->height = height;
        h->fmtMode = fmt_mode;

        OSType cv_fmt = kCVPixelFormatType_32BGRA;
        NSString *initName = @"init_static_bgra";
        NSString *restName = @"restore_rect_bgra";
        NSString *boxName = @"overlay_box_bgra";
        NSString *barName = @"overlay_barcode_bar_bgra";
        if (fmt_mode == METAL_DEMO_FMT_444F) {
            cv_fmt = kCVPixelFormatType_444YpCbCr8BiPlanarFullRange;
            initName = @"init_static_444f";
            restName = @"restore_rect_444f";
            boxName = @"overlay_box_444f";
            barName = @"overlay_barcode_bar_444f";
        } else if (fmt_mode == METAL_DEMO_FMT_420F) {
            cv_fmt = kCVPixelFormatType_420YpCbCr8BiPlanarFullRange;
            initName = @"init_static_420f";
            restName = @"restore_rect_420f";
            boxName = @"overlay_box_420f";
            barName = @"overlay_barcode_bar_420f";
        }

        h->pool = create_metal_iosurface_pool(width, height, cv_fmt);
        h.queue = [g_metal_dev newCommandQueue];
        h.psoInit = make_pso(initName);
        h.psoRestore = make_pso(restName);
        h.psoBox = make_pso(boxName);
        h.psoBar = make_pso(barName);

        if (!h->pool || !h.queue || !h.psoInit || !h.psoRestore || !h.psoBox || !h.psoBar) {
            return NULL;
        }

        if (fmt_mode == METAL_DEMO_FMT_BGRA) {
            MTLTextureDescriptor *st0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                           width:(NSUInteger)width
                                                                                          height:(NSUInteger)height
                                                                                       mipmapped:NO];
            st0.storageMode = MTLStorageModePrivate;
            st0.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
            h.static0 = [g_metal_dev newTextureWithDescriptor:st0];

            MTLTextureDescriptor *d0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                          width:(NSUInteger)width
                                                                                         height:(NSUInteger)height
                                                                                      mipmapped:NO];
            d0.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
            h.desc0 = d0;
        } else {
            NSUInteger uvW = (fmt_mode == METAL_DEMO_FMT_420F) ? (NSUInteger)((width + 1) / 2) : (NSUInteger)width;
            NSUInteger uvH = (fmt_mode == METAL_DEMO_FMT_420F) ? (NSUInteger)((height + 1) / 2) : (NSUInteger)height;

            MTLTextureDescriptor *st0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                           width:(NSUInteger)width
                                                                                          height:(NSUInteger)height
                                                                                       mipmapped:NO];
            st0.storageMode = MTLStorageModePrivate;
            st0.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
            h.static0 = [g_metal_dev newTextureWithDescriptor:st0];

            MTLTextureDescriptor *st1 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG8Unorm
                                                                                           width:uvW
                                                                                          height:uvH
                                                                                       mipmapped:NO];
            st1.storageMode = MTLStorageModePrivate;
            st1.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
            h.static1 = [g_metal_dev newTextureWithDescriptor:st1];

            MTLTextureDescriptor *d0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                          width:(NSUInteger)width
                                                                                         height:(NSUInteger)height
                                                                                      mipmapped:NO];
            d0.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
            h.desc0 = d0;

            MTLTextureDescriptor *d1 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG8Unorm
                                                                                          width:uvW
                                                                                         height:uvH
                                                                                      mipmapped:NO];
            d1.usage = MTLTextureUsageShaderWrite | MTLTextureUsageShaderRead;
            h.desc1 = d1;
        }

        if (!h.static0 || (fmt_mode != METAL_DEMO_FMT_BGRA && !h.static1)) {
            return NULL;
        }

        id<MTLCommandBuffer> cbuf = [h.queue commandBuffer];
        id<MTLComputeCommandEncoder> ce = [cbuf computeCommandEncoder];
        MetalInitParams ip = { (uint32_t)width, (uint32_t)height };
        [ce setComputePipelineState:h.psoInit];
        [ce setTexture:h.static0 atIndex:0];
        if (h.static1 != nil) {
            [ce setTexture:h.static1 atIndex:1];
        }
        [ce setBytes:&ip length:sizeof(ip) atIndex:0];
        [ce dispatchThreadgroups:MTLSizeMake((NSUInteger)((width + 15) / 16), (NSUInteger)((height + 15) / 16), 1)
           threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [ce endEncoding];
        [cbuf commit];
        [cbuf waitUntilCompleted];

        return (MetalDemoPoolHandle *)CFBridgingRetain(h);
    }
}

void metal_demo_pool_destroy(MetalDemoPoolHandle *pool) {
    if (!pool) return;
    @autoreleasepool {
        RhageMetalDemoPool *h = CFBridgingRelease(pool);
        (void)h;
    }
}

void *metal_demo_pool_next_frame(
    MetalDemoPoolHandle *pool,
    uint64_t frame_idx,
    uint64_t wall_unix_us,
    uint32_t *out_gen_us,
    uint32_t *out_gpu_us
) {
    if (!pool) return NULL;
    uint64_t t0_ns = metal_now_ns();
    CVPixelBufferRef pb = NULL;

    @autoreleasepool {
        RhageMetalDemoPool *h = (__bridge RhageMetalDemoPool *)pool;
        if (!h || !h->pool) return NULL;

        pthread_mutex_lock(&h->mu);
        if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, h->pool, &pb) != kCVReturnSuccess || pb == NULL) {
            pthread_mutex_unlock(&h->mu);
            return NULL;
        }

        int32_t w = h->width;
        int32_t hgt = h->height;
        int32_t is_biplanar = (h->fmtMode != METAL_DEMO_FMT_BGRA);

        IOSurfaceRef surf = CVPixelBufferGetIOSurface(pb);
        IOSurfaceID sid = surf ? IOSurfaceGetID(surf) : 0;

        RhageMetalSurfaceSlot *sl = (sid != 0) ? h.slots[@(sid)] : nil;
        int fresh = 0;
        id<MTLTexture> dst0 = nil;
        id<MTLTexture> dst1 = nil;

        attach_rec709(pb);

        if (sl != nil) {
            dst0 = sl.tex0;
            dst1 = sl.tex1;
        } else if (surf != NULL) {
            dst0 = [g_metal_dev newTextureWithDescriptor:h.desc0 iosurface:surf plane:0];
            if (is_biplanar) {
                dst1 = [g_metal_dev newTextureWithDescriptor:h.desc1 iosurface:surf plane:1];
            }
            fresh = 1;
            if (sid != 0 && h.slots.count < 32 && dst0 != nil && (!is_biplanar || dst1 != nil)) {
                sl = [[RhageMetalSurfaceSlot alloc] init];
                sl.sid = sid;
                sl.tex0 = dst0;
                sl.tex1 = dst1;
                h.slots[@(sid)] = sl;
            }
        }

        if (!dst0 || (is_biplanar && !dst1)) {
            CVPixelBufferRelease(pb);
            pthread_mutex_unlock(&h->mu);
            return NULL;
        }

        int32_t box_w = w / 5;
        int32_t box_h = hgt / 5;
        int32_t span_x = (w - box_w - 40 > 1) ? (w - box_w - 40) : 1;
        int32_t span_y = (hgt - box_h - 90 > 1) ? (hgt - box_h - 90) : 1;
        int32_t bx = 20 + (int32_t)((frame_idx * 9) % (uint64_t)span_x);
        int32_t by = 56 + (int32_t)((frame_idx * 5) % (uint64_t)span_y);
        int32_t bar_w = (int32_t)((frame_idx * 16) % (uint64_t)w);

        uint32_t ar = (uint32_t)(60 + ((frame_idx * 7) & 0x7F));
        uint32_t ag = (uint32_t)(140 + ((frame_idx * 3) & 0x5F));
        uint32_t ab = (uint32_t)(240 - ((frame_idx * 5) & 0x7F));
        double rf = (double)ar / 255.0;
        double gf = (double)ag / 255.0;
        double bf = (double)ab / 255.0;
        double yf = 0.2126 * rf + 0.7152 * gf + 0.0722 * bf;
        double uf = -0.114572106 * rf - 0.385427894 * gf + 0.5 * bf + 0.5;
        double vf = 0.5 * rf - 0.454152908 * gf - 0.045847092 * bf + 0.5;
        if (yf < 0.0) yf = 0.0; else if (yf > 1.0) yf = 1.0;
        if (uf < 0.0) uf = 0.0; else if (uf > 1.0) uf = 1.0;
        if (vf < 0.0) vf = 0.0; else if (vf > 1.0) vf = 1.0;

        MetalOverlayParams p;
        memset(&p, 0, sizeof(p));
        p.width = (uint32_t)w;
        p.height = (uint32_t)hgt;
        p.box_x = (uint32_t)bx;
        p.box_y = (uint32_t)by;
        p.box_w = (uint32_t)box_w;
        p.box_h = (uint32_t)box_h;
        p.old_x = sl ? sl.oldX : 0;
        p.old_y = sl ? sl.oldY : 0;
        p.old_w = sl ? sl.oldW : 0;
        p.old_h = sl ? sl.oldH : 0;
        p.bar_w = (uint32_t)bar_w;
        p.old_bar_w = sl ? sl.oldBarW : 0;
        p.box_r = ar;
        p.box_g = ag;
        p.box_b = ab;
        p.box_y_val = (uint32_t)(yf * 255.0 + 0.5);
        p.box_u_val = (uint32_t)(uf * 255.0 + 0.5);
        p.box_v_val = (uint32_t)(vf * 255.0 + 0.5);
        build_barcode_u32(frame_idx, wall_unix_us, &p.barcode_lo, &p.barcode_mid, &p.barcode_hi);

        id<MTLCommandBuffer> cbuf = [h.queue commandBufferWithUnretainedReferences];
        if (fresh) {
            id<MTLBlitCommandEncoder> blt = [cbuf blitCommandEncoder];
            [blt copyFromTexture:h.static0
                     sourceSlice:0
                     sourceLevel:0
                    sourceOrigin:MTLOriginMake(0, 0, 0)
                      sourceSize:MTLSizeMake((NSUInteger)w, (NSUInteger)hgt, 1)
                       toTexture:dst0
                destinationSlice:0
                destinationLevel:0
               destinationOrigin:MTLOriginMake(0, 0, 0)];
            if (is_biplanar) {
                NSUInteger uvW = (h->fmtMode == METAL_DEMO_FMT_420F) ? (NSUInteger)((w + 1) / 2) : (NSUInteger)w;
                NSUInteger uvH = (h->fmtMode == METAL_DEMO_FMT_420F) ? (NSUInteger)((hgt + 1) / 2) : (NSUInteger)hgt;
                [blt copyFromTexture:h.static1
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(0, 0, 0)
                          sourceSize:MTLSizeMake(uvW, uvH, 1)
                           toTexture:dst1
                    destinationSlice:0
                    destinationLevel:0
                   destinationOrigin:MTLOriginMake(0, 0, 0)];
            }
            [blt endEncoding];
        }

        id<MTLComputeCommandEncoder> ce = [cbuf computeCommandEncoder];
        [ce setTexture:h.static0 atIndex:0];
        if (is_biplanar) {
            [ce setTexture:h.static1 atIndex:1];
        }
        [ce setTexture:dst0 atIndex:2];
        if (is_biplanar) {
            [ce setTexture:dst1 atIndex:3];
        }
        [ce setBytes:&p length:sizeof(p) atIndex:0];

        if (!fresh && p.old_w > 0 && p.old_h > 0) {
            if (h->fmtMode == METAL_DEMO_FMT_420F) {
                uint32_t rx = p.old_x & ~1u;
                uint32_t ry = p.old_y & ~1u;
                uint32_t rw = ((p.old_x + p.old_w + 1u) & ~1u) - rx;
                uint32_t rh = ((p.old_y + p.old_h + 1u) & ~1u) - ry;
                p.old_x = rx;
                p.old_y = ry;
                p.old_w = rw;
                p.old_h = rh;
                [ce setBytes:&p length:sizeof(p) atIndex:0];
            }
            [ce setComputePipelineState:h.psoRestore];
            [ce dispatchThreadgroups:MTLSizeMake((p.old_w + 15u) / 16u, (p.old_h + 15u) / 16u, 1)
               threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        }

        [ce setComputePipelineState:h.psoBox];
        [ce dispatchThreadgroups:MTLSizeMake((p.box_w + 15u) / 16u, (p.box_h + 15u) / 16u, 1)
           threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];

        [ce setComputePipelineState:h.psoBar];
        uint32_t bar_span = (p.bar_w > p.old_bar_w) ? p.bar_w : p.old_bar_w;
        if (bar_span < 336u) bar_span = 336u;
        [ce dispatchThreadgroups:MTLSizeMake((bar_span + 15u) / 16u, (54u + 15u) / 16u, 1)
           threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [ce endEncoding];

        [cbuf commit];
        [cbuf waitUntilCompleted];

        if (sl != nil) {
            sl.oldX = (uint32_t)bx;
            sl.oldY = (uint32_t)by;
            sl.oldW = (uint32_t)box_w;
            sl.oldH = (uint32_t)box_h;
            sl.oldBarW = (uint32_t)bar_w;
        }

        if (out_gpu_us) {
            double gstart = cbuf.GPUStartTime;
            double gend = cbuf.GPUEndTime;
            *out_gpu_us = (gend > gstart) ? (uint32_t)((gend - gstart) * 1e6) : 0;
        }
        pthread_mutex_unlock(&h->mu);
    }

    if (out_gen_us) {
        *out_gen_us = (uint32_t)((metal_now_ns() - t0_ns) / 1000ULL);
    }
    return (void *)pb;
}

@interface RhageMetalScaler : NSObject {
@public
    pthread_mutex_t mu;
    int32_t dstW;
    int32_t dstH;
    int32_t dstFmtMode;
    CVPixelBufferPoolRef pool;
}
@property (nonatomic, strong) id<MTLCommandQueue> queue;
@property (nonatomic, strong) id<MTLComputePipelineState> psoBgra;
@property (nonatomic, strong) id<MTLComputePipelineState> psoBgraCsc;
@property (nonatomic, strong) id<MTLComputePipelineState> psoBiplanar;
@property (nonatomic, strong) MTLTextureDescriptor *dstDesc0;
@property (nonatomic, strong) MTLTextureDescriptor *dstDesc1;
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, RhageMetalSurfaceSlot *> *dstSlots;
@end

@implementation RhageMetalScaler

- (instancetype)init {
    self = [super init];
    if (self) {
        pthread_mutex_init(&mu, NULL);
        _dstSlots = [NSMutableDictionary dictionaryWithCapacity:8];
    }
    return self;
}

- (void)dealloc {
    pthread_mutex_lock(&mu);
    [_dstSlots removeAllObjects];
    if (pool) {
        CVPixelBufferPoolRelease(pool);
        pool = NULL;
    }
    pthread_mutex_unlock(&mu);
    pthread_mutex_destroy(&mu);
}

@end

MetalScalerHandle *metal_scaler_create(int32_t dst_width, int32_t dst_height, int32_t dst_fmt_mode) {
    if (dst_width <= 0 || dst_height <= 0) return NULL;
    if (!metal_ensure_shared()) return NULL;

    @autoreleasepool {
        RhageMetalScaler *s = [[RhageMetalScaler alloc] init];
        if (!s) return NULL;
        s->dstW = dst_width;
        s->dstH = dst_height;
        s->dstFmtMode = (dst_fmt_mode == METAL_DEMO_FMT_420F) ? METAL_DEMO_FMT_420F : METAL_DEMO_FMT_444F;

        OSType cv_fmt = (s->dstFmtMode == METAL_DEMO_FMT_420F)
            ? kCVPixelFormatType_420YpCbCr8BiPlanarFullRange
            : kCVPixelFormatType_444YpCbCr8BiPlanarFullRange;
        s->pool = create_metal_iosurface_pool(dst_width, dst_height, cv_fmt);
        s.queue = [g_metal_dev newCommandQueue];
        s.psoBgra = make_pso(s->dstFmtMode == METAL_DEMO_FMT_420F ? @"scale_bgra_to_420f" : @"scale_bgra_to_444f");
        if (s->dstFmtMode == METAL_DEMO_FMT_444F) {
            s.psoBgraCsc = make_pso(@"csc_bgra_to_444f");
        }
        s.psoBiplanar = make_pso(s->dstFmtMode == METAL_DEMO_FMT_420F ? @"scale_biplanar_to_420f" : @"scale_biplanar_to_444f");

        NSUInteger uvW = (s->dstFmtMode == METAL_DEMO_FMT_420F) ? (NSUInteger)((dst_width + 1) / 2) : (NSUInteger)dst_width;
        NSUInteger uvH = (s->dstFmtMode == METAL_DEMO_FMT_420F) ? (NSUInteger)((dst_height + 1) / 2) : (NSUInteger)dst_height;

        MTLTextureDescriptor *d0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                      width:(NSUInteger)dst_width
                                                                                     height:(NSUInteger)dst_height
                                                                                  mipmapped:NO];
        d0.usage = MTLTextureUsageShaderWrite;
        s.dstDesc0 = d0;

        MTLTextureDescriptor *d1 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG8Unorm
                                                                                      width:uvW
                                                                                     height:uvH
                                                                                  mipmapped:NO];
        d1.usage = MTLTextureUsageShaderWrite;
        s.dstDesc1 = d1;

        if (!s->pool || !s.queue || !s.psoBgra || !s.psoBiplanar) {
            return NULL;
        }
        return (MetalScalerHandle *)CFBridgingRetain(s);
    }
}

void metal_scaler_destroy(MetalScalerHandle *scaler) {
    if (!scaler) return;
    @autoreleasepool {
        RhageMetalScaler *s = CFBridgingRelease(scaler);
        (void)s;
    }
}

void *metal_scaler_convert(
    MetalScalerHandle *scaler,
    void *src_cv_pixel_buffer,
    uint32_t *out_us
) {
    if (!scaler || !src_cv_pixel_buffer) return NULL;
    uint64_t t0_ns = metal_now_ns();
    CVPixelBufferRef srcPB = (CVPixelBufferRef)src_cv_pixel_buffer;
    IOSurfaceRef srcSurf = CVPixelBufferGetIOSurface(srcPB);
    if (!srcSurf) return NULL;

    @autoreleasepool {
        RhageMetalScaler *s = (__bridge RhageMetalScaler *)scaler;
        if (!s || !s->pool) return NULL;

        pthread_mutex_lock(&s->mu);
        CVPixelBufferRef dstPB = NULL;
        if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, s->pool, &dstPB) != kCVReturnSuccess || dstPB == NULL) {
            pthread_mutex_unlock(&s->mu);
            return NULL;
        }
        IOSurfaceRef dstSurf = CVPixelBufferGetIOSurface(dstPB);
        if (!dstSurf) {
            CVPixelBufferRelease(dstPB);
            pthread_mutex_unlock(&s->mu);
            return NULL;
        }

        attach_rec709(dstPB);

        IOSurfaceID dstSid = IOSurfaceGetID(dstSurf);
        RhageMetalSurfaceSlot *sl = (dstSid != 0) ? s.dstSlots[@(dstSid)] : nil;
        id<MTLTexture> dstY = sl ? sl.tex0 : nil;
        id<MTLTexture> dstUV = sl ? sl.tex1 : nil;
        if (!dstY || !dstUV) {
            dstY = [g_metal_dev newTextureWithDescriptor:s.dstDesc0 iosurface:dstSurf plane:0];
            dstUV = [g_metal_dev newTextureWithDescriptor:s.dstDesc1 iosurface:dstSurf plane:1];
            if (dstSid != 0 && s.dstSlots.count < 16 && dstY != nil && dstUV != nil) {
                RhageMetalSurfaceSlot *newSl = [[RhageMetalSurfaceSlot alloc] init];
                newSl.sid = dstSid;
                newSl.tex0 = dstY;
                newSl.tex1 = dstUV;
                s.dstSlots[@(dstSid)] = newSl;
            }
        }

        OSType srcFmt = CVPixelBufferGetPixelFormatType(srcPB);
        size_t planes = CVPixelBufferGetPlaneCount(srcPB);
        size_t srcW = CVPixelBufferGetWidth(srcPB);
        size_t srcH = CVPixelBufferGetHeight(srcPB);
        id<MTLTexture> src0 = nil;
        id<MTLTexture> src1 = nil;

        if (planes >= 2) {
            MTLTextureDescriptor *sd0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                                                                           width:CVPixelBufferGetWidthOfPlane(srcPB, 0)
                                                                                          height:CVPixelBufferGetHeightOfPlane(srcPB, 0)
                                                                                       mipmapped:NO];
            sd0.usage = MTLTextureUsageShaderRead;
            MTLTextureDescriptor *sd1 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRG8Unorm
                                                                                           width:CVPixelBufferGetWidthOfPlane(srcPB, 1)
                                                                                          height:CVPixelBufferGetHeightOfPlane(srcPB, 1)
                                                                                       mipmapped:NO];
            sd1.usage = MTLTextureUsageShaderRead;
            src0 = [g_metal_dev newTextureWithDescriptor:sd0 iosurface:srcSurf plane:0];
            src1 = [g_metal_dev newTextureWithDescriptor:sd1 iosurface:srcSurf plane:1];
        } else if (srcFmt == kCVPixelFormatType_32BGRA) {
            MTLTextureDescriptor *sd0 = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                           width:srcW
                                                                                          height:srcH
                                                                                       mipmapped:NO];
            sd0.usage = MTLTextureUsageShaderRead;
            src0 = [g_metal_dev newTextureWithDescriptor:sd0 iosurface:srcSurf plane:0];
        }

        if (!dstY || !dstUV || !src0 || (planes >= 2 && !src1)) {
            CVPixelBufferRelease(dstPB);
            pthread_mutex_unlock(&s->mu);
            return NULL;
        }

        MetalScaleParams sp = { (uint32_t)s->dstW, (uint32_t)s->dstH };
        id<MTLCommandBuffer> cbuf = [s.queue commandBufferWithUnretainedReferences];
        id<MTLComputeCommandEncoder> ce = [cbuf computeCommandEncoder];
        if (planes >= 2) {
            [ce setComputePipelineState:s.psoBiplanar];
            [ce setTexture:src0 atIndex:0];
            [ce setTexture:src1 atIndex:1];
            [ce setTexture:dstY atIndex:2];
            [ce setTexture:dstUV atIndex:3];
            [ce setBytes:&sp length:sizeof(sp) atIndex:0];
            [ce dispatchThreadgroups:MTLSizeMake((NSUInteger)((s->dstW + 15) / 16), (NSUInteger)((s->dstH + 15) / 16), 1)
               threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        } else if (s.psoBgraCsc != nil && srcW == (size_t)s->dstW && srcH == (size_t)s->dstH) {
            NSUInteger xThreads = (NSUInteger)((s->dstW + 3) / 4);
            [ce setComputePipelineState:s.psoBgraCsc];
            [ce setTexture:src0 atIndex:0];
            [ce setTexture:dstY atIndex:1];
            [ce setTexture:dstUV atIndex:2];
            [ce setBytes:&sp length:sizeof(sp) atIndex:0];
            [ce dispatchThreadgroups:MTLSizeMake((xThreads + 15) / 16, (NSUInteger)((s->dstH + 15) / 16), 1)
               threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        } else {
            [ce setComputePipelineState:s.psoBgra];
            [ce setTexture:src0 atIndex:0];
            [ce setTexture:dstY atIndex:1];
            [ce setTexture:dstUV atIndex:2];
            [ce setBytes:&sp length:sizeof(sp) atIndex:0];
            [ce dispatchThreadgroups:MTLSizeMake((NSUInteger)((s->dstW + 15) / 16), (NSUInteger)((s->dstH + 15) / 16), 1)
               threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        }
        [ce endEncoding];
        [cbuf commit];
        [cbuf waitUntilCompleted];
        pthread_mutex_unlock(&s->mu);

        if (out_us) {
            *out_us = (uint32_t)((metal_now_ns() - t0_ns) / 1000ULL);
        }
        return (void *)dstPB;
    }
}

int32_t metal_inspect_demo_frame(
    void *cv_pixel_buffer,
    uint8_t out_barcode[10],
    int32_t *out_chroma_delta
) {
    if (!cv_pixel_buffer || !out_barcode) return -1;
    CVPixelBufferRef pb = (CVPixelBufferRef)cv_pixel_buffer;
    memset(out_barcode, 0, 10);
    if (out_chroma_delta) *out_chroma_delta = 0;

    int32_t w = (int32_t)CVPixelBufferGetWidth(pb);
    int32_t h = (int32_t)CVPixelBufferGetHeight(pb);
    if (w < 354 || h < 32) return -1;

    OSType pf = CVPixelBufferGetPixelFormatType(pb);
    int is_biplanar = (pf == kCVPixelFormatType_444YpCbCr8BiPlanarFullRange ||
                       pf == kCVPixelFormatType_444YpCbCr8BiPlanarVideoRange ||
                       pf == kCVPixelFormatType_420YpCbCr8BiPlanarFullRange ||
                       pf == kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange);
    int is_bgra = (pf == kCVPixelFormatType_32BGRA);
    if (!is_biplanar && !is_bgra) return -1;

    if (CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess) return -1;
    int32_t rc = 0;
    if (is_biplanar) {
        size_t planes = CVPixelBufferGetPlaneCount(pb);
        const uint8_t *y_base = (planes >= 2) ? (const uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 0) : NULL;
        size_t y_stride = (planes >= 2) ? CVPixelBufferGetBytesPerRowOfPlane(pb, 0) : 0;
        if (!y_base || y_stride < (size_t)w) {
            rc = -1;
        } else {
            for (int bit = 0; bit < 80; bit++) {
                int row = bit / 40;
                int col = bit % 40;
                int sx = 8 + col * 8 + 4;
                int sy = 8 + row * 12 + 6;
                uint8_t luma = y_base[(size_t)sy * y_stride + (size_t)sx];
                if (luma >= 128) {
                    out_barcode[bit >> 3] |= (uint8_t)(1u << (7 - (bit & 7)));
                }
            }
            if (out_chroma_delta &&
                CVPixelBufferGetWidthOfPlane(pb, 1) == (size_t)w &&
                CVPixelBufferGetHeightOfPlane(pb, 1) >= 32) {
                const uint8_t *uv_base = (const uint8_t *)CVPixelBufferGetBaseAddressOfPlane(pb, 1);
                size_t uv_stride = CVPixelBufferGetBytesPerRowOfPlane(pb, 1);
                if (uv_base && uv_stride >= (size_t)w * 2) {
                    const uint8_t *row_uv = uv_base + (size_t)16 * uv_stride;
                    int32_t cb_even = row_uv[352 * 2];
                    int32_t cr_even = row_uv[352 * 2 + 1];
                    int32_t cb_odd = row_uv[353 * 2];
                    int32_t cr_odd = row_uv[353 * 2 + 1];
                    int32_t dcb = cb_odd - cb_even; if (dcb < 0) dcb = -dcb;
                    int32_t dcr = cr_odd - cr_even; if (dcr < 0) dcr = -dcr;
                    *out_chroma_delta = dcb + dcr;
                }
            }
        }
    } else {
        const uint8_t *base = (const uint8_t *)CVPixelBufferGetBaseAddress(pb);
        size_t stride = CVPixelBufferGetBytesPerRow(pb);
        if (!base || stride < (size_t)w * 4) {
            rc = -1;
        } else {
            for (int bit = 0; bit < 80; bit++) {
                int row = bit / 40;
                int col = bit % 40;
                int sx = 8 + col * 8 + 4;
                int sy = 8 + row * 12 + 6;
                const uint8_t *px = base + (size_t)sy * stride + (size_t)sx * 4;
                if (px[1] >= 128) {
                    out_barcode[bit >> 3] |= (uint8_t)(1u << (7 - (bit & 7)));
                }
            }
            if (out_chroma_delta) {
                const uint8_t *row_px = base + (size_t)16 * stride;
                int32_t dr = (int32_t)row_px[353 * 4 + 2] - (int32_t)row_px[352 * 4 + 2];
                if (dr < 0) dr = -dr;
                *out_chroma_delta = dr;
            }
        }
    }
    CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    return rc;
}

uint32_t metal_pixel_buffer_format(void *cv_pixel_buffer) {
    if (!cv_pixel_buffer) return 0;
    return (uint32_t)CVPixelBufferGetPixelFormatType((CVPixelBufferRef)cv_pixel_buffer);
}
