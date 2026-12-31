#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cursor_darwin.h"

static int32_t rhage_darwin_render_cgimage_cursor(
    CGImageRef cg_img,
    double pt_w,
    double pt_h,
    double hot_x,
    double hot_y,
    uint8_t *out_rgba,
    int32_t max_rgba,
    PulseDarwinCursor *out
) {
    if (!cg_img || !out_rgba || !out || max_rgba <= 0) return -1;

    int32_t out_w = (int32_t)CGImageGetWidth(cg_img);
    int32_t out_h = (int32_t)CGImageGetHeight(cg_img);
    if (out_w <= 0 || out_h <= 0) {
        out_w = (int32_t)llround(pt_w);
        out_h = (int32_t)llround(pt_h);
    }
    if (out_w <= 0 || out_h <= 0) return 0;

    if (out_w > RHAGE_CURSOR_DARWIN_MAX_DIM || out_h > RHAGE_CURSOR_DARWIN_MAX_DIM) {
        int32_t longest = (out_w > out_h) ? out_w : out_h;
        double scale = (double)RHAGE_CURSOR_DARWIN_MAX_DIM / (double)longest;
        out_w = (int32_t)llround((double)out_w * scale);
        out_h = (int32_t)llround((double)out_h * scale);
        if (out_w < 1) out_w = 1;
        if (out_h < 1) out_h = 1;
        if (out_w > RHAGE_CURSOR_DARWIN_MAX_DIM) out_w = RHAGE_CURSOR_DARWIN_MAX_DIM;
        if (out_h > RHAGE_CURSOR_DARWIN_MAX_DIM) out_h = RHAGE_CURSOR_DARWIN_MAX_DIM;
    }

    int32_t nbytes = out_w * out_h * 4;
    if (nbytes <= 0 || nbytes > max_rgba) return -1;
    memset(out_rgba, 0, (size_t)nbytes);

    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!cs) cs = CGColorSpaceCreateDeviceRGB();
    if (!cs) return -1;

    CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | (CGBitmapInfo)kCGBitmapByteOrder32Big;
    CGContextRef ctx = CGBitmapContextCreate(out_rgba, (size_t)out_w, (size_t)out_h, 8, (size_t)out_w * 4, cs, bi);
    CGColorSpaceRelease(cs);
    if (!ctx) return -1;

    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, (CGFloat)out_w, (CGFloat)out_h), cg_img);
    CGContextRelease(ctx);

    int32_t npix = out_w * out_h;
    for (int32_t i = 0; i < npix; i++) {
        uint8_t *p = out_rgba + (size_t)i * 4;
        uint8_t a = p[3];
        if (a == 0) {
            p[0] = 0;
            p[1] = 0;
            p[2] = 0;
        } else if (a < 255) {
            int r = ((int)p[0] * 255 + (int)(a / 2)) / (int)a;
            int g = ((int)p[1] * 255 + (int)(a / 2)) / (int)a;
            int b = ((int)p[2] * 255 + (int)(a / 2)) / (int)a;
            p[0] = (uint8_t)(r > 255 ? 255 : r);
            p[1] = (uint8_t)(g > 255 ? 255 : g);
            p[2] = (uint8_t)(b > 255 ? 255 : b);
        }
    }

    double sx = (pt_w > 0.0) ? ((double)out_w / pt_w) : 1.0;
    double sy = (pt_h > 0.0) ? ((double)out_h / pt_h) : 1.0;
    int32_t hx = (int32_t)llround(hot_x * sx);
    int32_t hy = (int32_t)llround(hot_y * sy);
    if (hx < 0) hx = 0;
    if (hx >= out_w) hx = out_w - 1;
    if (hy < 0) hy = 0;
    if (hy >= out_h) hy = out_h - 1;

    out->hot_x = (uint16_t)hx;
    out->hot_y = (uint16_t)hy;
    out->width = (uint16_t)out_w;
    out->height = (uint16_t)out_h;
    out->rgba_len = (uint32_t)nbytes;
    return nbytes;
}

int32_t pulse_darwin_capture_cursor(uint8_t *out_rgba, int32_t max_rgba, PulseDarwinCursor *out) {
    if (!out_rgba || !out || max_rgba <= 0) return -1;
    memset(out, 0, sizeof(*out));

    @autoreleasepool {
        (void)CGMainDisplayID();
        NSCursor *cursor = [NSCursor currentSystemCursor];
        if (cursor == nil) cursor = [NSCursor arrowCursor];
        if (cursor == nil) return 0;

        NSImage *img = [cursor image];
        if (img == nil) return 0;

        NSSize pt_size = [img size];
        NSPoint hot = [cursor hotSpot];
        if (pt_size.width <= 0.0 || pt_size.height <= 0.0) return 0;

        NSRect proposed = NSMakeRect(0.0, 0.0, pt_size.width, pt_size.height);
        CGImageRef cg_img = [img CGImageForProposedRect:&proposed context:nil hints:nil];
        if (cg_img == NULL) return 0;

        return rhage_darwin_render_cgimage_cursor(
            cg_img,
            (double)pt_size.width,
            (double)pt_size.height,
            (double)hot.x,
            (double)hot.y,
            out_rgba,
            max_rgba,
            out
        );
    }
}

int32_t pulse_darwin_test_render_synthetic_cursor(
    int32_t src_w,
    int32_t src_h,
    double pt_w,
    double pt_h,
    double hot_x,
    double hot_y,
    uint8_t premul_r,
    uint8_t premul_g,
    uint8_t premul_b,
    uint8_t alpha,
    uint8_t *out_rgba,
    int32_t max_rgba,
    PulseDarwinCursor *out
) {
    if (src_w <= 0 || src_h <= 0 || src_w > 512 || src_h > 512 || !out_rgba || !out) return -1;
    memset(out, 0, sizeof(*out));

    @autoreleasepool {
        size_t src_bytes = (size_t)src_w * (size_t)src_h * 4;
        uint8_t *src_buf = (uint8_t *)malloc(src_bytes);
        if (!src_buf) return -1;
        for (int32_t i = 0; i < src_w * src_h; i++) {
            src_buf[i * 4 + 0] = premul_r;
            src_buf[i * 4 + 1] = premul_g;
            src_buf[i * 4 + 2] = premul_b;
            src_buf[i * 4 + 3] = alpha;
        }

        CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        if (!cs) cs = CGColorSpaceCreateDeviceRGB();
        if (!cs) {
            free(src_buf);
            return -1;
        }

        CGBitmapInfo bi = (CGBitmapInfo)kCGImageAlphaPremultipliedLast | (CGBitmapInfo)kCGBitmapByteOrder32Big;
        CGContextRef src_ctx = CGBitmapContextCreate(src_buf, (size_t)src_w, (size_t)src_h, 8, (size_t)src_w * 4, cs, bi);
        CGColorSpaceRelease(cs);
        if (!src_ctx) {
            free(src_buf);
            return -1;
        }

        CGImageRef cg_img = CGBitmapContextCreateImage(src_ctx);
        CGContextRelease(src_ctx);
        free(src_buf);
        if (!cg_img) return -1;

        int32_t rc = rhage_darwin_render_cgimage_cursor(cg_img, pt_w, pt_h, hot_x, hot_y, out_rgba, max_rgba, out);
        CGImageRelease(cg_img);
        return rc;
    }
}
