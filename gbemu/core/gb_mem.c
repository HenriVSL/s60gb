/*
 * gb_mem.c - memory map, cartridge mappers (MBC1/2/3/5), I/O registers,
 * RTC and save states.
 */
#include "gb.h"

#define STATE_MAGIC 0x53364742u /* "S6GB" + version in the low bits */

static void mem_zero(void *p, gb_u32 n)
{
    gb_u8 *d = (gb_u8 *)p;
    while (n--) *d++ = 0;
}

static void mem_copy(void *dst, const void *src, gb_u32 n)
{
    gb_u8 *d = (gb_u8 *)dst;
    const gb_u8 *s = (const gb_u8 *)src;
    while (n--) *d++ = *s++;
}

static gb_u32 header_ram_size(const gb_u8 *rom)
{
    static const gb_u32 sizes[6] = { 0, 0x800, 0x2000, 0x8000, 0x20000, 0x10000 };
    gb_u8 t = rom[0x147];
    gb_u8 r = rom[0x149];
    if (t == 0x05 || t == 0x06) return 512; /* MBC2 built-in */
    if (r < 6) return sizes[r];
    return 0;
}

gb_u32 gb_cram_alloc_size(const gb_u8 *rom, gb_u32 rom_size)
{
    gb_u32 s;
    if (rom_size < 0x150) return 0x2000;
    s = header_ram_size(rom);
    return s < 0x2000 ? 0x2000 : s;
}

gb_u32 gb_save_size(const gb_t *gb)
{
    if (!gb->has_battery) return 0;
    return gb->cram_size;
}

int gb_is_cgb(const gb_t *gb) { return gb->cgb; }

void gb_title(const gb_t *gb, char out[17])
{
    int i;
    for (i = 0; i < 16; i++) {
        gb_u8 ch = gb->rom[0x134 + i];
        if (ch == 0 || (i >= 11 && ch >= 0x80)) break;
        out[i] = (ch >= 32 && ch < 127) ? (char)ch : '?';
    }
    out[i] = 0;
}

static gb_u16 rgb_to_565(gb_u32 c)
{
    return (gb_u16)((((c >> 19) & 0x1F) << 11) | (((c >> 10) & 0x3F) << 5) | ((c >> 3) & 0x1F));
}

void gb_set_dmg_palette(gb_t *gb, const gb_u32 rgb[4])
{
    int i;
    for (i = 0; i < 4; i++) gb->dmg_rgb[i] = rgb_to_565(rgb[i]);
}

/* ------------------------------------------------------------------ */
/* Memory map                                                         */

void gb_remap(gb_t *gb)
{
    gb_u32 bank0 = 0, bankn, rb, ramoff;
    int i;
    gb_u32 mask = gb->rom_banks - 1; /* rom_banks is a power of two */

    switch (gb->mbc) {
    case 1:
        bankn = (gb->rom_bank & 0x1F) | ((gb_u32)gb->rom_bank_hi << 5);
        if (gb->mbc1_mode) bank0 = (gb_u32)gb->rom_bank_hi << 5;
        break;
    case 5:
        bankn = gb->rom_bank | ((gb_u32)gb->rom_bank_hi << 8);
        break;
    default:
        bankn = gb->rom_bank;
        break;
    }
    bank0 &= mask;
    bankn &= mask;
    for (i = 0; i < 4; i++) {
        gb->rmap[i] = gb->rom + bank0 * 0x4000 + i * 0x1000;
        gb->rmap[4 + i] = gb->rom + bankn * 0x4000 + i * 0x1000;
        gb->wmap[i] = gb->wmap[4 + i] = 0;
    }

    /* VRAM */
    gb->rmap[8] = gb->wmap[8] = gb->vram + gb->vram_bank * 0x2000;
    gb->rmap[9] = gb->wmap[9] = gb->vram + gb->vram_bank * 0x2000 + 0x1000;

    /* cart RAM: reads direct when it is plain RAM, writes always go
     * through the slow path so we can track dirtiness. */
    gb->rmap[0xA] = gb->rmap[0xB] = 0;
    gb->wmap[0xA] = gb->wmap[0xB] = 0;
    if (gb->ram_enable && gb->cram_size >= 0x2000 && gb->mbc != 2 &&
        !(gb->mbc == 3 && gb->ram_bank >= 8)) {
        rb = gb->ram_bank;
        if (gb->mbc == 1 && !gb->mbc1_mode) rb = 0;
        ramoff = (rb * 0x2000) & (gb->cram_size - 1);
        gb->rmap[0xA] = gb->cram + ramoff;
        gb->rmap[0xB] = gb->cram + ramoff + 0x1000;
    }

    /* WRAM */
    gb->rmap[0xC] = gb->wmap[0xC] = gb->wram;
    gb->rmap[0xD] = gb->wmap[0xD] = gb->wram + gb->wram_bank * 0x1000;
    gb->rmap[0xE] = gb->wmap[0xE] = gb->wram; /* echo */
    gb->rmap[0xF] = 0;
    gb->wmap[0xF] = 0;
}

