/*
 * gb_cpu.c - Sharp LR35902 interpreter and the main frame loop.
 * Timing is instruction-granular: after each instruction the timer,
 * PPU, APU and serial port are advanced by its cycle count.
 */
#include "gb.h"

#define FZ 0x80
#define FN 0x40
#define FH 0x20
#define FC 0x10

static const gb_u8 op_cycles[256] = {
/*        0  1  2  3  4  5  6  7  8  9  A  B  C  D  E  F */
/* 0 */   4,12, 8, 8, 4, 4, 8, 4,20, 8, 8, 8, 4, 4, 8, 4,
/* 1 */   4,12, 8, 8, 4, 4, 8, 4,12, 8, 8, 8, 4, 4, 8, 4,
/* 2 */   8,12, 8, 8, 4, 4, 8, 4, 8, 8, 8, 8, 4, 4, 8, 4,
/* 3 */   8,12, 8, 8,12,12,12, 4, 8, 8, 8, 8, 4, 4, 8, 4,
/* 4 */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* 5 */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* 6 */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* 7 */   8, 8, 8, 8, 8, 8, 4, 8, 4, 4, 4, 4, 4, 4, 8, 4,
/* 8 */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* 9 */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* A */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* B */   4, 4, 4, 4, 4, 4, 8, 4, 4, 4, 4, 4, 4, 4, 8, 4,
/* C */   8,12,12,16,12,16, 8,16, 8,16,12, 0,12,24, 8,16,
/* D */   8,12,12, 4,12,16, 8,16, 8,16,12, 4,12, 4, 8,16,
/* E */  12,12, 8, 4, 4,16, 8,16,16, 4,16, 4, 4, 4, 8,16,
/* F */  12,12, 8, 4, 4,16, 8,16,12, 8,16, 4, 4, 4, 8,16
};

static const gb_u16 tac_period[4] = { 1024, 16, 64, 256 };

#define RD(a) gb_rd(gb, (gb_u16)(a))
#define WR(a, v) gb_wr(gb, (gb_u16)(a), (gb_u8)(v))

static GB_INLINE gb_u8 gb_rd(gb_t *gb, gb_u16 a)
{
    const gb_u8 *p = gb->rmap[a >> 12];
    if (p) return p[a & 0xFFF];
    if (a >= 0xFF80 && a != 0xFFFF) return gb->hram[a - 0xFF80];
    return gb_read_slow(gb, a);
}

static GB_INLINE void gb_wr(gb_t *gb, gb_u16 a, gb_u8 v)
{
    gb_u8 *p = gb->wmap[a >> 12];
    if (p) { p[a & 0xFFF] = v; return; }
    if (a >= 0xFF80 && a != 0xFFFF) { gb->hram[a - 0xFF80] = v; return; }
    gb_write_slow(gb, a, v);
}

#define BC ((gb_u16)((gb->b << 8) | gb->c))
#define DE ((gb_u16)((gb->d << 8) | gb->e))
#define HL ((gb_u16)((gb->h << 8) | gb->l))
#define SET_BC(v) do { gb_u16 t_ = (gb_u16)(v); gb->b = (gb_u8)(t_ >> 8); gb->c = (gb_u8)t_; } while (0)
#define SET_DE(v) do { gb_u16 t_ = (gb_u16)(v); gb->d = (gb_u8)(t_ >> 8); gb->e = (gb_u8)t_; } while (0)
#define SET_HL(v) do { gb_u16 t_ = (gb_u16)(v); gb->h = (gb_u8)(t_ >> 8); gb->l = (gb_u8)t_; } while (0)

static GB_INLINE gb_u8 imm8(gb_t *gb)
{
    return gb_rd(gb, gb->pc++);
}

static GB_INLINE gb_u16 imm16(gb_t *gb)
{
    gb_u8 lo = gb_rd(gb, gb->pc++);
    gb_u8 hi = gb_rd(gb, gb->pc++);
    return (gb_u16)(lo | (hi << 8));
}

