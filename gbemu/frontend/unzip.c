/* unzip.c - minimal ZIP reader with a compact DEFLATE decoder.
 * No libc, no allocation: Huffman tables live on the stack (~2.5 KB). */
#include "unzip.h"

/* ------------------------------------------------------------------ */
/* DEFLATE (RFC 1951)                                                  */

typedef struct {
    const gb_u8 *src, *end;
    gb_u32 bits;
    int nbits;
    gb_u8 *out;
    gb_u32 pos, size;
    int err;
} inf_t;

typedef struct {
    gb_u16 count[16];    /* codes per length */
    gb_u16 sym[320];     /* symbols ordered by code */
} huff_t;

static int getbits(inf_t *s, int n)
{
    int v;
    while (s->nbits < n) {
        if (s->src >= s->end) { s->err = 1; return 0; }
        s->bits |= (gb_u32)(*s->src++) << s->nbits;
        s->nbits += 8;
    }
    v = (int)(s->bits & ((1u << n) - 1));
    s->bits >>= n;
    s->nbits -= n;
    return v;
}

static void build(huff_t *h, const gb_u8 *lengths, int n)
{
    gb_u16 offs[16];
    int i;
    for (i = 0; i < 16; i++) h->count[i] = 0;
    for (i = 0; i < n; i++) h->count[lengths[i]]++;
    h->count[0] = 0;
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = (gb_u16)(offs[i] + h->count[i]);
    for (i = 0; i < n; i++) if (lengths[i]) h->sym[offs[lengths[i]]++] = (gb_u16)i;
}

/* canonical Huffman decode, one bit at a time (codes are MSB-first) */
static int decode(inf_t *s, const huff_t *h)
{
    int code = 0, first = 0, index = 0, len;
    for (len = 1; len < 16; len++) {
        code |= getbits(s, 1);
        if (s->err) return -1;
        if (code - h->count[len] < first) return h->sym[index + (code - first)];
        index += h->count[len];
        first += h->count[len];
        first <<= 1;
        code <<= 1;
    }
    s->err = 1;
    return -1;
}