/* ------------------------------------------------------------------ */
/* RTC                                                                 */

static void rtc_update(gb_t *gb)
{
    gb_u32 now, delta, days, total;
    if (!gb->time_cb) return;
    now = gb->time_cb(gb->user);
    /* first use (no saved timestamp), clock went backwards, or RTC halted */
    if (gb->rtc_last == 0 || now <= gb->rtc_last || (gb->rtc_regs[4] & 0x40)) {
        gb->rtc_last = now;
        return;
    }
    delta = now - gb->rtc_last;
    gb->rtc_last = now;

    days = gb->rtc_regs[3] | ((gb_u32)(gb->rtc_regs[4] & 1) << 8);
    total = gb->rtc_regs[0] + gb->rtc_regs[1] * 60u + gb->rtc_regs[2] * 3600u + delta;
    days += total / 86400u;
    total %= 86400u;
    gb->rtc_regs[2] = (gb_u8)(total / 3600u);
    total %= 3600u;
    gb->rtc_regs[1] = (gb_u8)(total / 60u);
    gb->rtc_regs[0] = (gb_u8)(total % 60u);
    if (days > 511) {
        days &= 511;
        gb->rtc_regs[4] |= 0x80;
    }
    gb->rtc_regs[3] = (gb_u8)(days & 0xFF);
    gb->rtc_regs[4] = (gb_u8)((gb->rtc_regs[4] & 0xFE) | (days >> 8));
}

static void put32(gb_u8 *p, gb_u32 v)
{
    p[0] = (gb_u8)v; p[1] = (gb_u8)(v >> 8); p[2] = (gb_u8)(v >> 16); p[3] = (gb_u8)(v >> 24);
}

static gb_u32 get32(const gb_u8 *p)
{
    return p[0] | (p[1] << 8) | ((gb_u32)p[2] << 16) | ((gb_u32)p[3] << 24);
}

void gb_rtc_save(gb_t *gb, gb_u8 out[48])
{
    int i;
    rtc_update(gb);
    for (i = 0; i < 5; i++) {
        put32(out + i * 4, gb->rtc_regs[i]);
        put32(out + 20 + i * 4, gb->rtc_latched[i]);
    }
    put32(out + 40, gb->rtc_last);
    put32(out + 44, 0);
}

void gb_rtc_load(gb_t *gb, const gb_u8 in[48])
{
    int i;
    for (i = 0; i < 5; i++) {
        gb->rtc_regs[i] = (gb_u8)get32(in + i * 4);
        gb->rtc_latched[i] = (gb_u8)get32(in + 20 + i * 4);
    }
    gb->rtc_last = get32(in + 40);
    rtc_update(gb);
}

/* ------------------------------------------------------------------ */
/* Cartridge                                                           */

