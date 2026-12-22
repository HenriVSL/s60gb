/*
 * gb.h - portable Game Boy / Game Boy Color emulator core.
 *
 * No libc dependency: the core never allocates memory or calls the C
 * library. The frontend owns every buffer (ROM, cart RAM, framebuffer,
 * audio buffer) and passes pointers in. Compiles as C89/C99 or C++.
 */
#ifndef GB_H
#define GB_H

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char  gb_u8;
typedef signed char    gb_s8;
typedef unsigned short gb_u16;
typedef signed short   gb_s16;
typedef unsigned int   gb_u32;
typedef signed int     gb_s32;

#if defined(__GNUC__)
#define GB_INLINE __inline__
#elif defined(_MSC_VER)
#define GB_INLINE __inline
#else
#define GB_INLINE
#endif

#define GB_LCD_W 160
#define GB_LCD_H 144

/* Joypad bits for gb_t.joy (1 = pressed) */
#define GB_BTN_RIGHT  0x01
#define GB_BTN_LEFT   0x02
#define GB_BTN_UP     0x04
#define GB_BTN_DOWN   0x08
#define GB_BTN_A      0x10
#define GB_BTN_B      0x20
#define GB_BTN_SELECT 0x40
#define GB_BTN_START  0x80

/* gb_load_rom() results */
#define GB_OK            0
#define GB_ERR_TOO_SMALL 1
#define GB_ERR_MAPPER    2

typedef struct {
    gb_u8  on, dac;
    gb_s32 timer, period;
    gb_u8  duty, duty_pos;
    gb_u16 length;
    gb_u8  len_en;
    gb_u8  vol, env_up, env_period, env_timer;
    gb_u16 freq;
    /* channel 1 sweep */
    gb_u16 sweep_shadow;
    gb_u8  sweep_period, sweep_timer, sweep_en;
    /* channel 3 */
    gb_u8  wave_pos, wave_sample;
    /* channel 4 */
    gb_u16 lfsr;
    gb_u8  wide;  /* 0 = 7-bit mode */
} gb_chan_t;

typedef struct gb_s {
    /* ---------------- frontend-owned, not saved in states --------------- */
    const gb_u8 *rom;
    gb_u32 rom_size;
    gb_u8 *cram;            /* cartridge RAM, gb_cram_alloc_size() bytes */
    gb_u32 cram_size;       /* real size from the header (0 = none) */
    gb_u16 *fb;             /* 160*144 RGB565, written line by line */
    gb_s16 *abuf;           /* interleaved stereo samples */
    gb_u32 abuf_frames;     /* capacity in stereo frames */
    gb_u32 abuf_pos;        /* frames written; frontend resets to 0 */
    gb_u32 audio_rate;      /* 0 = audio synthesis off */
    gb_u32 (*time_cb)(void *user);          /* seconds, for MBC3 RTC */
    void   (*serial_cb)(void *user, gb_u8);  /* byte sent over link */
    void   *user;
    gb_u8  skip_render;     /* 1 = run the PPU but do not draw (frameskip) */
    gb_u8  frame_ready;     /* set when VBlank starts */
    gb_u8  cram_dirty;      /* set when cart RAM / RTC was written */
    gb_u16 dmg_rgb[4];      /* DMG shades in RGB565, lightest first */
    /* computed memory maps (rebuilt by gb_remap) */
    const gb_u8 *rmap[16];
    gb_u8 *wmap[16];
    gb_s32 hp_l, hp_r;      /* audio DC filter */
    /* scheduler: CPU cycles executed but not yet applied to timer/PPU/APU */
    gb_u32 pending;
    gb_u32 batch;           /* cycles run since the budget was computed */
    gb_u8  resched;         /* an I/O write may have moved the next event */
    gb_u32 frame_dots;

    /* ---------------- everything below is saved in states ---------------- */
    gb_u32 state_magic;

    /* CPU */
    gb_u8  a, f, b, c, d, e, h, l;
    gb_u16 sp, pc;
    gb_u8  ime, ei_delay, halted, halt_bug, stopped;
    gb_u8  cgb, double_speed;

    /* memory */
    gb_u8  vram[0x4000];
    gb_u8  wram[0x8000];
    gb_u8  oam[0xA0];
    gb_u8  hram[0x80];
    gb_u8  io[0x80];
    gb_u8  ie;
    gb_u8  vram_bank, wram_bank;

    /* cartridge */
    gb_u8  mbc;             /* 0 none, 1 MBC1, 2 MBC2, 3 MBC3, 5 MBC5 */
    gb_u8  has_battery, has_rtc, rumble;
    gb_u16 rom_banks;
    gb_u16 rom_bank;
    gb_u8  rom_bank_hi;     /* MBC1 upper bits / MBC5 bit 8 */
    gb_u8  ram_bank, ram_enable, mbc1_mode;
    gb_u8  rtc_regs[5], rtc_latched[5], rtc_latch_prev;
    gb_u32 rtc_last;

    /* timer */
    gb_u32 div_counter;
    gb_u32 timer_acc;

    /* joypad */
    gb_u8  joy;

    /* serial */
    gb_s32 serial_cycles;

    /* PPU */
    gb_s32 ppu_dot;
    gb_s32 ppu_next;        /* ppu_dot value of the next mode change */
    gb_u8  ppu_mode;
    gb_u8  win_line;
    gb_u8  stat_line;
    gb_u8  bgpal[64], objpal[64];
    gb_u16 bgrgb[32], objrgb[32];

    /* CGB HDMA */
    gb_u16 hdma_src, hdma_dst;
    gb_u8  hdma_len, hdma_active;

    /* APU */
    gb_chan_t ch[4];
    gb_u8  apu_on;
    gb_u8  fs_step;
    gb_u32 fs_counter;
    gb_u32 sample_clock;
    gb_u32 apu_since;

    gb_u32 state_end;
} gb_t;

