/*
 * gb_ppu.c - LCD controller: mode timing, STAT interrupts and a
 * scanline renderer for DMG and CGB modes.
 */
#include "gb.h"

#define LINE_DOTS   456
#define MODE2_END   80
#define MODE3_END   252
#define NEVER       0x7FFFFFFF

/* bit i of a byte -> bit 2i: combines a tile row's two bitplanes */
static const gb_u16 spread[256] = {
    0x0000, 0x0001, 0x0004, 0x0005, 0x0010, 0x0011, 0x0014, 0x0015,
    0x0040, 0x0041, 0x0044, 0x0045, 0x0050, 0x0051, 0x0054, 0x0055,
    0x0100, 0x0101, 0x0104, 0x0105, 0x0110, 0x0111, 0x0114, 0x0115,
    0x0140, 0x0141, 0x0144, 0x0145, 0x0150, 0x0151, 0x0154, 0x0155,
    0x0400, 0x0401, 0x0404, 0x0405, 0x0410, 0x0411, 0x0414, 0x0415,
    0x0440, 0x0441, 0x0444, 0x0445, 0x0450, 0x0451, 0x0454, 0x0455,
    0x0500, 0x0501, 0x0504, 0x0505, 0x0510, 0x0511, 0x0514, 0x0515,
    0x0540, 0x0541, 0x0544, 0x0545, 0x0550, 0x0551, 0x0554, 0x0555,
    0x1000, 0x1001, 0x1004, 0x1005, 0x1010, 0x1011, 0x1014, 0x1015,
    0x1040, 0x1041, 0x1044, 0x1045, 0x1050, 0x1051, 0x1054, 0x1055,
    0x1100, 0x1101, 0x1104, 0x1105, 0x1110, 0x1111, 0x1114, 0x1115,
    0x1140, 0x1141, 0x1144, 0x1145, 0x1150, 0x1151, 0x1154, 0x1155,
    0x1400, 0x1401, 0x1404, 0x1405, 0x1410, 0x1411, 0x1414, 0x1415,
    0x1440, 0x1441, 0x1444, 0x1445, 0x1450, 0x1451, 0x1454, 0x1455,
    0x1500, 0x1501, 0x1504, 0x1505, 0x1510, 0x1511, 0x1514, 0x1515,
    0x1540, 0x1541, 0x1544, 0x1545, 0x1550, 0x1551, 0x1554, 0x1555,
    0x4000, 0x4001, 0x4004, 0x4005, 0x4010, 0x4011, 0x4014, 0x4015,
    0x4040, 0x4041, 0x4044, 0x4045, 0x4050, 0x4051, 0x4054, 0x4055,
    0x4100, 0x4101, 0x4104, 0x4105, 0x4110, 0x4111, 0x4114, 0x4115,
    0x4140, 0x4141, 0x4144, 0x4145, 0x4150, 0x4151, 0x4154, 0x4155,
    0x4400, 0x4401, 0x4404, 0x4405, 0x4410, 0x4411, 0x4414, 0x4415,
    0x4440, 0x4441, 0x4444, 0x4445, 0x4450, 0x4451, 0x4454, 0x4455,
    0x4500, 0x4501, 0x4504, 0x4505, 0x4510, 0x4511, 0x4514, 0x4515,
    0x4540, 0x4541, 0x4544, 0x4545, 0x4550, 0x4551, 0x4554, 0x4555,
    0x5000, 0x5001, 0x5004, 0x5005, 0x5010, 0x5011, 0x5014, 0x5015,
    0x5040, 0x5041, 0x5044, 0x5045, 0x5050, 0x5051, 0x5054, 0x5055,
    0x5100, 0x5101, 0x5104, 0x5105, 0x5110, 0x5111, 0x5114, 0x5115,
    0x5140, 0x5141, 0x5144, 0x5145, 0x5150, 0x5151, 0x5154, 0x5155,
    0x5400, 0x5401, 0x5404, 0x5405, 0x5410, 0x5411, 0x5414, 0x5415,
    0x5440, 0x5441, 0x5444, 0x5445, 0x5450, 0x5451, 0x5454, 0x5455,
    0x5500, 0x5501, 0x5504, 0x5505, 0x5510, 0x5511, 0x5514, 0x5515,
    0x5540, 0x5541, 0x5544, 0x5545, 0x5550, 0x5551, 0x5554, 0x5555
};


void gb_ppu_set_cgb_color(gb_t *gb, int obj, int index)
{
    const gb_u8 *pal = obj ? gb->objpal : gb->bgpal;
    gb_u16 c = (gb_u16)(pal[index * 2] | (pal[index * 2 + 1] << 8));
    gb_u16 r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    gb_u16 rgb = (gb_u16)((r << 11) | (((g << 1) | (g >> 4)) << 5) | b);
    if (obj) gb->objrgb[index] = rgb;
    else gb->bgrgb[index] = rgb;
}

