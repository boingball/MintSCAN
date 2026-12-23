/* JPEG (baseline, 8 bit) to PNG. See jpeg_png.h. */
#include <stdlib.h>
#include <string.h>
#include <zlib.h>
#include "jpeg_png.h"

#define IN_SIZE  8192
#define OUT_SIZE 8192

struct huff {
    unsigned char look_len[256];   /* codes of 8 bits or fewer, by next byte */
    unsigned char look_val[256];
    long maxcode[18];              /* -1: no codes of this length */
    long valoff[17];
    unsigned char vals[256];
    int defined;
};

struct component {
    int id, h, v, tq, td, ta;
    int pred;
    int stride;                    /* samples in one row of the band */
    unsigned char *band;           /* v * 8 rows */
};

struct conv {
    const struct ms_convert_io *io;
    const char *error;

    unsigned char in[IN_SIZE];
    int in_pos, in_len;
    unsigned long bits;
    int nbits;
    int marker;                    /* marker met inside the scan data */
    int padded;                    /* made-up bytes handed out after it */

    unsigned short quant[4][64];
    int quant_defined[4];
    struct huff dc[4], ac[4];
    struct component comp[3];
    int ncomp, width, height, hmax, vmax, restart;
    int adobe_transform;           /* -1 when there is no Adobe marker */
    int density;

    unsigned char out[OUT_SIZE];
    z_stream z;
    int z_open;
    unsigned char *row;            /* filter byte, then the differences */
    unsigned char *line;           /* the pixels of the row above */
    unsigned char *plain;          /* per MCU: all its rows are the same */
    int grey;
    short cr_r[256], cb_b[256];
    long cr_g[256], cb_g[256];
};

static const unsigned char zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63
};

/* ---- Reading ----------------------------------------------------- */

static int get_byte(struct conv *c) {
    if (c->in_pos >= c->in_len) {
        c->in_len = c->io->read(c->io->ctx, c->in, IN_SIZE);
        c->in_pos = 0;
        if (c->in_len <= 0) {
            c->in_len = 0;
            return -1;
        }
    }
    return c->in[c->in_pos++];
}

static int get_word(struct conv *c) {
    int a = get_byte(c), b = get_byte(c);
    return (a < 0 || b < 0) ? -1 : (a << 8) | b;
}

/* Keeps at least 17 bits ready. A marker or the end of the file is padded
   with zeros: a complete scan never needs more than the last few. */
static void fill_bits(struct conv *c) {
    while (c->nbits <= 24) {
        int b = 0;
        if (!c->marker) {
            b = get_byte(c);
            if (b == 0xFF) {
                int m;
                do m = get_byte(c); while (m == 0xFF);
                if (m != 0) {
                    c->marker = m < 0 ? 0xD9 : m;
                    b = 0;
                }
            } else if (b < 0) {
                c->marker = 0xD9;
                b = 0;
            }
        }
        if (c->marker) c->padded++;
        c->bits |= (unsigned long)b << (24 - c->nbits);
        c->nbits += 8;
    }
}

static int get_huff(struct conv *c, const struct huff *h) {
    long code;
    int len;

    if (c->nbits < 17) fill_bits(c);
    len = h->look_len[(c->bits >> 24) & 0xFF];
    if (len) {
        int v = h->look_val[(c->bits >> 24) & 0xFF];
        c->bits = (c->bits << len) & 0xFFFFFFFFUL;
        c->nbits -= len;
        return v;
    }
    for (len = 9; len <= 16; len++) {
        code = (long)((c->bits & 0xFFFFFFFFUL) >> (32 - len));
        if (h->maxcode[len] >= 0 && code <= h->maxcode[len]) {
            long i = code + h->valoff[len];
            if (i < 0 || i > 255) break;
            c->bits = (c->bits << len) & 0xFFFFFFFFUL;
            c->nbits -= len;
            return h->vals[i];
        }
    }
    return -1;
}

static int get_value(struct conv *c, int n) {
    long v;
    if (!n) return 0;
    if (c->nbits < n) fill_bits(c);
    v = (long)((c->bits & 0xFFFFFFFFUL) >> (32 - n));
    c->bits = (c->bits << n) & 0xFFFFFFFFUL;
    c->nbits -= n;
    if (v < (1L << (n - 1))) v -= (1L << n) - 1;
    return (int)v;
}

/* ---- Header segments --------------------------------------------- */

