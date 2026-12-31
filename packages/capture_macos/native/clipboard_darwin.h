#ifndef RHAGE_CLIPBOARD_DARWIN_H
#define RHAGE_CLIPBOARD_DARWIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int64_t pulse_darwin_pasteboard_change_count(void);
int32_t pulse_darwin_pasteboard_read_string(char **out_utf8, int32_t max_bytes);
int32_t pulse_darwin_pasteboard_read_into(char *out_buf, int32_t max_bytes);
void pulse_darwin_pasteboard_free_string(char *utf8);
int32_t pulse_darwin_pasteboard_write_string(const char *utf8, int32_t len);

#ifdef __cplusplus
}
#endif

#endif