static GB_INLINE void push16(gb_t *gb, gb_u16 v)
{
    gb->sp--; gb_wr(gb, gb->sp, (gb_u8)(v >> 8));
    gb->sp--; gb_wr(gb, gb->sp, (gb_u8)v);
}

static GB_INLINE gb_u16 pop16(gb_t *gb)
{
    gb_u8 lo = gb_rd(gb, gb->sp++);
    gb_u8 hi = gb_rd(gb, gb->sp++);
    return (gb_u16)(lo | (hi << 8));
}

/* register by 3-bit index; 6 = (HL) */
static GB_INLINE gb_u8 get_r(gb_t *gb, int i)
{
    switch (i) {
    case 0: return gb->b; case 1: return gb->c; case 2: return gb->d; case 3: return gb->e;
    case 4: return gb->h; case 5: return gb->l; case 6: return gb_rd(gb, HL); default: return gb->a;
    }
}

static GB_INLINE void set_r(gb_t *gb, int i, gb_u8 v)
{
    switch (i) {
    case 0: gb->b = v; break; case 1: gb->c = v; break; case 2: gb->d = v; break; case 3: gb->e = v; break;
    case 4: gb->h = v; break; case 5: gb->l = v; break; case 6: gb_wr(gb, HL, v); break; default: gb->a = v; break;
    }
}

static GB_INLINE void alu(gb_t *gb, int op, gb_u8 v)
{
    gb_u8 a = gb->a;
    unsigned r;
    int c;
    switch (op) {
    case 0: /* ADD */
        r = a + v;
        gb->f = (gb_u8)(((r & 0xFF) ? 0 : FZ) | (((a & 0xF) + (v & 0xF)) > 0xF ? FH : 0) | (r > 0xFF ? FC : 0));
        gb->a = (gb_u8)r;
        break;
    case 1: /* ADC */
        c = (gb->f & FC) ? 1 : 0;
        r = a + v + c;
        gb->f = (gb_u8)(((r & 0xFF) ? 0 : FZ) | (((a & 0xF) + (v & 0xF) + c) > 0xF ? FH : 0) | (r > 0xFF ? FC : 0));
        gb->a = (gb_u8)r;
        break;
    case 2: /* SUB */
        r = (unsigned)(a - v);
        gb->f = (gb_u8)(FN | (((r & 0xFF) == 0) ? FZ : 0) | ((a & 0xF) < (v & 0xF) ? FH : 0) | (a < v ? FC : 0));
        gb->a = (gb_u8)r;
        break;
    case 3: /* SBC */
        c = (gb->f & FC) ? 1 : 0;
        r = (unsigned)(a - v - c);
        gb->f = (gb_u8)(FN | (((r & 0xFF) == 0) ? FZ : 0) | ((a & 0xF) < (v & 0xF) + c ? FH : 0) | (a < v + c ? FC : 0));
        gb->a = (gb_u8)r;
        break;
    case 4: gb->a = (gb_u8)(a & v); gb->f = (gb_u8)((gb->a ? 0 : FZ) | FH); break;
    case 5: gb->a = (gb_u8)(a ^ v); gb->f = (gb_u8)(gb->a ? 0 : FZ); break;
    case 6: gb->a = (gb_u8)(a | v); gb->f = (gb_u8)(gb->a ? 0 : FZ); break;
    default: /* CP */
        gb->f = (gb_u8)(FN | (a == v ? FZ : 0) | ((a & 0xF) < (v & 0xF) ? FH : 0) | (a < v ? FC : 0));
        break;
    }
}

static GB_INLINE gb_u8 inc8(gb_t *gb, gb_u8 v)
{
    v++;
    gb->f = (gb_u8)((gb->f & FC) | (v ? 0 : FZ) | ((v & 0xF) == 0 ? FH : 0));
    return v;
}

static GB_INLINE gb_u8 dec8(gb_t *gb, gb_u8 v)
{
    v--;
    gb->f = (gb_u8)((gb->f & FC) | FN | (v ? 0 : FZ) | ((v & 0xF) == 0xF ? FH : 0));
    return v;
}