static int read_quant(struct conv *c, int len) {
    while (len > 0) {
        int pq = get_byte(c), i;
        if (pq < 0 || (pq & 15) > 3 || (pq >> 4) > 1) return 0;
        for (i = 0; i < 64; i++) {
            int v = (pq >> 4) ? get_word(c) : get_byte(c);
            if (v < 0) return 0;
            c->quant[pq & 15][zigzag[i]] = (unsigned short)v;
        }
        c->quant_defined[pq & 15] = 1;
        len -= 65 + ((pq >> 4) ? 64 : 0);
    }
    return len == 0;
}

static int read_huff(struct conv *c, int len) {
    while (len > 0) {
        int tc = get_byte(c), i, l, k = 0, total = 0;
        int counts[17];
        long code = 0;
        struct huff *h;

        if (tc < 0 || (tc & 15) > 3 || (tc >> 4) > 1) return 0;
        h = (tc >> 4) ? &c->ac[tc & 15] : &c->dc[tc & 15];
        for (l = 1; l <= 16; l++) {
            counts[l] = get_byte(c);
            if (counts[l] < 0) return 0;
            total += counts[l];
        }
        if (total > 256) return 0;
        memset(h, 0, sizeof(*h));
        for (i = 0; i < total; i++) {
            int v = get_byte(c);
            if (v < 0) return 0;
            h->vals[i] = (unsigned char)v;
        }
        for (l = 1; l <= 16; l++) {
            h->valoff[l] = k - code;
            for (i = 0; i < counts[l]; i++, k++, code++) {
                if (code >= (1L << l)) return 0;
                if (l <= 8) {
                    int first = (int)(code << (8 - l)), n = 1 << (8 - l);
                    memset(h->look_len + first, l, (size_t)n);
                    memset(h->look_val + first, h->vals[k], (size_t)n);
                }
            }
            h->maxcode[l] = counts[l] ? code - 1 : -1;
            code <<= 1;
        }
        h->defined = 1;
        len -= 17 + total;
    }
    return len == 0;
}

static int read_frame(struct conv *c, int len) {
    int i;

    if (get_byte(c) != 8) { c->error = "not an 8-bit JPEG"; return 0; }
    c->height = get_word(c);
    c->width = get_word(c);
    c->ncomp = get_byte(c);
    if (c->ncomp != 1 && c->ncomp != 3) {
        c->error = "not a grey or colour JPEG";
        return 0;
    }
    if (c->height <= 0) { c->error = "the JPEG does not give its height"; return 0; }
    if (c->width <= 0 || len != 6 + 3 * c->ncomp) return 0;
    c->hmax = c->vmax = 1;
    for (i = 0; i < c->ncomp; i++) {
        struct component *p = &c->comp[i];
        int hv;
        p->id = get_byte(c);
        hv = get_byte(c);
        p->tq = get_byte(c);
        if (hv < 0 || p->tq < 0 || p->tq > 3) return 0;
        p->h = hv >> 4;
        p->v = hv & 15;
        if (p->h < 1 || p->h > 4 || p->v < 1 || p->v > 4) return 0;
        /* One component on its own is stored block by block. */
        if (c->ncomp == 1) p->h = p->v = 1;
        if (p->h > c->hmax) c->hmax = p->h;
        if (p->v > c->vmax) c->vmax = p->v;
    }
    for (i = 0; i < c->ncomp; i++)
        if (c->hmax % c->comp[i].h || c->vmax % c->comp[i].v) {
            c->error = "unusual JPEG colour layout";
            return 0;
        }
    return 1;
}

static int read_scan_header(struct conv *c, int len) {
    int n = get_byte(c), i, j;

    if (n != c->ncomp) { c->error = "JPEG has separate colour scans"; return 0; }
    if (len != 4 + 2 * n) return 0;
    for (i = 0; i < n; i++) {
        int id = get_byte(c), t = get_byte(c);
        if (id < 0 || t < 0 || (t >> 4) > 3 || (t & 15) > 3) return 0;
        for (j = 0; j < n && c->comp[j].id != id; j++) ;
        if (j != i) return 0;
        c->comp[i].td = t >> 4;
        c->comp[i].ta = t & 15;
        if (!c->dc[t >> 4].defined || !c->ac[t & 15].defined ||
            !c->quant_defined[c->comp[i].tq]) return 0;
    }
    get_byte(c); get_byte(c);
    return get_byte(c) >= 0;
}