static void mbc_write(gb_t *gb, gb_u16 addr, gb_u8 v)
{
    switch (gb->mbc) {
    case 0:
        return;
    case 1:
        if (addr < 0x2000) gb->ram_enable = (v & 0x0F) == 0x0A;
        else if (addr < 0x4000) { gb->rom_bank = v & 0x1F; if (!gb->rom_bank) gb->rom_bank = 1; }
        else if (addr < 0x6000) { gb->rom_bank_hi = v & 3; gb->ram_bank = v & 3; }
        else gb->mbc1_mode = v & 1;
        break;
    case 2:
        if (addr < 0x4000) {
            if (addr & 0x100) { gb->rom_bank = v & 0x0F; if (!gb->rom_bank) gb->rom_bank = 1; }
            else gb->ram_enable = (v & 0x0F) == 0x0A;
        }
        break;
    case 3:
        if (addr < 0x2000) gb->ram_enable = (v & 0x0F) == 0x0A;
        else if (addr < 0x4000) { gb->rom_bank = v & 0x7F; if (!gb->rom_bank) gb->rom_bank = 1; }
        else if (addr < 0x6000) gb->ram_bank = v & 0x0F;
        else {
            if (gb->has_rtc && gb->rtc_latch_prev == 0 && v == 1) {
                int i;
                rtc_update(gb);
                for (i = 0; i < 5; i++) gb->rtc_latched[i] = gb->rtc_regs[i];
            }
            gb->rtc_latch_prev = v;
        }
        break;
    case 5:
        if (addr < 0x2000) gb->ram_enable = (v & 0x0F) == 0x0A;
        else if (addr < 0x3000) gb->rom_bank = v;
        else if (addr < 0x4000) gb->rom_bank_hi = v & 1;
        else if (addr < 0x6000) gb->ram_bank = gb->rumble ? (v & 0x07) : (v & 0x0F);
        break;
    }
    gb_remap(gb);
}

static gb_u8 cram_read(gb_t *gb, gb_u16 addr)
{
    if (!gb->ram_enable) return 0xFF;
    if (gb->mbc == 2) return (gb_u8)(0xF0 | gb->cram[addr & 0x1FF]);
    if (gb->mbc == 3 && gb->ram_bank >= 8) {
        if (gb->ram_bank <= 0x0C) return gb->rtc_latched[gb->ram_bank - 8];
        return 0xFF;
    }
    if (!gb->cram_size) return 0xFF;
    {
        gb_u32 rb = gb->ram_bank;
        if (gb->mbc == 1 && !gb->mbc1_mode) rb = 0;
        return gb->cram[(rb * 0x2000 + (addr & 0x1FFF)) & (gb->cram_size - 1)];
    }
}

static void cram_write(gb_t *gb, gb_u16 addr, gb_u8 v)
{
    if (!gb->ram_enable) return;
    if (gb->mbc == 2) { gb->cram[addr & 0x1FF] = v & 0x0F; gb->cram_dirty = 1; return; }
    if (gb->mbc == 3 && gb->ram_bank >= 8) {
        if (gb->ram_bank <= 0x0C) {
            static const gb_u8 masks[5] = { 0x3F, 0x3F, 0x1F, 0xFF, 0xC1 };
            rtc_update(gb);
            gb->rtc_regs[gb->ram_bank - 8] = v & masks[gb->ram_bank - 8];
            gb->cram_dirty = 1;
        }
        return;
    }
    if (!gb->cram_size) return;
    {
        gb_u32 rb = gb->ram_bank;
        if (gb->mbc == 1 && !gb->mbc1_mode) rb = 0;
        gb->cram[(rb * 0x2000 + (addr & 0x1FFF)) & (gb->cram_size - 1)] = v;
        gb->cram_dirty = 1;
    }
}

