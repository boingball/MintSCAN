#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <zlib.h>
#include "jpeg_png.h"

/* 20 x 18, 300 DPI, 4:2:0 with restart markers: a red 16 x 16 square on
   white. */
static const unsigned char scan_jpg[] = {
    255, 216, 255, 224, 0, 16, 74, 70, 73, 70, 0, 1, 1, 1, 1, 44,
    1, 44, 0, 0, 255, 219, 0, 67, 0, 3, 2, 2, 3, 2, 2, 3,
    3, 3, 3, 4, 3, 3, 4, 5, 8, 5, 5, 4, 4, 5, 10, 7,
    7, 6, 8, 12, 10, 12, 12, 11, 10, 11, 11, 13, 14, 18, 16, 13,
    14, 17, 14, 11, 11, 16, 22, 16, 17, 19, 20, 21, 21, 21, 12, 15,
    23, 24, 22, 20, 24, 18, 20, 21, 20, 255, 219, 0, 67, 1, 3, 4,
    4, 5, 4, 5, 9, 5, 5, 9, 20, 13, 11, 13, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20,
    20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 255, 192,
    0, 17, 8, 0, 18, 0, 20, 3, 1, 34, 0, 2, 17, 1, 3, 17,
    1, 255, 196, 0, 22, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 9, 7, 255, 196, 0, 20, 16, 1, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255,
    196, 0, 22, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 7, 8, 255, 196, 0, 20, 17, 1, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 221, 0,
    4, 0, 1, 255, 218, 0, 12, 3, 1, 0, 2, 17, 3, 17, 0, 63,
    0, 197, 0, 77, 219, 85, 255, 208, 170, 96, 3, 255, 209, 170, 96, 3,
    255, 210, 170, 96, 3, 255, 217,
};

struct mem {
    const unsigned char *in;
    int in_len, in_pos, step;
    unsigned char out[4096];
    int out_len, out_max;
};

static int mem_read(void *ctx, unsigned char *buf, int len)
{
    struct mem *m = ctx;
    int n = m->in_len - m->in_pos;
    if (n > len) n = len;
    if (n > m->step) n = m->step;
    memcpy(buf, m->in + m->in_pos, (size_t)n);
    m->in_pos += n;
    return n;
}

static int mem_write(void *ctx, const unsigned char *buf, int len)
{
    struct mem *m = ctx;
    if (m->out_len + len > m->out_max) return 0;
    memcpy(m->out + m->out_len, buf, (size_t)len);
    m->out_len += len;
    return 1;
}

static const char *run(struct mem *m, int len, int step, int max, int grey)
{
    struct ms_convert_io io;
    io.ctx = m;
    io.read = mem_read;
    io.write = mem_write;
    io.progress = NULL;
    m->in = scan_jpg;
    m->in_len = len;
    m->in_pos = 0;
    m->step = step;
    m->out_len = 0;
    m->out_max = max;
    return ms_jpeg_to_png(&io, 72, grey);
}

static unsigned long be32(const unsigned char *p)
{
    return ((unsigned long)p[0] << 24) | ((unsigned long)p[1] << 16) |
           ((unsigned long)p[2] << 8) | p[3];
}

static int near(int a, int b) { return a - b < 8 && b - a < 8; }

/* Checks every chunk and undoes the Up filter. */
static void check_png(const struct mem *m, int channels)
{
    static unsigned char idat[4096], rows[18 * 61];
    uLongf rows_len = sizeof(rows);
    int pos = 8, n = 0, x, y, stride = 20 * channels + 1, end = 0;

    assert(ms_sniff_format(m->out, m->out_len) == 'P');
    while (!end) {
        unsigned long len = be32(m->out + pos);
        const unsigned char *type = m->out + pos + 4, *data = type + 4;
        assert(be32(data + len) == crc32(0L, type, (uInt)len + 4));
        if (!memcmp(type, "IHDR", 4)) {
            assert(be32(data) == 20 && be32(data + 4) == 18);
            assert(data[8] == 8 && data[9] == (channels == 3 ? 2 : 0));
        }
        if (!memcmp(type, "pHYs", 4)) assert(be32(data) == 11811);
        if (!memcmp(type, "IDAT", 4)) { memcpy(idat + n, data, len); n += (int)len; }
        end = !memcmp(type, "IEND", 4);
        pos += (int)len + 12;
    }
    assert(pos == m->out_len);
    assert(uncompress(rows, &rows_len, idat, (uLong)n) == Z_OK);
    assert(rows_len == (uLongf)(18 * stride));
    for (y = 0; y < 18; y++) {
        assert(rows[y * stride] == 2);
        if (y) for (x = 1; x < stride; x++) rows[y * stride + x] += rows[(y - 1) * stride + x];
    }
    if (channels == 3) {
        const unsigned char *p = rows + 5 * stride + 1 + 5 * 3;
        assert(near(p[0], 200) && near(p[1], 40) && near(p[2], 40));
        p = rows + 17 * stride + 1 + 19 * 3;
        assert(near(p[0], 255) && near(p[1], 255) && near(p[2], 255));
    } else {
        assert(near(rows[5 * stride + 6], 88) && near(rows[17 * stride + 20], 255));
    }
}

int main(void)
{
    static struct mem m;
    int len;

    assert(run(&m, sizeof(scan_jpg), 4096, 4096, 0) == NULL);
    check_png(&m, 3);
    assert(run(&m, sizeof(scan_jpg), 1, 4096, 0) == NULL);
    check_png(&m, 3);
    assert(run(&m, sizeof(scan_jpg), 7, 4096, 1) == NULL);
    check_png(&m, 1);

    /* A scan cut short, or a full disk, must never look like a success. */
    for (len = 0; len < (int)sizeof(scan_jpg) - 2; len++)
        assert(run(&m, len, 4096, 4096, 0) != NULL);
    assert(strstr(run(&m, sizeof(scan_jpg), 4096, 60, 0), "disk full"));

    assert(ms_sniff_format(scan_jpg, sizeof(scan_jpg)) == 'J');
    assert(ms_sniff_format((const unsigned char *)"%PDF-1.4", 8) == 'D');
    assert(ms_sniff_format((const unsigned char *)"<html>", 6) == 0);
    assert(ms_sniff_format((const unsigned char *)"", 0) == 0);
    puts("jpeg_png tests passed");
    return 0;
}