/* Everything up to the picture data. */
static int read_headers(struct conv *c) {
    int frame = 0;

    if (get_byte(c) != 0xFF || get_byte(c) != 0xD8) {
        c->error = "not a JPEG";
        return 0;
    }
    for (;;) {
        int m, len;
        do m = get_byte(c); while (m >= 0 && m != 0xFF);
        do m = get_byte(c); while (m == 0xFF);
        if (m < 0 || m == 0xD9) return 0;
        if (m == 0 || m == 1 || (m >= 0xD0 && m <= 0xD8)) continue;
        len = get_word(c) - 2;
        if (len < 0) return 0;

        if (m == 0xDB) {
            if (!read_quant(c, len)) return 0;
        } else if (m == 0xC4) {
            if (!read_huff(c, len)) return 0;
        } else if (m == 0xC0 || m == 0xC1) {
            if (frame || !read_frame(c, len)) return 0;
            frame = 1;
        } else if (m >= 0xC2 && m <= 0xCF && m != 0xC8 && m != 0xCC) {
            c->error = "progressive JPEG";
            return 0;
        } else if (m == 0xDD) {
            if (len != 2) return 0;
            c->restart = get_word(c);
            if (c->restart < 0) return 0;
        } else if (m == 0xDA) {
            return frame && read_scan_header(c, len);
        } else {
            unsigned char seg[12];
            int i;
            for (i = 0; i < len; i++) {
                int b = get_byte(c);
                if (b < 0) return 0;
                if (i < 12) seg[i] = (unsigned char)b;
            }
            if (m == 0xE0 && len >= 12 && !memcmp(seg, "JFIF", 5)) {
                int d = (seg[8] << 8) | seg[9];
                if (seg[7] == 1) c->density = d;
                else if (seg[7] == 2) c->density = (int)((d * 254L + 50) / 100);
            }
            if (m == 0xEE && len >= 12 && !memcmp(seg, "Adobe", 5))
                c->adobe_transform = seg[11];
        }
    }
}

/* ---- Blocks ------------------------------------------------------ */

/* 13-bit constants. Every product is 16 x 16 bits, one instruction on a
   68000. */
#define MUL(v, k) ((long)(short)(v) * (short)(k))
#define DOWN(v, n) (((v) + (1L << ((n) - 1))) >> (n))

static void idct_line(long d0, long d1, long d2, long d3, long d4, long d5,
                      long d6, long d7, long *o, int shift) {
    long z1, z2, z3, z4, z5, t0, t1, t2, t3, t10, t11, t12, t13;

    z1 = MUL(d2 + d6, 4433);
    t2 = z1 - MUL(d6, 15137);
    t3 = z1 + MUL(d2, 6270);
    t0 = (d0 + d4) * 8192;
    t1 = (d0 - d4) * 8192;
    t10 = t0 + t3; t13 = t0 - t3;
    t11 = t1 + t2; t12 = t1 - t2;

    z1 = d7 + d1; z2 = d5 + d3; z3 = d7 + d3; z4 = d5 + d1;
    z5 = MUL(z3 + z4, 9633);
    t0 = MUL(d7, 2446);
    t1 = MUL(d5, 16819);
    t2 = MUL(d3, 25172);
    t3 = MUL(d1, 12299);
    z1 = -MUL(z1, 7373);
    z2 = -MUL(z2, 20995);
    z3 = z5 - MUL(z3, 16069);
    z4 = z5 - MUL(z4, 3196);
    t0 += z1 + z3;
    t1 += z2 + z4;
    t2 += z2 + z3;
    t3 += z1 + z4;

    o[0] = DOWN(t10 + t3, shift); o[7] = DOWN(t10 - t3, shift);
    o[1] = DOWN(t11 + t2, shift); o[6] = DOWN(t11 - t2, shift);
    o[2] = DOWN(t12 + t1, shift); o[5] = DOWN(t12 - t1, shift);
    o[3] = DOWN(t13 + t0, shift); o[4] = DOWN(t13 - t0, shift);
}

static unsigned char clamp(long v) {
    return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v);
}

static void idct(const short *in, unsigned char *out, int stride) {
    long ws[64], o[8];
    int i, j;

    for (i = 0; i < 8; i++) {
        const short *p = in + i;
        if (!(p[8] | p[16] | p[24] | p[32] | p[40] | p[48] | p[56])) {
            long v = (long)p[0] * 4;
            for (j = 0; j < 8; j++) ws[j * 8 + i] = v;
            continue;
        }
        idct_line(p[0], p[8], p[16], p[24], p[32], p[40], p[48], p[56], o, 11);
        for (j = 0; j < 8; j++) ws[j * 8 + i] = o[j];
    }
    for (i = 0; i < 8; i++, out += stride) {
        const long *p = ws + i * 8;
        idct_line(p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], o, 18);
        for (j = 0; j < 8; j++) out[j] = clamp(o[j] + 128);
    }
}