void gb_ppu_stat_update(gb_t *gb)
{
    gb_u8 stat = gb->io[0x41];
    gb_u8 line = 0;
    if (!(gb->io[0x40] & 0x80)) {
        gb->io[0x41] = (gb_u8)(stat & 0xF8);
        gb->stat_line = 0;
        return;
    }
    stat = (gb_u8)((stat & 0xF8) | gb->ppu_mode);
    if (gb->io[0x44] == gb->io[0x45]) {
        stat |= 4;
        if (stat & 0x40) line = 1;
    }
    switch (gb->ppu_mode) {
    case 0: if (stat & 0x08) line = 1; break;
    case 1: if (stat & 0x10) line = 1; break;
    case 2: if (stat & 0x20) line = 1; break;
    }
    gb->io[0x41] = stat;
    if (line && !gb->stat_line) gb->io[0x0F] |= GB_INT_STAT;
    gb->stat_line = line;
}

void gb_ppu_lcdc_write(gb_t *gb, gb_u8 v)
{
    gb_u8 old = gb->io[0x40];
    gb->io[0x40] = v;
    if ((old & 0x80) && !(v & 0x80)) {
        /* LCD off: LY resets, mode 0 */
        gb->io[0x44] = 0;
        gb->ppu_mode = 0;
        gb->ppu_dot = 0;
        gb->ppu_next = NEVER;
        gb->win_line = 0;
        gb_ppu_stat_update(gb);
    } else if (!(old & 0x80) && (v & 0x80)) {
        gb->io[0x44] = 0;
        gb->ppu_mode = 2;
        gb->ppu_dot = 0;
        gb->ppu_next = MODE2_END;
        gb->win_line = 0;
        gb->stat_line = 0;
        gb_ppu_stat_update(gb);
    }
}

/* Render a BG/window row segment [x, x1): writes final colours to out[]
 * and colour indices (plus CGB priority in bit 7) to bgc[] for sprites. */
static void draw_tiles(gb_t *gb, gb_u16 *out, gb_u8 *bgc, const gb_u16 *dmg_shade,
                       int x, int x1, gb_u16 map, gb_u8 sx, gb_u8 sy)
{
    const gb_u8 *vram = gb->vram;
    const gb_u8 *mapp = vram + map + ((sy >> 3) << 5);
    int unsigned_tiles = gb->io[0x40] & 0x10;
    int row = sy & 7;
    int cgb = gb->cgb;

    while (x < x1) {
        int tx = (sx >> 3) & 31;
        gb_u8 t = mapp[tx];
        gb_u8 attr = cgb ? mapp[tx + 0x2000] : 0;
        int r = (attr & 0x40) ? 7 - row : row;
        gb_u32 addr = unsigned_tiles ? (gb_u32)t * 16 : (gb_u32)(0x1000 + (gb_s8)t * 16);
        const gb_u16 *pal = cgb ? gb->bgrgb + (attr & 7) * 4 : dmg_shade;
        gb_u8 prio = (gb_u8)(attr & 0x80);
        gb_u32 w;
        int px = sx & 7, n = 8 - px, i;
        addr += r * 2 + ((attr & 8) ? 0x2000 : 0);
        /* w holds 8 two-bit colours; pixel 0 (leftmost) in bits 15-14 */
        w = spread[vram[addr]] | (spread[vram[addr + 1]] << 1);
        if (n > x1 - x) n = x1 - x;
        if (attr & 0x20) {
            w >>= px * 2;
            for (i = 0; i < n; i++) {
                gb_u8 c = (gb_u8)(w & 3);
                w >>= 2;
                bgc[x] = (gb_u8)(c | prio);
                out[x++] = pal[c];
            }
        } else {
            w <<= px * 2;
            for (i = 0; i < n; i++) {
                gb_u8 c = (gb_u8)((w >> 14) & 3);
                w <<= 2;
                bgc[x] = (gb_u8)(c | prio);
                out[x++] = pal[c];
            }
        }
        sx = (gb_u8)(sx + n);
    }
}

