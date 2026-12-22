#include "scaler.h"

const char *scaler_mode_name(int mode)
{
    switch (mode) {
    case SCALE_FIT: return "Fit screen";
    case SCALE_SHARP: return "1.5x sharp";
    case SCALE_STRETCH: return "Stretch";
    default: return "Original size";
    }
}

void scaler_init(scaler_t *s, int screen_w, int screen_h, int format, int mode)
{
    int i;
    if (screen_w > SCALER_MAX_W) screen_w = SCALER_MAX_W;
    if (screen_h > SCALER_MAX_H) screen_h = SCALER_MAX_H;
    s->screen_w = screen_w;
    s->screen_h = screen_h;
    s->format = format;
    s->mode = mode;
    s->border = 0;
    switch (mode) {
    case SCALE_FIT:
        s->out_h = screen_h;
        s->out_w = screen_h * GB_LCD_W / GB_LCD_H;
        if (s->out_w > screen_w) { s->out_w = screen_w; s->out_h = screen_w * GB_LCD_H / GB_LCD_W; }
        break;
    case SCALE_SHARP:
        s->out_w = GB_LCD_W * 3 / 2;
        s->out_h = GB_LCD_H * 3 / 2;
        if (s->out_w > screen_w || s->out_h > screen_h) { s->out_w = GB_LCD_W; s->out_h = GB_LCD_H; }
        break;
    case SCALE_STRETCH:
        s->out_w = screen_w;
        s->out_h = screen_h;
        break;
    default:
        s->out_w = GB_LCD_W;
        s->out_h = GB_LCD_H;
        break;
    }
    if (s->out_w > screen_w) s->out_w = screen_w;
    if (s->out_h > screen_h) s->out_h = screen_h;
    s->out_x = (screen_w - s->out_w) / 2;
    s->out_y = (screen_h - s->out_h) / 2;
    for (i = 0; i < s->out_w; i++) s->xmap[i] = (gb_u8)(i * GB_LCD_W / s->out_w);
    for (i = 0; i < s->out_h; i++) s->ymap[i] = (gb_u8)(i * GB_LCD_H / s->out_h);
}

static void fill_row(void *row, int format, int x0, int n, gb_u32 c)
{
    int i;
    if (format == PIX_RGB565) {
        gb_u16 *p = (gb_u16 *)row + x0;
        for (i = 0; i < n; i++) p[i] = (gb_u16)c;
    } else {
        gb_u32 *p = (gb_u32 *)row + x0;
        for (i = 0; i < n; i++) p[i] = c;
    }
}

void scaler_blit(const scaler_t *s, const gb_u16 *src, void *dst, int stride, int clear_border)
{
    int y, x, prev = -1;
    gb_u8 *base = (gb_u8 *)dst;
    const gb_u8 *xmap = s->xmap;
    int bytes = s->format == PIX_RGB565 ? 2 : 4;
    gb_u32 rowbuf[SCALER_MAX_W];

    if (clear_border) {
        for (y = 0; y < s->screen_h; y++) {
            gb_u8 *row = base + y * stride;
            if (y < s->out_y || y >= s->out_y + s->out_h) {
                fill_row(row, s->format, 0, s->screen_w, s->border);
            } else {
                fill_row(row, s->format, 0, s->out_x, s->border);
                fill_row(row, s->format, s->out_x + s->out_w,
                         s->screen_w - s->out_x - s->out_w, s->border);
            }
        }
    }

    /* Each output row is built in a buffer on the stack and copied out
     * with memcpy (burst writes); duplicated rows are copied from that
     * buffer too. The destination may be display memory, which is slow to
     * write piecemeal and very slow to read back. */
    for (y = 0; y < s->out_h; y++) {
        int sy = s->ymap[y];
        gb_u8 *row = base + (s->out_y + y) * stride + s->out_x * bytes;
        if (sy != prev) {
            const gb_u16 *sr = src + sy * GB_LCD_W;
            if (s->format == PIX_RGB565) {
                gb_u16 *d = (gb_u16 *)rowbuf;
                for (x = 0; x < s->out_w; x++) d[x] = sr[xmap[x]];
            } else {
                /* convert the 160 source pixels once, then expand */
                gb_u32 line[GB_LCD_W];
                for (x = 0; x < GB_LCD_W; x++) {
                    gb_u32 p = sr[x];
                    line[x] = ((p & 0xF800) << 8) | ((p & 0xE000) << 3) |
                              ((p & 0x07E0) << 5) | ((p & 0x0600) >> 1) |
                              ((p & 0x001F) << 3) | ((p & 0x001C) >> 2);
                }
                for (x = 0; x < s->out_w; x++) rowbuf[x] = line[xmap[x]];
            }
            prev = sy;
        }
        __builtin_memcpy(row, rowbuf, (unsigned)(s->out_w * bytes));
    }
}