static int decode_block(struct conv *c, struct component *p,
                        unsigned char *out, unsigned char *plain) {
    const unsigned short *q = c->quant[p->tq];
    const struct huff *ac = &c->ac[p->ta];
    short coef[64];
    int s = get_huff(c, &c->dc[p->td]), k, flat = 1;
    long v;

    if (s < 0 || s > 11) return 0;
    p->pred += get_value(c, s);
    if (p->pred < -32768 || p->pred > 32767) return 0;
    memset(coef, 0, sizeof(coef));
    v = (long)p->pred * q[0];
    if (v < -32768 || v > 32767) return 0;
    coef[0] = (short)v;
    for (k = 1; k < 64; k++) {
        int rs = get_huff(c, ac);
        if (rs < 0) return 0;
        s = rs & 15;
        if (!s) {
            if (rs != 0xF0) break;
            k += 15;
            continue;
        }
        k += rs >> 4;
        if (k > 63 || s > 10) return 0;
        v = (long)get_value(c, s) * q[zigzag[k]];
        if (v < -32768) v = -32768;
        if (v > 32767) v = 32767;
        coef[zigzag[k]] = (short)v;
        flat = 0;
    }
    if (flat) {
        /* Blank paper: most of a scanned page. */
        unsigned char fill = clamp(DOWN((long)coef[0], 3) + 128);
        int y;
        for (y = 0; y < 8; y++, out += p->stride) memset(out, fill, 8);
    } else {
        *plain = 0;
        idct(coef, out, p->stride);
    }
    return 1;
}

static int next_restart(struct conv *c, int expect) {
    int i;

    c->bits = 0;
    c->nbits = 0;
    if (!c->marker) {
        int m;
        do m = get_byte(c); while (m >= 0 && m != 0xFF);
        do m = get_byte(c); while (m == 0xFF);
        c->marker = m;
    }
    if (c->marker != 0xD0 + expect) return 0;
    c->marker = 0;
    c->padded = 0;
    for (i = 0; i < c->ncomp; i++) c->comp[i].pred = 0;
    return 1;
}

/* ---- PNG --------------------------------------------------------- */