static GB_INLINE void add_hl(gb_t *gb, gb_u16 v)
{
    unsigned hl = HL;
    unsigned r = hl + v;
    gb->f = (gb_u8)((gb->f & FZ) | (((hl & 0xFFF) + (v & 0xFFF)) > 0xFFF ? FH : 0) | (r > 0xFFFF ? FC : 0));
    SET_HL(r);
}

static GB_INLINE gb_u16 sp_plus_e(gb_t *gb)
{
    gb_u8 e = imm8(gb);
    gb_u16 sp = gb->sp;
    gb->f = (gb_u8)((((sp & 0xF) + (e & 0xF)) > 0xF ? FH : 0) | (((sp & 0xFF) + e) > 0xFF ? FC : 0));
    return (gb_u16)(sp + (gb_s8)e);
}

static int exec_cb(gb_t *gb)
{
    gb_u8 op = imm8(gb);
    int x = op >> 6, y = (op >> 3) & 7, z = op & 7;
    gb_u8 v = get_r(gb, z), r = 0;
    int cyc = (z == 6) ? 16 : 8;
    switch (x) {
    case 0: {
        int c = 0;
        switch (y) {
        case 0: c = v >> 7; r = (gb_u8)((v << 1) | c); break;                       /* RLC */
        case 1: c = v & 1; r = (gb_u8)((v >> 1) | (c << 7)); break;                 /* RRC */
        case 2: c = v >> 7; r = (gb_u8)((v << 1) | ((gb->f & FC) ? 1 : 0)); break;  /* RL */
        case 3: c = v & 1; r = (gb_u8)((v >> 1) | ((gb->f & FC) ? 0x80 : 0)); break;/* RR */
        case 4: c = v >> 7; r = (gb_u8)(v << 1); break;                            /* SLA */
        case 5: c = v & 1; r = (gb_u8)((v >> 1) | (v & 0x80)); break;               /* SRA */
        case 6: c = 0; r = (gb_u8)((v >> 4) | (v << 4)); break;                     /* SWAP */
        default: c = v & 1; r = (gb_u8)(v >> 1); break;                            /* SRL */
        }
        gb->f = (gb_u8)((r ? 0 : FZ) | (c ? FC : 0));
        set_r(gb, z, r);
        break;
    }
    case 1: /* BIT */
        gb->f = (gb_u8)((gb->f & FC) | FH | ((v & (1 << y)) ? 0 : FZ));
        if (z == 6) cyc = 12;
        break;
    case 2: set_r(gb, z, (gb_u8)(v & ~(1 << y))); break; /* RES */
    default: set_r(gb, z, (gb_u8)(v | (1 << y))); break;  /* SET */
    }
    return cyc;
}

/* Execute one instruction (or interrupt dispatch / halt step).
 * Returns CPU clock cycles. */
