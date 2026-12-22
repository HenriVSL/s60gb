/* scaler.h - scale the 160x144 RGB565 Game Boy frame onto a device
 * screen (nearest neighbour with precomputed tables). libc-free. */
#ifndef SCALER_H
#define SCALER_H

#include "../core/gb.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    SCALE_FIT = 0,     /* keep aspect, fill height (267x240 on E72) */
    SCALE_SHARP,       /* integer-ish 1.5x (240x216) */
    SCALE_STRETCH,     /* fill the whole screen */
    SCALE_1X,          /* unscaled, centered */
    SCALE_COUNT
};

enum { PIX_RGB565 = 0, PIX_XRGB8888 = 1 };

#define SCALER_MAX_W 640
#define SCALER_MAX_H 480

typedef struct {
    int screen_w, screen_h;
    int format;          /* PIX_* */
    int mode;            /* SCALE_* */
    int out_x, out_y, out_w, out_h;
    gb_u8 xmap[SCALER_MAX_W];
    gb_u8 ymap[SCALER_MAX_H];
    gb_u32 border;       /* colour of the area around the image */
} scaler_t;

const char *scaler_mode_name(int mode);
void scaler_init(scaler_t *s, int screen_w, int screen_h, int format, int mode);
/* dst points at pixel (0,0) of the screen, stride in bytes.
 * Clears borders too when clear_border is set. */
void scaler_blit(const scaler_t *s, const gb_u16 *src, void *dst, int stride, int clear_border);

#ifdef __cplusplus
}
#endif

#endif