int gb_load_rom(gb_t *gb, int allow_cgb)
{
    gb_u8 type;
    gb_u32 banks;
    if (!gb->rom || gb->rom_size < 0x8000) return GB_ERR_TOO_SMALL;
    type = gb->rom[0x147];
    gb->has_battery = gb->has_rtc = gb->rumble = 0;
    switch (type) {
    case 0x00: gb->mbc = 0; break;
    case 0x01: case 0x02: gb->mbc = 1; break;
    case 0x03: gb->mbc = 1; gb->has_battery = 1; break;
    case 0x05: gb->mbc = 2; break;
    case 0x06: gb->mbc = 2; gb->has_battery = 1; break;
    case 0x08: gb->mbc = 0; break;
    case 0x09: gb->mbc = 0; gb->has_battery = 1; break;
    case 0x0F: case 0x10: gb->mbc = 3; gb->has_rtc = 1; gb->has_battery = 1; break;
    case 0x11: case 0x12: gb->mbc = 3; break;
    case 0x13: gb->mbc = 3; gb->has_battery = 1; break;
    case 0x19: case 0x1A: gb->mbc = 5; break;
    case 0x1B: gb->mbc = 5; gb->has_battery = 1; break;
    case 0x1C: case 0x1D: gb->mbc = 5; gb->rumble = 1; break;
    case 0x1E: gb->mbc = 5; gb->rumble = 1; gb->has_battery = 1; break;
    case 0xFF: gb->mbc = 1; gb->has_battery = 1; break; /* HuC1, close enough */
    default: return GB_ERR_MAPPER;
    }
    gb->cram_size = header_ram_size(gb->rom);
    if (gb->mbc == 2) gb->cram_size = 512;
    /* power-of-two bank count covering the file */
    banks = 2;
    while (banks * 0x4000 < gb->rom_size) banks <<= 1;
    gb->rom_banks = (gb_u16)banks;
    /* tolerate truncated dumps: never map beyond the loaded size */
    if (banks * 0x4000 > gb->rom_size) {
        while (gb->rom_banks > 2 && (gb_u32)gb->rom_banks * 0x4000 > gb->rom_size) gb->rom_banks >>= 1;
    }
    gb->cgb = (allow_cgb && (gb->rom[0x143] & 0x80)) ? 1 : 0;
    gb_reset(gb);
    return GB_OK;
}

void gb_reset(gb_t *gb)
{
    gb_u8 cgb = gb->cgb, mbc = gb->mbc, batt = gb->has_battery, rtc = gb->has_rtc, rumble = gb->rumble;
    gb_u16 banks = gb->rom_banks;
    gb_u8 rtc_regs[5];
    gb_u32 rtc_last = gb->rtc_last;
    int i;
    for (i = 0; i < 5; i++) rtc_regs[i] = gb->rtc_regs[i];

    mem_zero(&gb->state_magic, (gb_u32)((gb_u8 *)&gb->state_end - (gb_u8 *)&gb->state_magic) + sizeof(gb->state_end));
    gb->state_magic = STATE_MAGIC;
    gb->cgb = cgb; gb->mbc = mbc; gb->has_battery = batt; gb->has_rtc = rtc; gb->rumble = rumble;
    gb->rom_banks = banks;
    for (i = 0; i < 5; i++) gb->rtc_regs[i] = rtc_regs[i];
    gb->rtc_last = rtc_last;

    gb->rom_bank = 1;
    gb->wram_bank = 1;
    gb->vram_bank = 0;
    gb->sp = 0xFFFE;
    gb->pc = 0x0100;
    if (cgb) {
        gb->a = 0x11; gb->f = 0x80; gb->b = 0x00; gb->c = 0x00;
        gb->d = 0xFF; gb->e = 0x56; gb->h = 0x00; gb->l = 0x0D;
    } else {
        gb->a = 0x01; gb->f = 0xB0; gb->b = 0x00; gb->c = 0x13;
        gb->d = 0x00; gb->e = 0xD8; gb->h = 0x01; gb->l = 0x4D;
    }
    gb->div_counter = 0xABCC;
    for (i = 0; i < 0x80; i++) gb->io[i] = 0xFF;
    gb->io[0x00] = 0x30;
    gb->io[0x01] = 0x00;
    gb->io[0x02] = 0x7E;
    gb->io[0x05] = 0x00; gb->io[0x06] = 0x00; gb->io[0x07] = 0xF8;
    gb->io[0x0F] = 0xE1;
    gb->io[0x40] = 0x91; gb->io[0x41] = 0x85; gb->io[0x42] = 0; gb->io[0x43] = 0;
    gb->io[0x44] = 0; gb->io[0x45] = 0; gb->io[0x47] = 0xFC;
    gb->io[0x48] = 0xFF; gb->io[0x49] = 0xFF; gb->io[0x4A] = 0; gb->io[0x4B] = 0;
    gb->ie = 0;
    gb->ppu_mode = 2;
    gb->ppu_dot = 0;
    gb->ppu_next = 80;
    gb->hdma_len = 0x7F;
    for (i = 0; i < 64; i++) { gb->bgpal[i] = 0xFF; gb->objpal[i] = 0xFF; }
    for (i = 0; i < 32; i++) { gb->bgrgb[i] = 0xFFFF; gb->objrgb[i] = 0xFFFF; }
    gb_apu_reset(gb);
    gb->abuf_pos = 0;
    gb_remap(gb);
}

