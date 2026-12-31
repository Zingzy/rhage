#import <ApplicationServices/ApplicationServices.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>

#include <math.h>
#include <pthread.h>
#include <stdlib.h>

#include "input_darwin.h"

int32_t sck_preflight_screen_capture(void) {
    return CGPreflightScreenCaptureAccess() ? 1 : 0;
}

int32_t cg_preflight_accessibility(void) {
    return AXIsProcessTrusted() ? 1 : 0;
}

struct CGInputHandle {
    pthread_mutex_t mu;
    CGEventSourceRef source;
    uint32_t pressed_buttons;
    CGEventFlags mod_flags;
    CGPoint last_pt;
};

static double clamp01(double v) {
    if (isnan(v) || isinf(v) || v < 0.0) return 0.0;
    if (v > 1.0) return 1.0;
    return v;
}

static CGPoint map_norm_point(double nx, double ny) {
    CGRect bounds = CGDisplayBounds(CGMainDisplayID());
    return CGPointMake(
        bounds.origin.x + clamp01(nx) * bounds.size.width,
        bounds.origin.y + clamp01(ny) * bounds.size.height
    );
}

static int x11_keysym_to_macos_keycode(uint32_t ks, int *is_modifier, CGEventFlags *mod_bit) {
    *is_modifier = 0;
    *mod_bit = 0;

    switch (ks) {
        case 0xff08: return 0x33;
        case 0xff09: return 0x30;
        case 0xff0d: return 0x24;
        case 0xff1b: return 0x35;
        case 0xffff: return 0x75;
        case 0xff50: return 0x73;
        case 0xff51: return 0x7B;
        case 0xff52: return 0x7E;
        case 0xff53: return 0x7C;
        case 0xff54: return 0x7D;
        case 0xff55: return 0x74;
        case 0xff56: return 0x79;
        case 0xff57: return 0x77;
        case 0xffbe: return 0x7A;
        case 0xffbf: return 0x78;
        case 0xffc0: return 0x63;
        case 0xffc1: return 0x76;
        case 0xffc2: return 0x60;
        case 0xffc3: return 0x61;
        case 0xffc4: return 0x62;
        case 0xffc5: return 0x64;
        case 0xffc6: return 0x65;
        case 0xffc7: return 0x6D;
        case 0xffc8: return 0x67;
        case 0xffc9: return 0x6F;
        case 0xffe1: *is_modifier = 1; *mod_bit = kCGEventFlagMaskShift;     return 0x38;
        case 0xffe2: *is_modifier = 1; *mod_bit = kCGEventFlagMaskShift;     return 0x3C;
        case 0xffe3: *is_modifier = 1; *mod_bit = kCGEventFlagMaskControl;   return 0x3B;
        case 0xffe4: *is_modifier = 1; *mod_bit = kCGEventFlagMaskControl;   return 0x3E;
        case 0xffe9: *is_modifier = 1; *mod_bit = kCGEventFlagMaskAlternate; return 0x3A;
        case 0xffea: *is_modifier = 1; *mod_bit = kCGEventFlagMaskAlternate; return 0x3D;
        case 0xffeb: *is_modifier = 1; *mod_bit = kCGEventFlagMaskCommand;   return 0x37;
        case 0xffec: *is_modifier = 1; *mod_bit = kCGEventFlagMaskCommand;   return 0x36;
        case 'a': case 'A': return 0x00;
        case 's': case 'S': return 0x01;
        case 'd': case 'D': return 0x02;
        case 'f': case 'F': return 0x03;
        case 'h': case 'H': return 0x04;
        case 'g': case 'G': return 0x05;
        case 'z': case 'Z': return 0x06;
        case 'x': case 'X': return 0x07;
        case 'c': case 'C': return 0x08;
        case 'v': case 'V': return 0x09;
        case 'b': case 'B': return 0x0B;
        case 'q': case 'Q': return 0x0C;
        case 'w': case 'W': return 0x0D;
        case 'e': case 'E': return 0x0E;
        case 'r': case 'R': return 0x0F;
        case 'y': case 'Y': return 0x10;
        case 't': case 'T': return 0x11;
        case 'o': case 'O': return 0x1F;
        case 'u': case 'U': return 0x20;
        case 'i': case 'I': return 0x22;
        case 'p': case 'P': return 0x23;
        case 'l': case 'L': return 0x25;
        case 'j': case 'J': return 0x26;
        case 'k': case 'K': return 0x28;
        case 'n': case 'N': return 0x2D;
        case 'm': case 'M': return 0x2E;
        case '1': case '!': return 0x12;
        case '2': case '@': return 0x13;
        case '3': case '#': return 0x14;
        case '4': case '$': return 0x15;
        case '5': case '%': return 0x17;
        case '6': case '^': return 0x16;
        case '7': case '&': return 0x1A;
        case '8': case '*': return 0x1C;
        case '9': case '(': return 0x19;
        case '0': case ')': return 0x1D;
        case '-': case '_': return 0x1B;
        case '=': case '+': return 0x18;
        case '[': case '{': return 0x21;
        case ']': case '}': return 0x1E;
        case '\\': case '|': return 0x2A;
        case ';': case ':': return 0x29;
        case '\'': case '"': return 0x27;
        case ',': case '<': return 0x2B;
        case '.': case '>': return 0x2F;
        case '/': case '?': return 0x2C;
        case '`': case '~': return 0x32;
        case ' ': return 0x31;
        default: return -1;
    }
}