static int cpu_step(gb_t *gb)
{
    gb_u8 op;
    int cyc;
    gb_u8 pending = (gb_u8)(gb->ie & gb->io[0x0F] & 0x1F);

    if (pending) {
        if (gb->halted || gb->stopped) { gb->halted = 0; gb->stopped = 0; }
        if (gb->ime) {
            int bit = 0;
            while (!(pending & (1 << bit))) bit++;
            gb->ime = 0;
            gb->ei_delay = 0;
            gb->io[0x0F] &= (gb_u8)~(1 << bit);
            push16(gb, gb->pc);
            gb->pc = (gb_u16)(0x40 + bit * 8);
            return 20;
        }
    } else if (gb->halted) {
        return 4;
    }
    if (gb->stopped) {
        if (gb->joy) gb->stopped = 0;
        return 4;
    }

    op = gb_rd(gb, gb->pc);
    if (gb->halt_bug) gb->halt_bug = 0;
    else gb->pc++;
    cyc = op_cycles[op];

    switch (op) {
    case 0x00: break;
    case 0x01: { gb_u16 v = imm16(gb); SET_BC(v); break; }
    case 0x02: WR(BC, gb->a); break;
    case 0x03: SET_BC(BC + 1); break;
    case 0x04: gb->b = inc8(gb, gb->b); break;
    case 0x05: gb->b = dec8(gb, gb->b); break;
    case 0x06: gb->b = imm8(gb); break;
    case 0x07: { gb_u8 c = gb->a >> 7; gb->a = (gb_u8)((gb->a << 1) | c); gb->f = (gb_u8)(c ? FC : 0); break; }
    case 0x08: { gb_u16 a = imm16(gb); WR(a, gb->sp); WR(a + 1, gb->sp >> 8); break; }
    case 0x09: add_hl(gb, BC); break;
    case 0x0A: gb->a = RD(BC); break;
    case 0x0B: SET_BC(BC - 1); break;
    case 0x0C: gb->c = inc8(gb, gb->c); break;
    case 0x0D: gb->c = dec8(gb, gb->c); break;
    case 0x0E: gb->c = imm8(gb); break;
    case 0x0F: { gb_u8 c = gb->a & 1; gb->a = (gb_u8)((gb->a >> 1) | (c << 7)); gb->f = (gb_u8)(c ? FC : 0); break; }

    case 0x10: /* STOP */
        gb->pc++;
        if (gb->cgb && (gb->io[0x4D] & 1)) {
            gb_sync(gb);
            gb->resched = 1;
            gb->double_speed ^= 1;
            gb->io[0x4D] = 0;
            gb->div_counter = 0;
        } else {
            gb->stopped = 1;
        }
        break;
    case 0x11: { gb_u16 v = imm16(gb); SET_DE(v); break; }
    case 0x12: WR(DE, gb->a); break;
    case 0x13: SET_DE(DE + 1); break;
    case 0x14: gb->d = inc8(gb, gb->d); break;
    case 0x15: gb->d = dec8(gb, gb->d); break;
    case 0x16: gb->d = imm8(gb); break;
    case 0x17: { gb_u8 c = gb->a >> 7; gb->a = (gb_u8)((gb->a << 1) | ((gb->f & FC) ? 1 : 0)); gb->f = (gb_u8)(c ? FC : 0); break; }
    case 0x18: { gb_s8 e = (gb_s8)imm8(gb); gb->pc = (gb_u16)(gb->pc + e); break; }
    case 0x19: add_hl(gb, DE); break;
    case 0x1A: gb->a = RD(DE); break;
    case 0x1B: SET_DE(DE - 1); break;
    case 0x1C: gb->e = inc8(gb, gb->e); break;
    case 0x1D: gb->e = dec8(gb, gb->e); break;
    case 0x1E: gb->e = imm8(gb); break;
    case 0x1F: { gb_u8 c = gb->a & 1; gb->a = (gb_u8)((gb->a >> 1) | ((gb->f & FC) ? 0x80 : 0)); gb->f = (gb_u8)(c ? FC : 0); break; }

    case 0x20: case 0x28: case 0x30: case 0x38: {
        gb_s8 e = (gb_s8)imm8(gb);
        int take;
        switch (op) {
        case 0x20: take = !(gb->f & FZ); break;
        case 0x28: take = (gb->f & FZ) != 0; break;
        case 0x30: take = !(gb->f & FC); break;
        default:   take = (gb->f & FC) != 0; break;
        }
        if (take) { gb->pc = (gb_u16)(gb->pc + e); cyc += 4; }
        break;
    }
    case 0x21: { gb_u16 v = imm16(gb); SET_HL(v); break; }
    case 0x22: { gb_u16 hl = HL; WR(hl, gb->a); SET_HL(hl + 1); break; }
    case 0x23: SET_HL(HL + 1); break;
    case 0x24: gb->h = inc8(gb, gb->h); break;
    case 0x25: gb->h = dec8(gb, gb->h); break;
    case 0x26: gb->h = imm8(gb); break;
    case 0x27: { /* DAA */
        gb_u8 a = gb->a;
        int c = (gb->f & FC) != 0;
        if (!(gb->f & FN)) {
            if (c || a > 0x99) { a = (gb_u8)(a + 0x60); c = 1; }
            if ((gb->f & FH) || (a & 0x0F) > 0x09) a = (gb_u8)(a + 0x06);
        } else {
            if (c) a = (gb_u8)(a - 0x60);
            if (gb->f & FH) a = (gb_u8)(a - 0x06);
        }
        gb->a = a;
        gb->f = (gb_u8)((gb->f & FN) | (a ? 0 : FZ) | (c ? FC : 0));
        break;
    }
    case 0x29: add_hl(gb, HL); break;
    case 0x2A: { gb_u16 hl = HL; gb->a = RD(hl); SET_HL(hl + 1); break; }
    case 0x2B: SET_HL(HL - 1); break;
    case 0x2C: gb->l = inc8(gb, gb->l); break;
    case 0x2D: gb->l = dec8(gb, gb->l); break;
    case 0x2E: gb->l = imm8(gb); break;
    case 0x2F: gb->a = (gb_u8)~gb->a; gb->f |= FN | FH; break;

    case 0x31: gb->sp = imm16(gb); break;
    case 0x32: { gb_u16 hl = HL; WR(hl, gb->a); SET_HL(hl - 1); break; }
    case 0x33: gb->sp++; break;
    case 0x34: { gb_u16 hl = HL; WR(hl, inc8(gb, RD(hl))); break; }
    case 0x35: { gb_u16 hl = HL; WR(hl, dec8(gb, RD(hl))); break; }
    case 0x36: { gb_u8 v = imm8(gb); WR(HL, v); break; }
    case 0x37: gb->f = (gb_u8)((gb->f & FZ) | FC); break;
    case 0x39: add_hl(gb, gb->sp); break;
    case 0x3A: { gb_u16 hl = HL; gb->a = RD(hl); SET_HL(hl - 1); break; }
    case 0x3B: gb->sp--; break;
    case 0x3C: gb->a = inc8(gb, gb->a); break;
    case 0x3D: gb->a = dec8(gb, gb->a); break;
    case 0x3E: gb->a = imm8(gb); break;
    case 0x3F: gb->f = (gb_u8)((gb->f & FZ) | ((gb->f & FC) ^ FC)); break;

    case 0x76: /* HALT */
        if (!gb->ime && (gb->ie & gb->io[0x0F] & 0x1F)) gb->halt_bug = 1;
        else gb->halted = 1;
        break;

    /* conditional returns / jumps / calls */
    case 0xC0: case 0xC8: case 0xD0: case 0xD8: {
        int take;
        switch (op) {
        case 0xC0: take = !(gb->f & FZ); break;
        case 0xC8: take = (gb->f & FZ) != 0; break;
        case 0xD0: take = !(gb->f & FC); break;
        default:   take = (gb->f & FC) != 0; break;
        }
        if (take) { gb->pc = pop16(gb); cyc += 12; }
        break;
    }
    case 0xC2: case 0xCA: case 0xD2: case 0xDA: {
        gb_u16 a = imm16(gb);
        int take;
        switch (op) {
        case 0xC2: take = !(gb->f & FZ); break;
        case 0xCA: take = (gb->f & FZ) != 0; break;
        case 0xD2: take = !(gb->f & FC); break;
        default:   take = (gb->f & FC) != 0; break;
        }
        if (take) { gb->pc = a; cyc += 4; }
        break;
    }
    case 0xC4: case 0xCC: case 0xD4: case 0xDC: {
        gb_u16 a = imm16(gb);
        int take;
        switch (op) {
        case 0xC4: take = !(gb->f & FZ); break;
        case 0xCC: take = (gb->f & FZ) != 0; break;
        case 0xD4: take = !(gb->f & FC); break;
        default:   take = (gb->f & FC) != 0; break;
        }
        if (take) { push16(gb, gb->pc); gb->pc = a; cyc += 12; }
        break;
    }
    case 0xC1: { gb_u16 v = pop16(gb); SET_BC(v); break; }
    case 0xD1: { gb_u16 v = pop16(gb); SET_DE(v); break; }
    case 0xE1: { gb_u16 v = pop16(gb); SET_HL(v); break; }
    case 0xF1: { gb_u16 v = pop16(gb); gb->a = (gb_u8)(v >> 8); gb->f = (gb_u8)(v & 0xF0); break; }
    case 0xC5: push16(gb, BC); break;
    case 0xD5: push16(gb, DE); break;
    case 0xE5: push16(gb, HL); break;
    case 0xF5: push16(gb, (gb_u16)((gb->a << 8) | gb->f)); break;
    case 0xC3: gb->pc = imm16(gb); break;
    case 0xC9: gb->pc = pop16(gb); break;
    case 0xD9: gb->pc = pop16(gb); gb->ime = 1; break;
    case 0xCD: { gb_u16 a = imm16(gb); push16(gb, gb->pc); gb->pc = a; break; }
    case 0xC7: case 0xCF: case 0xD7: case 0xDF: case 0xE7: case 0xEF: case 0xF7: case 0xFF:
        push16(gb, gb->pc); gb->pc = (gb_u16)(op & 0x38); break;
    case 0xC6: alu(gb, 0, imm8(gb)); break;
    case 0xCE: alu(gb, 1, imm8(gb)); break;
    case 0xD6: alu(gb, 2, imm8(gb)); break;
    case 0xDE: alu(gb, 3, imm8(gb)); break;
    case 0xE6: alu(gb, 4, imm8(gb)); break;
    case 0xEE: alu(gb, 5, imm8(gb)); break;
    case 0xF6: alu(gb, 6, imm8(gb)); break;
    case 0xFE: alu(gb, 7, imm8(gb)); break;
    case 0xCB: cyc = exec_cb(gb); break;
    case 0xE0: { gb_u8 n = imm8(gb); WR(0xFF00 + n, gb->a); break; }
    case 0xF0: { gb_u8 n = imm8(gb); gb->a = RD(0xFF00 + n); break; }
    case 0xE2: WR(0xFF00 + gb->c, gb->a); break;
    case 0xF2: gb->a = RD(0xFF00 + gb->c); break;
    case 0xE8: gb->sp = sp_plus_e(gb); break;
    case 0xF8: { gb_u16 v = sp_plus_e(gb); SET_HL(v); break; }
    case 0xE9: gb->pc = HL; break;
    case 0xF9: gb->sp = HL; break;
    case 0xEA: WR(imm16(gb), gb->a); break;
    case 0xFA: gb->a = RD(imm16(gb)); break;
    case 0xF3: gb->ime = 0; gb->ei_delay = 0; break;
    case 0xFB: if (!gb->ime && !gb->ei_delay) gb->ei_delay = 2; break;

    case 0xD3: case 0xDB: case 0xDD: case 0xE3: case 0xE4: case 0xEB:
    case 0xEC: case 0xED: case 0xF4: case 0xFC: case 0xFD:
        /* illegal opcode: the real CPU locks up */
        gb->pc--;
        gb->halted = 1;
        gb->ime = 0;
        break;

    default:
        if (op >= 0x40 && op < 0x80) {          /* LD r, r' */
            set_r(gb, (op >> 3) & 7, get_r(gb, op & 7));
        } else if (op >= 0x80 && op < 0xC0) {   /* ALU A, r */
            alu(gb, (op >> 3) & 7, get_r(gb, op & 7));
        }
        break;
    }

    if (gb->ei_delay) {
        if (--gb->ei_delay == 0) gb->ime = 1;
    }
    return cyc;
}

