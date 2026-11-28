/* SPDX-License-Identifier: MPL-2.0 */
/*
 * unifont*.bin: GNU Unifont converted for direct loading (plan.md §9.2).
 *
 * Written by tools/fontgen/fontgen.py from Unifont .hex files, read by
 * widgets/font/prime_unifont.c. All integers are little-endian; all
 * offsets are relative to the start of the file.
 *
 *   header      (64 bytes)
 *   ranges      range_count * 16 bytes, sorted by `first`, non-overlapping
 *   bitmaps     1bpp glyph rows, MSB = leftmost pixel, (width / 8) bytes
 *               per row, `height` rows per glyph
 *   info        UTF-8 text (source, version, license), NUL-terminated
 *
 * A range covers `count` consecutive code points that share width and
 * x_offset; glyph i of the range starts at bitmap_offset + range.bitmap +
 * i * (width / 8) * height.
 */
#ifndef PRIME_UNIFONT_FORMAT_H
#define PRIME_UNIFONT_FORMAT_H

#include <stdint.h>

#define PRIME_UFNT_MAGIC "PRIMEFNT"
#define PRIME_UFNT_MAGIC_LEN 8
#define PRIME_UFNT_VERSION 1
#define PRIME_UFNT_HEADER_SIZE 64
#define PRIME_UFNT_RANGE_SIZE 16

/* prime_ufnt_range_t.flags */
#define PRIME_UFNT_RANGE_COMBINING 0x0001u /* zero advance, drawn at x_offset */

typedef struct prime_ufnt_header {
    char magic[PRIME_UFNT_MAGIC_LEN]; /* "PRIMEFNT" */
    uint16_t version;                 /* PRIME_UFNT_VERSION */
    uint16_t header_size;             /* PRIME_UFNT_HEADER_SIZE */
    uint16_t height;                  /* glyph height in pixels (16) */
    uint16_t descent;                 /* rows below the baseline (2) */
    uint32_t flags;                   /* reserved, 0 */
    uint32_t range_count;
    uint32_t range_offset;
    uint32_t glyph_count;
    uint32_t bitmap_offset;
    uint32_t bitmap_size;
    uint32_t info_offset;
    uint32_t info_size;               /* including the NUL */
    uint32_t file_size;
    uint8_t reserved[12];
} prime_ufnt_header_t;

typedef struct prime_ufnt_range {
    uint32_t first;   /* first code point */
    uint16_t count;   /* consecutive code points */
    uint8_t width;    /* glyph width in pixels: 8, 16, 24 or 32 */
    int8_t x_offset;  /* horizontal drawing offset (combining marks) */
    uint32_t bitmap;  /* offset of the first glyph inside the bitmap area */
    uint32_t flags;   /* PRIME_UFNT_RANGE_* */
} prime_ufnt_range_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(prime_ufnt_header_t) == PRIME_UFNT_HEADER_SIZE, "header size");
_Static_assert(sizeof(prime_ufnt_range_t) == PRIME_UFNT_RANGE_SIZE, "range size");
#endif

#endif