CGInputHandle *cg_input_create(void) {
    CGInputHandle *inp = (CGInputHandle *)calloc(1, sizeof(CGInputHandle));
    if (!inp) return NULL;
    pthread_mutex_init(&inp->mu, NULL);
    inp->source = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    CGRect b = CGDisplayBounds(CGMainDisplayID());
    inp->last_pt = CGPointMake(b.origin.x + b.size.width * 0.5, b.origin.y + b.size.height * 0.5);
    return inp;
}

void cg_input_destroy(CGInputHandle *inp) {
    if (!inp) return;
    cg_input_release_all(inp);
    pthread_mutex_lock(&inp->mu);
    if (inp->source) {
        CFRelease(inp->source);
        inp->source = NULL;
    }
    pthread_mutex_unlock(&inp->mu);
    pthread_mutex_destroy(&inp->mu);
    free(inp);
}

void cg_input_move(CGInputHandle *inp, double nx, double ny) {
    if (!inp || !AXIsProcessTrusted()) return;
    pthread_mutex_lock(&inp->mu);
    CGPoint pt = map_norm_point(nx, ny);
    inp->last_pt = pt;

    CGEventType ev_type = kCGEventMouseMoved;
    CGMouseButton btn = kCGMouseButtonLeft;
    if (inp->pressed_buttons & 1u) {
        ev_type = kCGEventLeftMouseDragged;
        btn = kCGMouseButtonLeft;
    } else if (inp->pressed_buttons & 4u) {
        ev_type = kCGEventRightMouseDragged;
        btn = kCGMouseButtonRight;
    } else if (inp->pressed_buttons & 2u) {
        ev_type = kCGEventOtherMouseDragged;
        btn = kCGMouseButtonCenter;
    }

    CGEventRef ev = CGEventCreateMouseEvent(inp->source, ev_type, pt, btn);
    if (ev) {
        CGEventSetFlags(ev, inp->mod_flags);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    pthread_mutex_unlock(&inp->mu);
}

void cg_input_button(CGInputHandle *inp, uint8_t button, int32_t down, double nx, double ny) {
    if (!inp || !AXIsProcessTrusted()) return;
    pthread_mutex_lock(&inp->mu);
    CGPoint pt = map_norm_point(nx, ny);
    inp->last_pt = pt;

    CGEventType ev_type;
    CGMouseButton cg_btn;
    uint32_t bit;
    if (button == 3) {
        ev_type = down ? kCGEventRightMouseDown : kCGEventRightMouseUp;
        cg_btn = kCGMouseButtonRight;
        bit = 4u;
    } else if (button == 2) {
        ev_type = down ? kCGEventOtherMouseDown : kCGEventOtherMouseUp;
        cg_btn = kCGMouseButtonCenter;
        bit = 2u;
    } else {
        ev_type = down ? kCGEventLeftMouseDown : kCGEventLeftMouseUp;
        cg_btn = kCGMouseButtonLeft;
        bit = 1u;
    }

    if (down) inp->pressed_buttons |= bit;
    else inp->pressed_buttons &= ~bit;

    CGEventRef ev = CGEventCreateMouseEvent(inp->source, ev_type, pt, cg_btn);
    if (ev) {
        CGEventSetFlags(ev, inp->mod_flags);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    pthread_mutex_unlock(&inp->mu);
}

void cg_input_wheel(CGInputHandle *inp, int32_t dx, int32_t dy) {
    if (!inp || !AXIsProcessTrusted()) return;
    pthread_mutex_lock(&inp->mu);
    CGEventRef ev = CGEventCreateScrollWheelEvent(inp->source, kCGScrollEventUnitLine, 2, -dy, -dx);
    if (ev) {
        CGEventSetFlags(ev, inp->mod_flags);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    pthread_mutex_unlock(&inp->mu);
}

void cg_input_wheel_pixels(CGInputHandle *inp, int32_t has_pos, double nx, double ny, double dx, double dy) {
    if (!inp || !AXIsProcessTrusted()) return;
    pthread_mutex_lock(&inp->mu);
    if (has_pos) {
        CGPoint pt = map_norm_point(nx, ny);
        inp->last_pt = pt;
        CGEventRef mv = CGEventCreateMouseEvent(inp->source, kCGEventMouseMoved, pt, kCGMouseButtonLeft);
        if (mv) {
            CGEventSetFlags(mv, inp->mod_flags);
            CGEventPost(kCGHIDEventTap, mv);
            CFRelease(mv);
        }
    }
    if (isnan(dx) || isinf(dx)) dx = 0.0;
    if (isnan(dy) || isinf(dy)) dy = 0.0;
    int32_t wy = (int32_t)llround(-dy);
    int32_t wx = (int32_t)llround(-dx);
    if (wy > 500) wy = 500;
    if (wy < -500) wy = -500;
    if (wx > 500) wx = 500;
    if (wx < -500) wx = -500;

    CGEventRef ev = CGEventCreateScrollWheelEvent(inp->source, kCGScrollEventUnitPixel, 2, wy, wx);
    if (ev) {
        CGEventSetFlags(ev, inp->mod_flags);
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    pthread_mutex_unlock(&inp->mu);
}

void cg_input_key(CGInputHandle *inp, uint32_t keysym, int32_t down) {
    if (!inp || !AXIsProcessTrusted()) return;
    pthread_mutex_lock(&inp->mu);

    int is_mod = 0;
    CGEventFlags mod_bit = 0;
    int vk = x11_keysym_to_macos_keycode(keysym, &is_mod, &mod_bit);

    if (is_mod) {
        if (down) inp->mod_flags |= mod_bit;
        else inp->mod_flags &= ~mod_bit;
        CGEventRef ev = CGEventCreateKeyboardEvent(inp->source, (CGKeyCode)vk, down ? true : false);
        if (ev) {
            CGEventSetType(ev, kCGEventFlagsChanged);
            CGEventSetFlags(ev, inp->mod_flags);
            CGEventPost(kCGHIDEventTap, ev);
            CFRelease(ev);
        }
        pthread_mutex_unlock(&inp->mu);
        return;
    }

    if (vk >= 0) {
        CGEventRef ev = CGEventCreateKeyboardEvent(inp->source, (CGKeyCode)vk, down ? true : false);
        if (ev) {
            CGEventSetFlags(ev, inp->mod_flags);
            CGEventPost(kCGHIDEventTap, ev);
            CFRelease(ev);
        }
        pthread_mutex_unlock(&inp->mu);
        return;
    }

    uint32_t cp = (keysym > 0x01000000u) ? (keysym - 0x01000000u) : keysym;
    if (cp >= 0x20 && cp <= 0xFFFF) {
        UniChar uc = (UniChar)cp;
        CGEventRef ev = CGEventCreateKeyboardEvent(inp->source, 0, down ? true : false);
        if (ev) {
            CGEventSetFlags(ev, inp->mod_flags);
            CGEventKeyboardSetUnicodeString(ev, 1, &uc);
            CGEventPost(kCGHIDEventTap, ev);
            CFRelease(ev);
        }
    }
    pthread_mutex_unlock(&inp->mu);
}

void cg_input_paste(CGInputHandle *inp, const char *utf8_text) {
    if (!inp || !utf8_text || !utf8_text[0] || !AXIsProcessTrusted()) return;
    @autoreleasepool {
        NSString *str = [NSString stringWithUTF8String:utf8_text];
        if (!str || [str length] == 0) return;
        NSUInteger len = [str length];
        pthread_mutex_lock(&inp->mu);
        UniChar chunk[16];
        NSUInteger idx = 0;
        while (idx < len) {
            NSUInteger n = len - idx;
            if (n > 16) n = 16;
            [str getCharacters:chunk range:NSMakeRange(idx, n)];
            CGEventRef downEv = CGEventCreateKeyboardEvent(inp->source, 0, true);
            CGEventRef upEv = CGEventCreateKeyboardEvent(inp->source, 0, false);
            if (downEv) {
                CGEventKeyboardSetUnicodeString(downEv, (UniCharCount)n, chunk);
                CGEventPost(kCGHIDEventTap, downEv);
                CFRelease(downEv);
            }
            if (upEv) {
                CGEventKeyboardSetUnicodeString(upEv, (UniCharCount)n, chunk);
                CGEventPost(kCGHIDEventTap, upEv);
                CFRelease(upEv);
            }
            idx += n;
        }
        pthread_mutex_unlock(&inp->mu);
    }
}

void cg_input_release_all(CGInputHandle *inp) {
    if (!inp) return;
    pthread_mutex_lock(&inp->mu);
    if (AXIsProcessTrusted() && inp->pressed_buttons != 0) {
        if (inp->pressed_buttons & 1u) {
            CGEventRef ev = CGEventCreateMouseEvent(inp->source, kCGEventLeftMouseUp, inp->last_pt, kCGMouseButtonLeft);
            if (ev) { CGEventPost(kCGHIDEventTap, ev); CFRelease(ev); }
        }
        if (inp->pressed_buttons & 2u) {
            CGEventRef ev = CGEventCreateMouseEvent(inp->source, kCGEventOtherMouseUp, inp->last_pt, kCGMouseButtonCenter);
            if (ev) { CGEventPost(kCGHIDEventTap, ev); CFRelease(ev); }
        }
        if (inp->pressed_buttons & 4u) {
            CGEventRef ev = CGEventCreateMouseEvent(inp->source, kCGEventRightMouseUp, inp->last_pt, kCGMouseButtonRight);
            if (ev) { CGEventPost(kCGHIDEventTap, ev); CFRelease(ev); }
        }
    }
    if (AXIsProcessTrusted() && inp->mod_flags != 0) {
        static const struct {
            CGEventFlags bit;
            CGKeyCode vk;
        } mods[] = {
            { kCGEventFlagMaskShift,     0x38 },
            { kCGEventFlagMaskControl,   0x3B },
            { kCGEventFlagMaskAlternate, 0x3A },
            { kCGEventFlagMaskCommand,   0x37 },
        };
        CGEventFlags remaining = inp->mod_flags;
        for (size_t i = 0; i < sizeof(mods) / sizeof(mods[0]); i++) {
            if (remaining & mods[i].bit) {
                remaining &= ~mods[i].bit;
                CGEventRef ev = CGEventCreateKeyboardEvent(inp->source, mods[i].vk, false);
                if (ev) {
                    CGEventSetType(ev, kCGEventFlagsChanged);
                    CGEventSetFlags(ev, remaining);
                    CGEventPost(kCGHIDEventTap, ev);
                    CFRelease(ev);
                }
            }
        }
    }
    inp->pressed_buttons = 0;
    inp->mod_flags = 0;
    pthread_mutex_unlock(&inp->mu);
}
