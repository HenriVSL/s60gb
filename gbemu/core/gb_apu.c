/*
 * gb_apu.c - sound: two square channels, wave channel, noise channel.
 * Channels are advanced lazily, once per output sample.
 */
#include "gb.h"

static const gb_u8 read_mask[0x20] = {
    0x80, 0x3F, 0x00, 0xFF, 0xBF,   /* NR10-NR14 */
    0xFF, 0x3F, 0x00, 0xFF, 0xBF,   /* NR20-NR24 */
    0x7F, 0xFF, 0x9F, 0xFF, 0xBF,   /* NR30-NR34 */
    0xFF, 0xFF, 0x00, 0x00, 0xBF,   /* NR40-NR44 */
    0x00, 0x00, 0x70,               /* NR50-NR52 */
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};

static const gb_u8 duty_table[4] = { 0x01, 0x81, 0x87, 0x7E };

#define IOR(r) gb->io[(r) - 0xFF00]

static void update_period(gb_t *gb, int i)
{
    gb_chan_t *c = &gb->ch[i];
    if (i == 3) {
        gb_u8 r = IOR(0xFF22);
        gb_s32 div = (r & 7) ? (r & 7) * 16 : 8;
        c->period = div << (r >> 4);
        c->wide = (gb_u8)!(r & 8);
        return;
    }
    {
        gb_u16 base = (gb_u16)(0xFF13 + i * 5);
        c->freq = (gb_u16)(IOR(base) | ((IOR(base + 1) & 7) << 8));
        c->period = (2048 - c->freq) * (i == 2 ? 2 : 4);
    }
}

static gb_u16 sweep_calc(gb_t *gb)
{
    gb_chan_t *c = &gb->ch[0];
    gb_u8 nr10 = IOR(0xFF10);
    gb_u16 d = (gb_u16)(c->sweep_shadow >> (nr10 & 7));
    gb_u16 f = (nr10 & 8) ? (gb_u16)(c->sweep_shadow - d) : (gb_u16)(c->sweep_shadow + d);
    if (f > 2047) c->on = 0;
    return f;
}

static void trigger(gb_t *gb, int i)
{
    gb_chan_t *c = &gb->ch[i];
    c->on = c->dac;
    if (c->length == 0) c->length = (i == 2) ? 256 : 64;
    update_period(gb, i);
    c->timer = c->period;
    if (i == 2) {
        c->wave_pos = 0;
        c->timer += 6;
        return;
    }
    {
        gb_u8 env = IOR(0xFF12 + i * 5);
        c->vol = env >> 4;
        c->env_up = (env >> 3) & 1;
        c->env_period = env & 7;
        c->env_timer = c->env_period ? c->env_period : 8;
    }
    if (i == 3) c->lfsr = 0x7FFF;
    if (i == 0) {
        gb_u8 nr10 = IOR(0xFF10);
        gb_u8 sp = (nr10 >> 4) & 7;
        c->sweep_shadow = c->freq;
        c->sweep_timer = sp ? sp : 8;
        c->sweep_en = (gb_u8)(sp || (nr10 & 7));
        if (nr10 & 7) sweep_calc(gb);
    }
}

void gb_apu_reset(gb_t *gb)
{
    int i;
    for (i = 0x10; i < 0x30; i++) gb->io[i] = 0;
    for (i = 0; i < 4; i++) {
        gb_chan_t *c = &gb->ch[i];
        c->on = c->dac = 0;
        c->length = 0;
        c->timer = c->period = 8;
    }
    gb->ch[3].lfsr = 0x7FFF;
    gb->apu_on = 1;
    IOR(0xFF10) = 0x80; IOR(0xFF11) = 0xBF; IOR(0xFF12) = 0xF3; IOR(0xFF14) = 0xBF;
    IOR(0xFF16) = 0x3F; IOR(0xFF19) = 0xBF; IOR(0xFF1A) = 0x7F; IOR(0xFF1B) = 0xFF;
    IOR(0xFF1C) = 0x9F; IOR(0xFF1E) = 0xBF; IOR(0xFF20) = 0xFF; IOR(0xFF23) = 0xBF;
    IOR(0xFF24) = 0x77; IOR(0xFF25) = 0xF3;
    gb->ch[0].dac = 1;
    gb->fs_counter = 0;
    gb->fs_step = 0;
    gb->sample_clock = 0;
    gb->apu_since = 0;
}