/* Apply the pending CPU cycles to the timer, serial port, PPU and APU. */
void gb_sync(gb_t *gb)
{
    gb_u32 cyc = gb->pending;
    gb_u32 dots;
    gb_u8 tac;
    if (!cyc) return;
    gb->pending = 0;
    dots = cyc >> gb->double_speed;
    gb->frame_dots += dots;

    /* timer */
    gb->div_counter += cyc;
    tac = gb->io[0x07];
    if (tac & 4) {
        gb_u32 period = tac_period[tac & 3];
        gb->timer_acc += cyc;
        while (gb->timer_acc >= period) {
            gb->timer_acc -= period;
            if (++gb->io[0x05] == 0) {
                gb->io[0x05] = gb->io[0x06];
                gb->io[0x0F] |= GB_INT_TIMER;
            }
        }
    }

    /* serial (no link partner: receives 0xFF) */
    if (gb->serial_cycles > 0) {
        gb->serial_cycles -= (gb_s32)cyc;
        if (gb->serial_cycles <= 0) {
            gb->serial_cycles = 0;
            if (gb->serial_cb) gb->serial_cb(gb->user, gb->io[0x01]);
            gb->io[0x01] = 0xFF;
            gb->io[0x02] &= 0x7F;
            gb->io[0x0F] |= GB_INT_SERIAL;
        }
    }

    /* PPU */
    gb->ppu_dot += (gb_s32)dots;
    if (gb->ppu_dot >= gb->ppu_next) gb_ppu_event(gb);

    /* APU: step to each frame-sequencer tick and output sample in turn */
    while (dots) {
        gb_u32 step = dots, to_fs = 8192 - gb->fs_counter;
        if (step > to_fs) step = to_fs;
        if (gb->audio_rate) {
            gb_u32 to_sample = (4194304u - gb->sample_clock + gb->audio_rate - 1) / gb->audio_rate;
            if (step > to_sample) step = to_sample;
            gb->apu_since += step;
            gb->sample_clock += step * gb->audio_rate;
            if (gb->sample_clock >= 4194304u) {
                gb->sample_clock -= 4194304u;
                gb_apu_sample(gb);
            }
        }
        gb->fs_counter += step;
        if (gb->fs_counter >= 8192) {
            gb->fs_counter -= 8192;
            gb_apu_frame_seq(gb);
        }
        dots -= step;
    }
}