/* ------------------------------------------------------------------ */
/* I/O                                                                 */

static void oam_dma(gb_t *gb, gb_u8 v)
{
    gb_u16 src = (gb_u16)(v << 8);
    int i;
    if (v >= 0xE0) src -= 0x2000; /* E0-FF mirrors WRAM */
    for (i = 0; i < 0xA0; i++) {
        gb_u16 a = (gb_u16)(src + i);
        const gb_u8 *p = gb->rmap[a >> 12];
        gb->oam[i] = p ? p[a & 0xFFF] : gb_read_slow(gb, a);
    }
}

static void hdma_copy16(gb_t *gb)
{
    int i;
    for (i = 0; i < 16; i++) {
        gb_u16 s = (gb_u16)(gb->hdma_src + i);
        const gb_u8 *p = gb->rmap[s >> 12];
        gb_u8 v = p ? p[s & 0xFFF] : gb_read_slow(gb, s);
        gb->vram[gb->vram_bank * 0x2000 + ((gb->hdma_dst + i) & 0x1FFF)] = v;
    }
    gb->hdma_src = (gb_u16)(gb->hdma_src + 16);
    gb->hdma_dst = (gb_u16)((gb->hdma_dst + 16) & 0x1FF0);
}

void gb_hdma_hblank(gb_t *gb)
{
    if (!gb->hdma_active) return;
    hdma_copy16(gb);
    if (gb->hdma_len == 0) { gb->hdma_active = 0; gb->hdma_len = 0x7F; }
    else gb->hdma_len--;
}

static gb_u8 io_read(gb_t *gb, gb_u16 addr)
{
    gb_u8 r = (gb_u8)(addr & 0x7F);
    switch (r) {
    case 0x00: {
        gb_u8 sel = gb->io[0] & 0x30, low = 0x0F;
        if (!(sel & 0x10)) low &= (gb_u8)~(gb->joy & 0x0F);
        if (!(sel & 0x20)) low &= (gb_u8)~(gb->joy >> 4);
        return (gb_u8)(0xC0 | sel | low);
    }
    case 0x01: return gb->io[1];
    case 0x02: return (gb_u8)(gb->io[2] | (gb->cgb ? 0x7C : 0x7E));
    case 0x04: return (gb_u8)(gb->div_counter >> 8);
    case 0x05: case 0x06: return gb->io[r];
    case 0x07: return (gb_u8)(gb->io[7] | 0xF8);
    case 0x0F: return (gb_u8)(gb->io[0x0F] | 0xE0);
    case 0x40: case 0x42: case 0x43: case 0x44: case 0x45: case 0x46:
    case 0x47: case 0x48: case 0x49: case 0x4A: case 0x4B:
        return gb->io[r];
    case 0x41: return (gb_u8)(gb->io[0x41] | 0x80);
    }
    if (r >= 0x10 && r < 0x40) return gb_apu_read(gb, addr);
    if (gb->cgb) {
        switch (r) {
        case 0x4D: return (gb_u8)(0x7E | (gb->double_speed << 7) | (gb->io[0x4D] & 1));
        case 0x4F: return (gb_u8)(0xFE | gb->vram_bank);
        case 0x55: return gb->hdma_active ? gb->hdma_len : (gb_u8)(gb->hdma_len | 0x80);
        case 0x68: return (gb_u8)(gb->io[0x68] | 0x40);
        case 0x69: return gb->bgpal[gb->io[0x68] & 0x3F];
        case 0x6A: return (gb_u8)(gb->io[0x6A] | 0x40);
        case 0x6B: return gb->objpal[gb->io[0x6A] & 0x3F];
        case 0x70: return (gb_u8)(0xF8 | gb->wram_bank);
        case 0x72: case 0x73: case 0x74: return gb->io[r];
        case 0x75: return (gb_u8)(gb->io[r] | 0x8F);
        }
    }
    return 0xFF;
}

