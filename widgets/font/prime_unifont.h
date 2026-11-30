/* SPDX-License-Identifier: MPL-2.0 */
/*
 * LVGL font backed by a unifont*.bin file (see prime_unifont_format.h).
 *
 * The font keeps a pointer to the caller's data; it must stay valid until
 * prime_unifont_destroy(). Glyphs are scaled by an integer factor
 * (1 = 16 px, 2 = 32 px, ...) when rendered.
 */
#ifndef PRIME_UNIFONT_H
#define PRIME_UNIFONT_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "prime_types.h"
#include "prime_unifont_format.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Read-only view of a validated unifont*.bin (no LVGL dependency). */
typedef struct prime_unifont_data {
    const uint8_t *base;
    size_t size;
    const prime_ufnt_header_t *hdr;
    const prime_ufnt_range_t *ranges;
    const uint8_t *bitmaps;
    const char *info;
} prime_unifont_data_t;

typedef struct prime_unifont_glyph {
    uint8_t width;     /* bitmap width in pixels */
    int8_t x_offset;
    bool combining;    /* zero advance */
    const uint8_t *bitmap; /* height rows of width/8 bytes */
} prime_unifont_glyph_t;

/* Check magic, version and every offset/size. */
prime_status_t prime_unifont_open(prime_unifont_data_t *out, const void *data, size_t size);

/* Look up a code point. Returns false if the font has no glyph for it. */
bool prime_unifont_find(const prime_unifont_data_t *f, uint32_t cp, prime_unifont_glyph_t *g);

#ifdef PRIME_UNIFONT_LVGL
#include "lvgl.h"

/*
 * Create an LVGL font. scale is 1..8. Returns NULL if the data is invalid
 * or memory runs out. fallback (may be NULL) is used for missing glyphs,
 * e.g. a Montserrat font for LV_SYMBOL_* icons.
 */
lv_font_t *prime_unifont_create(const void *data, size_t size, unsigned scale,
                                const lv_font_t *fallback);

/*
 * Style flags of prime_unifont_create_ex(). Unifont has a single weight:
 * BOLD draws each glyph twice, the second time one font pixel to the right,
 * and widens the advance by that pixel (plan.md §8.2).
 */
#define PRIME_UNIFONT_BOLD 0x1u
lv_font_t *prime_unifont_create_ex(const void *data, size_t size, unsigned scale, unsigned flags,
                                   const lv_font_t *fallback);
void prime_unifont_destroy(lv_font_t *font);

/* Information text stored in the file (source, version, license). */
const char *prime_unifont_info(const lv_font_t *font);
#endif

#ifdef __cplusplus
}
#endif

#endif