/* CPU cycles until the next event that can raise an interrupt or end the frame. */
static gb_u32 next_event(gb_t *gb)
{
    gb_u32 n = 4096, t;
    gb_u8 tac = gb->io[0x07];
    if (gb->io[0x40] & 0x80) {
        t = (gb_u32)(gb->ppu_next - gb->ppu_dot) << gb->double_speed;
        if (t < n) n = t;
    } else {
        t = gb->frame_dots < 70224 ? (70224 - gb->frame_dots) << gb->double_speed : 4;
        if (t < n) n = t;
    }
    if (tac & 4) {
        gb_u32 period = tac_period[tac & 3];
        t = (255u - gb->io[0x05]) * period + (period - gb->timer_acc);
        if (t < n) n = t;
    }
    if (gb->serial_cycles > 0 && (gb_u32)gb->serial_cycles < n) n = (gb_u32)gb->serial_cycles;
    return n < 4 ? 4 : n;
}

void gb_run_frame(gb_t *gb)
{
    gb->frame_ready = 0;
    gb->frame_dots = 0;
    gb_sync(gb);
    for (;;) {
        gb_u32 budget = next_event(gb);
        gb->batch = 0;
        gb->resched = 0;
        while (gb->batch < budget && !gb->resched) {
            gb_u32 c;
            if ((gb->halted || gb->stopped) && !(gb->ie & gb->io[0x0F] & 0x1F)) {
                /* nothing can happen until the next event: skip to it */
                c = budget - gb->batch;
                if (gb->stopped && gb->joy) { gb->stopped = 0; c = 4; }
            } else {
                c = (gb_u32)cpu_step(gb);
            }
            gb->batch += c;
            gb->pending += c;
        }
        gb_sync(gb);
        if (gb->frame_ready) break;
        if (gb->frame_dots >= 70224 && !(gb->io[0x40] & 0x80)) break;
        if (gb->frame_dots >= 70224 * 2) break;
    }
}