/* ---- public API ---- */

/* Bytes of cart RAM the frontend must allocate for this ROM (>= 0x2000). */
gb_u32 gb_cram_alloc_size(const gb_u8 *rom, gb_u32 rom_size);
/* Size of cart RAM worth saving to a .sav file (0 if no battery). */
gb_u32 gb_save_size(const gb_t *gb);

/* Set rom/rom_size/cram/fb (and optionally abuf/audio_rate) first. */
int  gb_load_rom(gb_t *gb, int allow_cgb);
void gb_reset(gb_t *gb);
void gb_run_frame(gb_t *gb);
void gb_set_dmg_palette(gb_t *gb, const gb_u32 rgb[4]); /* 0xRRGGBB */
int  gb_is_cgb(const gb_t *gb);
void gb_title(const gb_t *gb, char out[17]);

/* Battery RAM: the frontend reads/writes gb->cram directly.
 * RTC state (48 bytes, VBA-M compatible) follows it in .sav files. */
void gb_rtc_save(gb_t *gb, gb_u8 out[48]);
void gb_rtc_load(gb_t *gb, const gb_u8 in[48]);

/* Save states */
gb_u32 gb_state_size(const gb_t *gb);
void   gb_state_save(gb_t *gb, gb_u8 *out);
int    gb_state_load(gb_t *gb, const gb_u8 *in, gb_u32 size);

/* ---- internal ---- */
void   gb_remap(gb_t *gb);
gb_u8  gb_read_slow(gb_t *gb, gb_u16 addr);
void   gb_write_slow(gb_t *gb, gb_u16 addr, gb_u8 v);
void   gb_ppu_event(gb_t *gb);
void   gb_ppu_lcdc_write(gb_t *gb, gb_u8 v);
void   gb_ppu_stat_update(gb_t *gb);
void   gb_ppu_set_cgb_color(gb_t *gb, int obj, int index);
void   gb_apu_write(gb_t *gb, gb_u16 addr, gb_u8 v);
gb_u8  gb_apu_read(gb_t *gb, gb_u16 addr);
void   gb_apu_frame_seq(gb_t *gb);
void   gb_apu_sample(gb_t *gb);
void   gb_apu_reset(gb_t *gb);
void   gb_hdma_hblank(gb_t *gb);
void   gb_sync(gb_t *gb);

#define GB_IO(gb, reg) ((gb)->io[(reg) & 0x7F])
#define GB_IF   0xFF0F
#define GB_LCDC 0xFF40
#define GB_STAT 0xFF41
#define GB_SCY  0xFF42
#define GB_SCX  0xFF43
#define GB_LY   0xFF44
#define GB_LYC  0xFF45
#define GB_BGP  0xFF47
#define GB_OBP0 0xFF48
#define GB_OBP1 0xFF49
#define GB_WY   0xFF4A
#define GB_WX   0xFF4B

#define GB_INT_VBLANK 0x01
#define GB_INT_STAT   0x02
#define GB_INT_TIMER  0x04
#define GB_INT_SERIAL 0x08
#define GB_INT_JOYPAD 0x10

#ifdef __cplusplus
}
#endif

#endif