static const gb_u16 len_base[29] = {
    3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
    35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const gb_u8 len_extra[29] = {
    0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const gb_u16 dist_base[30] = {
    1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
    257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const gb_u8 dist_extra[30] = {
    0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static int inflate_codes(inf_t *s, const huff_t *lit, const huff_t *dist)
{
    for (;;) {
        int sym = decode(s, lit);
        if (s->err) return 1;
        if (sym < 256) {
            if (s->pos >= s->size) return 1;
            s->out[s->pos++] = (gb_u8)sym;
        } else if (sym == 256) {
            return 0;
        } else {
            gb_u32 len, d;
            sym -= 257;
            if (sym >= 29) return 1;
            len = len_base[sym] + (gb_u32)getbits(s, len_extra[sym]);
            sym = decode(s, dist);
            if (s->err || sym < 0 || sym >= 30) return 1;
            d = dist_base[sym] + (gb_u32)getbits(s, dist_extra[sym]);
            if (s->err || d > s->pos || s->pos + len > s->size) return 1;
            while (len--) { s->out[s->pos] = s->out[s->pos - d]; s->pos++; }
        }
    }
}

static int inflate_dynamic(inf_t *s)
{
    static const gb_u8 order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    gb_u8 lengths[320];
    huff_t lit, dist;
    int nlen = getbits(s, 5) + 257, ndist = getbits(s, 5) + 1, ncode = getbits(s, 4) + 4;
    int i, n = 0;
    if (s->err || nlen > 286 || ndist > 30) return 1;
    for (i = 0; i < 19; i++) lengths[i] = 0;
    for (i = 0; i < ncode; i++) lengths[order[i]] = (gb_u8)getbits(s, 3);
    build(&lit, lengths, 19);
    while (n < nlen + ndist) {
        int sym = decode(s, &lit), rep = 0;
        gb_u8 val = 0;
        if (s->err) return 1;
        if (sym < 16) { lengths[n++] = (gb_u8)sym; continue; }
        if (sym == 16) { if (!n) return 1; val = lengths[n - 1]; rep = 3 + getbits(s, 2); }
        else if (sym == 17) rep = 3 + getbits(s, 3);
        else rep = 11 + getbits(s, 7);
        if (n + rep > nlen + ndist) return 1;
        while (rep--) lengths[n++] = val;
    }
    build(&lit, lengths, nlen);
    build(&dist, lengths + nlen, ndist);
    return inflate_codes(s, &lit, &dist);
}

static int inflate_fixed(inf_t *s)
{
    gb_u8 lengths[320];
    huff_t lit, dist;
    int i;
    for (i = 0; i < 144; i++) lengths[i] = 8;
    for (; i < 256; i++) lengths[i] = 9;
    for (; i < 280; i++) lengths[i] = 7;
    for (; i < 288; i++) lengths[i] = 8;
    build(&lit, lengths, 288);
    for (i = 0; i < 30; i++) lengths[i] = 5;
    build(&dist, lengths, 30);
    return inflate_codes(s, &lit, &dist);
}

int inflate_raw(const gb_u8 *src, gb_u32 src_size, gb_u8 *out, gb_u32 out_size)
{
    inf_t s;
    int last;
    s.src = src; s.end = src + src_size; s.bits = 0; s.nbits = 0;
    s.out = out; s.pos = 0; s.size = out_size; s.err = 0;
    do {
        int type;
        last = getbits(&s, 1);
        type = getbits(&s, 2);
        if (s.err) return 1;
        if (type == 0) {
            gb_u32 len;
            s.bits = 0; s.nbits = 0;   /* align to byte */
            if (s.end - s.src < 4) return 1;
            len = s.src[0] | (s.src[1] << 8);
            s.src += 4;
            if ((gb_u32)(s.end - s.src) < len || s.pos + len > s.size) return 1;
            while (len--) s.out[s.pos++] = *s.src++;
        } else if (type == 1) {
            if (inflate_fixed(&s)) return 1;
        } else if (type == 2) {
            if (inflate_dynamic(&s)) return 1;
        } else return 1;
    } while (!last);
    return s.pos == s.size ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* ZIP container                                                       */

static gb_u32 rd16(const gb_u8 *p) { return p[0] | (p[1] << 8); }
static gb_u32 rd32(const gb_u8 *p) { return p[0] | (p[1] << 8) | ((gb_u32)p[2] << 16) | ((gb_u32)p[3] << 24); }

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

static int is_rom_name(const gb_u8 *name, gb_u32 len)
{
    static const char *const exts[4] = { ".gb", ".gbc", ".cgb", ".sgb" };
    int e;
    for (e = 0; e < 4; e++) {
        const char *x = exts[e];
        gb_u32 n = 0, i;
        while (x[n]) n++;
        if (len < n) continue;
        for (i = 0; i < n; i++) if (lower(name[len - n + i]) != x[i]) break;
        if (i == n) return 1;
    }
    return 0;
}

int unzip_find_rom(const gb_u8 *zip, gb_u32 zip_size, gb_u32 *entry, gb_u32 *out_size)
{
    gb_u32 eocd, cd, count, i, p;
    if (zip_size < 22) return UNZIP_ERR_FORMAT;
    /* end of central directory record: search back over the comment */
    eocd = zip_size - 22;
    for (;;) {
        if (rd32(zip + eocd) == 0x06054B50) break;
        if (eocd == 0 || zip_size - eocd > 22 + 65535) return UNZIP_ERR_FORMAT;
        eocd--;
    }
    count = rd16(zip + eocd + 10);
    cd = rd32(zip + eocd + 16);
    p = cd;
    for (i = 0; i < count; i++) {
        gb_u32 nlen, xlen, clen;
        if (p + 46 > zip_size || rd32(zip + p) != 0x02014B50) return UNZIP_ERR_FORMAT;
        nlen = rd16(zip + p + 28);
        xlen = rd16(zip + p + 30);
        clen = rd16(zip + p + 32);
        if (p + 46 + nlen > zip_size) return UNZIP_ERR_FORMAT;
        if (is_rom_name(zip + p + 46, nlen)) {
            *entry = p;
            *out_size = rd32(zip + p + 24);
            return UNZIP_OK;
        }
        p += 46 + nlen + xlen + clen;
    }
    return UNZIP_ERR_NOROM;
}

int unzip_extract(const gb_u8 *zip, gb_u32 zip_size, gb_u32 entry, gb_u8 *out, gb_u32 out_size)
{
    gb_u32 method = rd16(zip + entry + 10);
    gb_u32 csize = rd32(zip + entry + 20);
    gb_u32 local = rd32(zip + entry + 42);
    gb_u32 data;
    if (local + 30 > zip_size || rd32(zip + local) != 0x04034B50) return UNZIP_ERR_FORMAT;
    data = local + 30 + rd16(zip + local + 26) + rd16(zip + local + 28);
    if (data > zip_size || csize > zip_size - data) return UNZIP_ERR_FORMAT;
    if (method == 0) {
        gb_u32 i;
        if (csize != out_size) return UNZIP_ERR_SIZE;
        for (i = 0; i < csize; i++) out[i] = zip[data + i];
        return UNZIP_OK;
    }
    if (method != 8) return UNZIP_ERR_METHOD;
    return inflate_raw(zip + data, csize, out, out_size) ? UNZIP_ERR_FORMAT : UNZIP_OK;
}