static void render_line(gb_t *gb)
{
    gb_u8 bgc[GB_LCD_W];   /* bits 0-1 colour, bit 6 sprite drawn, bit 7 CGB bg priority */
    gb_u8 lcdc = gb->io[0x40];
    int ly = gb->io[0x44];
    gb_u16 *out = gb->fb + ly * GB_LCD_W;
    int x, cgb = gb->cgb;
    int bg_on = cgb || (lcdc & 1);
    gb_u16 shade[4];

    if (!cgb) {
        gb_u8 pal = gb->io[0x47];
        shade[0] = gb->dmg_rgb[pal & 3];
        shade[1] = gb->dmg_rgb[(pal >> 2) & 3];
        shade[2] = gb->dmg_rgb[(pal >> 4) & 3];
        shade[3] = gb->dmg_rgb[(pal >> 6) & 3];
    }

    if (bg_on) {
        gb_u16 bgmap = (lcdc & 0x08) ? 0x1C00 : 0x1800;
        int wx = gb->io[0x4B] - 7;
        if ((lcdc & 0x20) && ly >= gb->io[0x4A] && gb->io[0x4B] <= 166) {
            int wx0 = wx < 0 ? 0 : wx;
            draw_tiles(gb, out, bgc, shade, 0, wx0, bgmap,
                       gb->io[0x43], (gb_u8)(ly + gb->io[0x42]));
            draw_tiles(gb, out, bgc, shade, wx0, GB_LCD_W, (lcdc & 0x40) ? 0x1C00 : 0x1800,
                       (gb_u8)(wx0 - wx), gb->win_line);
            gb->win_line++;
        } else {
            draw_tiles(gb, out, bgc, shade, 0, GB_LCD_W, bgmap,
                       gb->io[0x43], (gb_u8)(ly + gb->io[0x42]));
        }
    } else {
        for (x = 0; x < GB_LCD_W; x++) { bgc[x] = 0; out[x] = gb->dmg_rgb[0]; }
    }

    if (lcdc & 0x02) {
        int h = (lcdc & 0x04) ? 16 : 8;
        gb_u8 idx[10];
        int n = 0, i, k;
        const gb_u8 *oam = gb->oam;
        for (i = 0; i < 40 && n < 10; i++) {
            int y = oam[i * 4] - 16;
            if (ly >= y && ly < y + h) idx[n++] = (gb_u8)i;
        }
        if (!cgb) { /* DMG: lower X wins, then lower OAM index (stable sort) */
            for (i = 1; i < n; i++) {
                gb_u8 v = idx[i];
                k = i - 1;
                while (k >= 0 && oam[idx[k] * 4 + 1] > oam[v * 4 + 1]) { idx[k + 1] = idx[k]; k--; }
                idx[k + 1] = v;
            }
        }
        for (k = 0; k < n; k++) {
            const gb_u8 *s = oam + idx[k] * 4;
            int sy = s[0] - 16, sxp = s[1] - 8;
            gb_u8 tile = s[2], attr = s[3];
            int row = ly - sy, px;
            gb_u32 addr, w;
            const gb_u16 *pal;
            gb_u16 dpal[4];
            if (sxp <= -8 || sxp >= GB_LCD_W) continue;
            if (attr & 0x40) row = h - 1 - row;
            if (h == 16) tile &= 0xFE;
            addr = (gb_u32)tile * 16 + row * 2;
            if (cgb && (attr & 8)) addr += 0x2000;
            w = spread[gb->vram[addr]] | (spread[gb->vram[addr + 1]] << 1);
            if (!w) continue;
            if (cgb) {
                pal = gb->objrgb + (attr & 7) * 4;
            } else {
                gb_u8 op = (attr & 0x10) ? gb->io[0x49] : gb->io[0x48];
                dpal[1] = gb->dmg_rgb[(op >> 2) & 3];
                dpal[2] = gb->dmg_rgb[(op >> 4) & 3];
                dpal[3] = gb->dmg_rgb[(op >> 6) & 3];
                pal = dpal;
            }
            for (px = 0; px < 8; px++) {
                int xx = sxp + px, c;
                c = (attr & 0x20) ? (int)((w >> (px * 2)) & 3) : (int)((w >> (14 - px * 2)) & 3);
                if (!c || xx < 0 || xx >= GB_LCD_W) continue;
                if (bgc[xx] & 0x40) continue;
                bgc[xx] |= 0x40;
                if (bgc[xx] & 3) {
                    if (cgb) {
                        if ((lcdc & 1) && ((bgc[xx] & 0x80) || (attr & 0x80))) continue;
                    } else if (attr & 0x80) continue;
                }
                out[xx] = pal[c];
            }
        }
    }
}

void gb_ppu_event(gb_t *gb)
{
    if (!(gb->io[0x40] & 0x80)) {
        gb->ppu_dot = 0;
        gb->ppu_next = NEVER;
        return;
    }
    while (gb->ppu_dot >= gb->ppu_next) {
        switch (gb->ppu_mode) {
        case 2:
            gb->ppu_mode = 3;
            gb->ppu_next = MODE3_END;
            break;
        case 3:
            gb->ppu_mode = 0;
            gb->ppu_next = LINE_DOTS;
            if (!gb->skip_render && gb->fb) render_line(gb);
            else if ((gb->io[0x40] & 0x20) && gb->io[0x44] >= gb->io[0x4A] && gb->io[0x4B] <= 166)
                gb->win_line++;
            gb_hdma_hblank(gb);
            break;
        case 0:
            gb->ppu_dot -= LINE_DOTS;
            gb->io[0x44]++;
            if (gb->io[0x44] == 144) {
                gb->ppu_mode = 1;
                gb->ppu_next = LINE_DOTS;
                gb->io[0x0F] |= GB_INT_VBLANK;
                gb->frame_ready = 1;
            } else {
                gb->ppu_mode = 2;
                gb->ppu_next = MODE2_END;
            }
            break;
        case 1:
            gb->ppu_dot -= LINE_DOTS;
            gb->io[0x44]++;
            if (gb->io[0x44] == 154) {
                gb->io[0x44] = 0;
                gb->ppu_mode = 2;
                gb->ppu_next = MODE2_END;
                gb->win_line = 0;
            } else {
                gb->ppu_next = LINE_DOTS;
            }
            break;
        }
        gb_ppu_stat_update(gb);
    }
}