gb_u8 gb_apu_read(gb_t *gb, gb_u16 addr)
{
    gb_u8 r = (gb_u8)(addr & 0x7F);
    if (r >= 0x30) return gb->io[r];
    if (r == 0x26) {
        gb_u8 v = (gb_u8)(0x70 | (gb->apu_on << 7));
        int i;
        for (i = 0; i < 4; i++) if (gb->ch[i].on) v |= (gb_u8)(1 << i);
        return v;
    }
    return (gb_u8)(gb->io[r] | read_mask[r - 0x10]);
}

void gb_apu_write(gb_t *gb, gb_u16 addr, gb_u8 v)
{
    gb_u8 r = (gb_u8)(addr & 0x7F);
    gb_chan_t *c;
    if (r >= 0x30) { gb->io[r] = v; return; }
    if (r == 0x26) {
        if (!(v & 0x80)) {
            int i;
            if (gb->apu_on) {
                for (i = 0x10; i < 0x26; i++) gb->io[i] = 0;
                for (i = 0; i < 4; i++) { gb->ch[i].on = 0; gb->ch[i].dac = 0; }
            }
            gb->apu_on = 0;
        } else if (!gb->apu_on) {
            gb->apu_on = 1;
            gb->fs_step = 0;
            gb->ch[0].duty_pos = gb->ch[1].duty_pos = 0;
        }
        return;
    }
    if (!gb->apu_on) return;
    gb->io[r] = v;
    switch (r) {
    case 0x11: case 0x16:
        c = &gb->ch[r == 0x11 ? 0 : 1];
        c->duty = v >> 6;
        c->length = (gb_u16)(64 - (v & 63));
        break;
    case 0x12: case 0x17: case 0x21:
        c = &gb->ch[r == 0x12 ? 0 : (r == 0x17 ? 1 : 3)];
        c->dac = (v & 0xF8) != 0;
        if (!c->dac) c->on = 0;
        break;
    case 0x13: case 0x18: case 0x1D:
        update_period(gb, r == 0x13 ? 0 : (r == 0x18 ? 1 : 2));
        break;
    case 0x14: case 0x19: case 0x1E: case 0x23: {
        int i = (r - 0x14) / 5;
        c = &gb->ch[i];
        c->len_en = (v >> 6) & 1;
        update_period(gb, i);
        if (v & 0x80) trigger(gb, i);
        break;
    }
    case 0x1A:
        gb->ch[2].dac = (v & 0x80) != 0;
        if (!gb->ch[2].dac) gb->ch[2].on = 0;
        break;
    case 0x1B:
        gb->ch[2].length = (gb_u16)(256 - v);
        break;
    case 0x20:
        gb->ch[3].length = (gb_u16)(64 - (v & 63));
        break;
    case 0x22:
        update_period(gb, 3);
        break;
    }
}

void gb_apu_frame_seq(gb_t *gb)
{
    int i;
    gb_u8 step = gb->fs_step;
    gb->fs_step = (gb_u8)((step + 1) & 7);
    if (!gb->apu_on) return;
    if (!(step & 1)) {
        for (i = 0; i < 4; i++) {
            gb_chan_t *c = &gb->ch[i];
            if (c->len_en && c->length) {
                if (--c->length == 0) c->on = 0;
            }
        }
    }
    if (step == 2 || step == 6) {
        gb_chan_t *c = &gb->ch[0];
        if (--c->sweep_timer == 0) {
            gb_u8 nr10 = IOR(0xFF10);
            gb_u8 sp = (nr10 >> 4) & 7;
            c->sweep_timer = sp ? sp : 8;
            if (c->sweep_en && sp) {
                gb_u16 f = sweep_calc(gb);
                if (f <= 2047 && (nr10 & 7)) {
                    c->sweep_shadow = f;
                    c->freq = f;
                    IOR(0xFF13) = (gb_u8)f;
                    IOR(0xFF14) = (gb_u8)((IOR(0xFF14) & 0xF8) | (f >> 8));
                    c->period = (2048 - f) * 4;
                    sweep_calc(gb);
                }
            }
        }
    }
    if (step == 7) {
        for (i = 0; i < 4; i++) {
            gb_chan_t *c;
            if (i == 2) continue;
            c = &gb->ch[i];
            if (!c->env_period) continue;
            if (--c->env_timer == 0) {
                c->env_timer = c->env_period;
                if (c->env_up) { if (c->vol < 15) c->vol++; }
                else if (c->vol > 0) c->vol--;
            }
        }
    }
}