static void put_long(unsigned char *p, unsigned long v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static int write_all(struct conv *c, const unsigned char *p, int len) {
    if (!c->io->write(c->io->ctx, p, len)) {
        c->error = "could not write the PNG (disk full?)";
        return 0;
    }
    return 1;
}

static int put_chunk(struct conv *c, const char *type,
                     const unsigned char *data, int len) {
    unsigned char b[8];
    uLong crc = crc32(0L, (const Bytef *)type, 4);

    put_long(b, (unsigned long)len);
    memcpy(b + 4, type, 4);
    if (!write_all(c, b, 8)) return 0;
    if (len) {
        crc = crc32(crc, data, (uInt)len);
        if (!write_all(c, data, len)) return 0;
    }
    put_long(b, (unsigned long)crc);
    return write_all(c, b, 4);
}

static int squeeze(struct conv *c, const unsigned char *data, int len,
                   int flush) {
    int r;

    c->z.next_in = (Bytef *)data;
    c->z.avail_in = (uInt)len;
    do {
        if (!c->z.avail_out) {
            if (!put_chunk(c, "IDAT", c->out, OUT_SIZE)) return 0;
            c->z.next_out = c->out;
            c->z.avail_out = OUT_SIZE;
        }
        r = deflate(&c->z, flush);
        if (r == Z_STREAM_ERROR) return 0;
    } while (c->z.avail_in || !c->z.avail_out ||
             (flush == Z_FINISH && r != Z_STREAM_END));
    if (flush == Z_FINISH && c->z.avail_out < OUT_SIZE)
        return put_chunk(c, "IDAT", c->out, (int)(OUT_SIZE - c->z.avail_out));
    return 1;
}

static int start_png(struct conv *c, int dpi) {
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    unsigned char b[13];

    put_long(b, (unsigned long)c->width);
    put_long(b + 4, (unsigned long)c->height);
    b[8] = 8;
    b[9] = c->grey ? 0 : 2;
    b[10] = b[11] = b[12] = 0;
    if (!write_all(c, sig, 8) || !put_chunk(c, "IHDR", b, 13)) return 0;
    if (c->density > 1) dpi = c->density;
    if (dpi > 0) {
        unsigned long per_metre = ((unsigned long)dpi * 10000UL + 127) / 254;
        put_long(b, per_metre);
        put_long(b + 4, per_metre);
        b[8] = 1;
        if (!put_chunk(c, "pHYs", b, 9)) return 0;
    }
    /* Fast and small in memory (about 80 KB) rather than the tightest. */
    if (deflateInit2(&c->z, 1, Z_DEFLATED, 13, 6, Z_DEFAULT_STRATEGY) != Z_OK) {
        c->error = "not enough memory";
        return 0;
    }
    c->z_open = 1;
    c->z.next_out = c->out;
    c->z.avail_out = OUT_SIZE;
    return 1;
}

static void colour_tables(struct conv *c) {
    int i;
    for (i = 0; i < 256; i++) {
        long x = i - 128;
        c->cr_r[i] = (short)((91881L * x + 32768) >> 16);
        c->cb_b[i] = (short)((116130L * x + 32768) >> 16);
        c->cr_g[i] = -46802L * x;
        c->cb_g[i] = -22554L * x + 32768;
    }
}

/* Pixels x0..x1 of band row y: replaces them in line and leaves the
   difference from the row above (PNG's Up filter) in row. */
static void make_span(struct conv *c, int y, int x0, int x1) {
    const unsigned char *s[3];
    int step[3], i, x;

    for (i = 0; i < c->ncomp; i++) {
        struct component *p = &c->comp[i];
        step[i] = c->hmax / p->h;
        /* x0 starts an MCU, so it divides exactly. */
        s[i] = p->band + (long)(y * p->v / c->vmax) * p->stride + x0 / step[i];
    }
    if (c->ncomp == 1 || (c->grey && c->adobe_transform != 0)) {
        unsigned char *line = c->line + x0, *o = c->row + 1 + x0;
        const unsigned char *a = s[0];
        int n = step[0];
        for (x = x0; x < x1; x++) {
            unsigned char v = *a;
            *o++ = (unsigned char)(v - *line);
            *line++ = v;
            if (!--n) { n = step[0]; a++; }
        }
        return;
    }
    {
        int channels = c->grey ? 1 : 3;
        unsigned char *line = c->line + (long)x0 * channels;
        unsigned char *o = c->row + 1 + (long)x0 * channels;
        const unsigned char *a = s[0], *b = s[1], *d = s[2];
        int n0 = step[0], n1 = step[1], n2 = step[2], fresh = 1;
        int ro = 0, go = 0, bo = 0;
        for (x = x0; x < x1; x++) {
            int r, g, bl;
            if (c->adobe_transform == 0) {
                r = *a; g = *b; bl = *d;
            } else {
                if (fresh) {
                    ro = c->cr_r[*d];
                    go = (int)((c->cb_g[*b] + c->cr_g[*d]) >> 16);
                    bo = c->cb_b[*b];
                }
                r = *a + ro; g = *a + go; bl = *a + bo;
                if ((unsigned)r > 255) r = r < 0 ? 0 : 255;
                if ((unsigned)g > 255) g = g < 0 ? 0 : 255;
                if ((unsigned)bl > 255) bl = bl < 0 ? 0 : 255;
            }
            if (c->grey) {
                r = (int)((r * 77L + g * 150L + bl * 29L + 128) >> 8);
                *o++ = (unsigned char)(r - *line); *line++ = (unsigned char)r;
            } else {
                *o++ = (unsigned char)(r - *line); *line++ = (unsigned char)r;
                *o++ = (unsigned char)(g - *line); *line++ = (unsigned char)g;
                *o++ = (unsigned char)(bl - *line); *line++ = (unsigned char)bl;
            }
            fresh = 0;
            if (!--n0) { n0 = step[0]; a++; }
            if (!--n1) { n1 = step[1]; b++; fresh = 1; }
            if (!--n2) { n2 = step[2]; d++; fresh = 1; }
        }
    }
}

/* A plain MCU (most of a scanned page is blank paper) only needs working
   out on its first row: the rows below it are the same. */
static int put_row(struct conv *c, int y, int mcus_x, int channels) {
    int mcu_w = c->hmax * 8, mx = 0;

    c->row[0] = 2; /* Up */
    while (mx < mcus_x) {
        int first = mx, plain = y > 0 && c->plain[mx], x0, x1;
        while (mx < mcus_x && (y > 0 && c->plain[mx]) == plain) mx++;
        x0 = first * mcu_w;
        x1 = mx * mcu_w;
        if (x1 > c->width) x1 = c->width;
        if (plain)
            memset(c->row + 1 + (long)x0 * channels, 0,
                   (size_t)(x1 - x0) * (size_t)channels);
        else
            make_span(c, y, x0, x1);
    }
    return squeeze(c, c->row, c->width * channels + 1, Z_NO_FLUSH);
}

/* ---- The whole job ----------------------------------------------- */

static int convert(struct conv *c, int dpi) {
    int mcu_w, mcu_h, mcus_x, mcus_y, mx, my, i, y, channels;
    int left, next = 0, shown = -1;

    if (!read_headers(c)) return 0;
    if (c->ncomp == 1) c->grey = 1;
    mcu_w = c->hmax * 8;
    mcu_h = c->vmax * 8;
    mcus_x = (c->width + mcu_w - 1) / mcu_w;
    mcus_y = (c->height + mcu_h - 1) / mcu_h;
    channels = c->grey ? 1 : 3;

    c->error = "not enough memory";
    for (i = 0; i < c->ncomp; i++) {
        struct component *p = &c->comp[i];
        p->stride = mcus_x * p->h * 8;
        p->band = malloc((size_t)p->stride * (size_t)p->v * 8);
        if (!p->band) return 0;
    }
    c->row = malloc((size_t)c->width * (size_t)channels + 1);
    c->line = calloc((size_t)c->width, (size_t)channels);
    c->plain = malloc((size_t)mcus_x);
    if (!c->row || !c->line || !c->plain) return 0;
    c->error = NULL;
    colour_tables(c);
    if (!start_png(c, dpi)) return 0;

    left = c->restart;
    for (my = 0; my < mcus_y; my++) {
        int percent;
        for (mx = 0; mx < mcus_x; mx++) {
            if (c->restart && !left) {
                if (!next_restart(c, next)) return 0;
                next = (next + 1) & 7;
                left = c->restart;
            }
            c->plain[mx] = 1;
            for (i = 0; i < c->ncomp; i++) {
                struct component *p = &c->comp[i];
                int bx, by;
                for (by = 0; by < p->v; by++)
                    for (bx = 0; bx < p->h; bx++) {
                        unsigned char *top = p->band + (mx * p->h + bx) * 8;
                        unsigned char *b = top + (long)by * 8 * p->stride;
                        if (!decode_block(c, p, b, &c->plain[mx])) return 0;
                        /* One shade above another is not plain. */
                        if (*b != *top) c->plain[mx] = 0;
                    }
            }
            /* A made-up bit was used: the picture stopped early. */
            if (c->padded * 8 > c->nbits) return 0;
            left--;
        }
        for (y = 0; y < mcu_h && my * mcu_h + y < c->height; y++) {
            if (!put_row(c, y, mcus_x, channels)) return 0;
        }
        percent = (int)((my + 1) * 100L / mcus_y);
        if (c->io->progress && percent != shown) {
            shown = percent;
            c->io->progress(c->io->ctx, percent);
        }
    }
    return squeeze(c, NULL, 0, Z_FINISH) && put_chunk(c, "IEND", NULL, 0);
}

const char *ms_jpeg_to_png(const struct ms_convert_io *io, int dpi, int grey) {
    struct conv *c = calloc(1, sizeof(*c));
    const char *error = NULL;
    int i;

    if (!c) return "not enough memory";
    c->io = io;
    c->grey = grey;
    c->adobe_transform = -1;
    if (!convert(c, dpi)) error = c->error ? c->error : "the JPEG is damaged or cut short";
    if (c->z_open) deflateEnd(&c->z);
    for (i = 0; i < 3; i++) free(c->comp[i].band);
    free(c->row);
    free(c->line);
    free(c->plain);
    free(c);
    return error;
}

int ms_sniff_format(const unsigned char *head, int len) {
    if (len >= 3 && head[0] == 0xFF && head[1] == 0xD8 && head[2] == 0xFF) return 'J';
    if (len >= 4 && head[0] == 0x89 && !memcmp(head + 1, "PNG", 3)) return 'P';
    if (len >= 4 && !memcmp(head, "%PDF", 4)) return 'D';
    return 0;
}
