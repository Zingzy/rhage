#import <AppKit/AppKit.h>
#import <Foundation/Foundation.h>

#include <stdlib.h>
#include <string.h>

#include "clipboard_darwin.h"

int64_t pulse_darwin_pasteboard_change_count(void) {
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) return 0;
        return (int64_t)[pb changeCount];
    }
}

int32_t pulse_darwin_pasteboard_read_string(char **out_utf8, int32_t max_bytes) {
    if (!out_utf8) return -1;
    *out_utf8 = NULL;

    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) return 0;
        NSString *str = [pb stringForType:NSPasteboardTypeString];
        if (str == nil || [str length] == 0) return 0;
        const char *utf8 = [str UTF8String];
        if (!utf8) return 0;
        size_t len = strlen(utf8);
        if (max_bytes > 0 && len > (size_t)max_bytes) {
            len = (size_t)max_bytes;
            while (len > 0 && (((unsigned char)utf8[len]) & 0xC0) == 0x80) len--;
        }
        char *copy = (char *)malloc(len + 1);
        if (!copy) return -1;
        memcpy(copy, utf8, len);
        copy[len] = '\0';
        *out_utf8 = copy;
        return (int32_t)len;
    }
}

int32_t pulse_darwin_pasteboard_read_into(char *out_buf, int32_t max_bytes) {
    if (!out_buf || max_bytes <= 0) return -1;
    out_buf[0] = '\0';
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) return 0;
        NSString *str = [pb stringForType:NSPasteboardTypeString];
        if (str == nil || [str length] == 0) return 0;
        const char *utf8 = [str UTF8String];
        if (!utf8) return 0;
        size_t len = strlen(utf8);
        if (len > (size_t)max_bytes) {
            len = (size_t)max_bytes;
            while (len > 0 && (((unsigned char)utf8[len]) & 0xC0) == 0x80) len--;
        }
        memcpy(out_buf, utf8, len);
        return (int32_t)len;
    }
}

void pulse_darwin_pasteboard_free_string(char *utf8) {
    free(utf8);
}

int32_t pulse_darwin_pasteboard_write_string(const char *utf8, int32_t len) {
    @autoreleasepool {
        NSPasteboard *pb = [NSPasteboard generalPasteboard];
        if (pb == nil) return -1;
        NSString *str = @"";
        if (utf8 && len > 0) {
            str = [[NSString alloc] initWithBytes:utf8 length:(NSUInteger)len encoding:NSUTF8StringEncoding];
            if (str == nil) return -1;
        }
        [pb clearContents];
        BOOL ok = [pb setString:str forType:NSPasteboardTypeString];
        return ok ? 0 : -1;
    }
}