static void io_write(gb_t *gb, gb_u16 addr, gb_u8 v)
{
    gb_u8 r = (gb_u8)(addr & 0x7F);
    if (r >= 0x10 && r < 0x40) { gb_apu_write(gb, addr, v); return; }
    switch (r) {
    case 0x00: gb->io[0] = v & 0x30; return;
    case 0x01: gb->io[1] = v; return;
    case 0x02:
        gb->io[2] = v & 0x83;
        if ((v & 0x81) == 0x81) gb->serial_cycles = (gb->cgb && (v & 2)) ? 128 : 4096;
        return;
    case 0x04: gb->div_counter = 0; gb->timer_acc = 0; return;
    case 0x05: gb->io[5] = v; return;
    case 0x06: gb->io[6] = v; return;
    case 0x07: gb->io[7] = v & 7; return;
    case 0x0F: gb->io[0x0F] = v & 0x1F; return;
    case 0x40: gb_ppu_lcdc_write(gb, v); return;
    case 0x41: gb->io[0x41] = (gb_u8)((gb->io[0x41] & 0x07) | (v & 0x78)); gb_ppu_stat_update(gb); return;
    case 0x44: return;
    case 0x45: gb->io[0x45] = v; gb_ppu_stat_update(gb); return;
    case 0x46: gb->io[0x46] = v; oam_dma(gb, v); return;
    case 0x42: case 0x43: case 0x47: case 0x48: case 0x49: case 0x4A: case 0x4B:
        gb->io[r] = v; return;
    }
    if (!gb->cgb) return;
    switch (r) {
    case 0x4D: gb->io[0x4D] = v & 1; return;
    case 0x4F: gb->vram_bank = v & 1; gb_remap(gb); return;
    case 0x51: gb->hdma_src = (gb_u16)((gb->hdma_src & 0x00F0) | (v << 8)); return;
    case 0x52: gb->hdma_src = (gb_u16)((gb->hdma_src & 0xFF00) | (v & 0xF0)); return;
    case 0x53: gb->hdma_dst = (gb_u16)((gb->hdma_dst & 0x00F0) | ((v & 0x1F) << 8)); return;
    case 0x54: gb->hdma_dst = (gb_u16)((gb->hdma_dst & 0x1F00) | (v & 0xF0)); return;
    case 0x55:
        if (gb->hdma_active && !(v & 0x80)) { /* cancel HBlank DMA */
            gb->hdma_active = 0;
            return;
        }
        if (v & 0x80) {
            gb->hdma_active = 1;
            gb->hdma_len = v & 0x7F;
            /* if the LCD is already in HBlank, the first block goes now */
            if ((gb->io[0x40] & 0x80) == 0) gb_hdma_hblank(gb);
        } else {
            int n = (v & 0x7F) + 1;
            while (n--) hdma_copy16(gb);
            gb->hdma_len = 0xFF;
        }
        return;
    case 0x68: gb->io[0x68] = v & 0xBF; return;
    case 0x69: {
        gb_u8 i = gb->io[0x68] & 0x3F;
        gb->bgpal[i] = v;
        gb_ppu_set_cgb_color(gb, 0, i >> 1);
        if (gb->io[0x68] & 0x80) gb->io[0x68] = (gb_u8)(0x80 | ((i + 1) & 0x3F));
        return;
    }
    case 0x6A: gb->io[0x6A] = v & 0xBF; return;
    case 0x6B: {
        gb_u8 i = gb->io[0x6A] & 0x3F;
        gb->objpal[i] = v;
        gb_ppu_set_cgb_color(gb, 1, i >> 1);
        if (gb->io[0x6A] & 0x80) gb->io[0x6A] = (gb_u8)(0x80 | ((i + 1) & 0x3F));
        return;
    }
    case 0x70: gb->wram_bank = v & 7; if (!gb->wram_bank) gb->wram_bank = 1; gb_remap(gb); return;
    case 0x72: case 0x73: case 0x74: case 0x75: gb->io[r] = v; return;
    }
}

