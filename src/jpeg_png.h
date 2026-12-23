/* Turns a baseline JPEG scan into a PNG, a band of rows at a time, so an
   A4 or A3 page never has to fit in memory. No Amiga headers: the host
   tests run the same code. */
#ifndef MINTSCAN_JPEG_PNG_H
#define MINTSCAN_JPEG_PNG_H

struct ms_convert_io {
    void *ctx;
    /* Bytes read, 0 at the end of the file, negative on an error. */
    int (*read)(void *ctx, unsigned char *buf, int len);
    /* 1 when every byte was written, otherwise 0. */
    int (*write)(void *ctx, const unsigned char *buf, int len);
    /* Called as rows are finished. May be NULL. */
    void (*progress)(void *ctx, int percent);
};

/* dpi goes into the PNG when the JPEG does not give its own. grey writes a
   greyscale PNG even when the scanner sent grey as a colour JPEG.
   Returns NULL on success, otherwise a short reason. */
const char *ms_jpeg_to_png(const struct ms_convert_io *io, int dpi, int grey);

/* What a file starts with: 'J' JPEG, 'P' PNG, 'D' PDF, 0 anything else. */
int ms_sniff_format(const unsigned char *head, int len);

#endif
