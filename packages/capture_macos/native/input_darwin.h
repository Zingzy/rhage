#ifndef RHAGE_INPUT_DARWIN_H
#define RHAGE_INPUT_DARWIN_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CGInputHandle CGInputHandle;

int32_t sck_preflight_screen_capture(void);
int32_t cg_preflight_accessibility(void);

CGInputHandle *cg_input_create(void);
void cg_input_destroy(CGInputHandle *inp);
void cg_input_move(CGInputHandle *inp, double nx, double ny);
void cg_input_button(CGInputHandle *inp, uint8_t button, int32_t down, double nx, double ny);
void cg_input_wheel(CGInputHandle *inp, int32_t dx, int32_t dy);
void cg_input_wheel_pixels(CGInputHandle *inp, int32_t has_pos, double nx, double ny, double dx, double dy);
void cg_input_key(CGInputHandle *inp, uint32_t keysym, int32_t down);
void cg_input_paste(CGInputHandle *inp, const char *utf8_text);
void cg_input_release_all(CGInputHandle *inp);

#ifdef __cplusplus
}
#endif

#endif