/* advance a channel timer by n dots, returning the number of periods elapsed */
static gb_u32 run_timer(gb_chan_t *c, gb_u32 n)
{
    gb_u32 steps = 0;
    c->timer -= (gb_s32)n;
    if (c->timer > 0) return 0;
    if (c->period <= 0) c->period = 8;
    if (-c->timer >= c->period * 8) {
        gb_u32 k = (gb_u32)(-c->timer) / (gb_u32)c->period;
        c->timer += (gb_s32)k * c->period;
        steps = k;
    }
    while (c->timer <= 0) { c->timer += c->period; steps++; }
    return steps;
}

void gb_apu_sample(gb_t *gb)
{
    gb_u32 n = gb->apu_since;
    int out[4];
    int i, l = 0, r = 0, diff;
    gb_u8 nr50, nr51;
    gb_chan_t *c;
    gb->apu_since = 0;

    /* squares */
    for (i = 0; i < 2; i++) {
        c = &gb->ch[i];
        if (!c->on) { out[i] = 0; continue; }
        c->duty_pos = (gb_u8)((c->duty_pos + run_timer(c, n)) & 7);
        out[i] = ((duty_table[c->duty] >> (7 - c->duty_pos)) & 1) ? c->vol : 0;
    }
    /* wave */
    c = &gb->ch[2];
    if (c->on) {
        gb_u32 st = run_timer(c, n);
        gb_u8 code = (IOR(0xFF1C) >> 5) & 3;
        if (st) {
            c->wave_pos = (gb_u8)((c->wave_pos + st) & 31);
            c->wave_sample = gb->io[0x30 + (c->wave_pos >> 1)];
            c->wave_sample = (c->wave_pos & 1) ? (c->wave_sample & 0x0F) : (c->wave_sample >> 4);
        }
        out[2] = code ? (c->wave_sample >> (code - 1)) : 0;
    } else out[2] = 0;
    /* noise */
    c = &gb->ch[3];
    if (c->on) {
        gb_u32 st = run_timer(c, n);
        if (st > 64) st = 64;
        while (st--) {
            gb_u16 x = (gb_u16)((c->lfsr ^ (c->lfsr >> 1)) & 1);
            c->lfsr = (gb_u16)((c->lfsr >> 1) | (x << 14));
            if (!c->wide) c->lfsr = (gb_u16)((c->lfsr & ~0x40) | (x << 6));
        }
        out[3] = (c->lfsr & 1) ? 0 : c->vol;
    } else out[3] = 0;

    if (gb->abuf_pos >= gb->abuf_frames || !gb->abuf) return;

    nr50 = IOR(0xFF24);
    nr51 = IOR(0xFF25);
    if (gb->apu_on) {
        for (i = 0; i < 4; i++) {
            if (nr51 & (0x10 << i)) l += out[i];
            if (nr51 & (1 << i)) r += out[i];
        }
        l *= ((nr50 >> 4) & 7) + 1;
        r *= (nr50 & 7) + 1;
    }
    l <<= 14; r <<= 14;     /* max 480 << 6, kept in Q8 */
    diff = l - gb->hp_l; gb->hp_l += diff >> 9; l = diff >> 8;
    diff = r - gb->hp_r; gb->hp_r += diff >> 9; r = diff >> 8;
    if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
    if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
    gb->abuf[gb->abuf_pos * 2] = (gb_s16)l;
    gb->abuf[gb->abuf_pos * 2 + 1] = (gb_s16)r;
    gb->abuf_pos++;
}