gb_u8 gb_read_slow(gb_t *gb, gb_u16 addr)
{
    if (addr < 0x8000) return gb->rmap[addr >> 12][addr & 0xFFF];
    if (addr < 0xA000) return gb->vram[gb->vram_bank * 0x2000 + (addr & 0x1FFF)];
    if (addr < 0xC000) {
        if (gb->mbc == 3 && gb->has_rtc && gb->ram_bank >= 8) rtc_update(gb);
        return cram_read(gb, addr);
    }
    if (addr < 0xFE00) {
        gb_u16 a = (gb_u16)(addr & 0x1FFF);
        if (a < 0x1000) return gb->wram[a];
        return gb->wram[gb->wram_bank * 0x1000 + (a & 0xFFF)];
    }
    if (addr < 0xFEA0) return gb->oam[addr - 0xFE00];
    if (addr < 0xFF00) return 0x00;
    if (addr < 0xFF80) { gb_sync(gb); return io_read(gb, addr); }
    if (addr < 0xFFFF) return gb->hram[addr - 0xFF80];
    return gb->ie;
}

void gb_write_slow(gb_t *gb, gb_u16 addr, gb_u8 v)
{
    if (addr < 0x8000) { mbc_write(gb, addr, v); return; }
    if (addr < 0xA000) { gb->vram[gb->vram_bank * 0x2000 + (addr & 0x1FFF)] = v; return; }
    if (addr < 0xC000) { cram_write(gb, addr, v); return; }
    if (addr < 0xFE00) {
        gb_u16 a = (gb_u16)(addr & 0x1FFF);
        if (a < 0x1000) gb->wram[a] = v;
        else gb->wram[gb->wram_bank * 0x1000 + (a & 0xFFF)] = v;
        return;
    }
    if (addr < 0xFEA0) { gb->oam[addr - 0xFE00] = v; return; }
    if (addr < 0xFF00) return;
    if (addr < 0xFF80) {
        gb_sync(gb);
        io_write(gb, addr, v);
        gb->resched = 1;   /* timer/LCD/serial timing may have changed */
        return;
    }
    if (addr < 0xFFFF) { gb->hram[addr - 0xFF80] = v; return; }
    gb->ie = v;
    gb->resched = 1;
}

/* ------------------------------------------------------------------ */
/* Save states                                                         */

static gb_u32 state_bytes(const gb_t *gb)
{
    return (gb_u32)((const gb_u8 *)&gb->state_end - (const gb_u8 *)&gb->state_magic) + sizeof(gb->state_end);
}

gb_u32 gb_state_size(const gb_t *gb)
{
    gb_u32 ram = gb->cram_size;
    return 8 + state_bytes(gb) + ram;
}

void gb_state_save(gb_t *gb, gb_u8 *out)
{
    gb_u32 sb = state_bytes(gb);
    put32(out, STATE_MAGIC);
    put32(out + 4, sb);
    mem_copy(out + 8, &gb->state_magic, sb);
    if (gb->cram_size) mem_copy(out + 8 + sb, gb->cram, gb->cram_size);
}

int gb_state_load(gb_t *gb, const gb_u8 *in, gb_u32 size)
{
    gb_u32 sb = state_bytes(gb);
    gb_u16 banks = gb->rom_banks;
    gb_u8 mbc = gb->mbc;
    if (size < gb_state_size(gb)) return 1;
    if (get32(in) != STATE_MAGIC || get32(in + 4) != sb) return 1;
    mem_copy(&gb->state_magic, in + 8, sb);
    /* the cartridge layout comes from the loaded ROM, not the state */
    gb->rom_banks = banks;
    gb->mbc = mbc;
    if (gb->cram_size) mem_copy(gb->cram, in + 8 + sb, gb->cram_size);
    gb->abuf_pos = 0;
    gb_remap(gb);
    return 0;
}
