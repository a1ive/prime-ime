/* SPDX-License-Identifier: MPL-2.0 */
/*
 * LVGL fonts rendered by FreeType from an outline font file read on demand
 * (plan.md §9.2: Noto Sans CJK Super OTC, one face per region and weight).
 *
 * A prime_ftlib_t owns the file and the FreeType library; faces opened
 * from it are shared by the fonts that use them, each font having its own
 * pixel size and a cache of rendered glyphs. Missing glyphs go to the
 * font's fallback (Unifont, then Montserrat for LV_SYMBOL_* icons).
 */
#ifndef PRIME_FTFONT_H
#define PRIME_FTFONT_H

#include "lvgl.h"
#include "prime_fontfile.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_ftlib prime_ftlib_t;

/* Take over file (closed by prime_ftlib_destroy(), also on failure). */
prime_status_t prime_ftlib_create(prime_fontfile_t *file, prime_ftlib_t **out);
/* All fonts created from lib must be destroyed first. */
void prime_ftlib_destroy(prime_ftlib_t *lib);
prime_fontfile_t *prime_ftlib_file(prime_ftlib_t *lib);

/* Embolden the outlines (for files without a bold face). */
#define PRIME_FTFONT_BOLD 0x1u

#define PRIME_FTFONT_CACHE_DEFAULT (1024u * 1024u)

/*
 * Create a font from face face_index at px pixels per em (4..256).
 * cache_bytes bounds the rendered glyphs kept (0 = default). Returns NULL
 * if the face cannot be opened or memory runs out.
 */
lv_font_t *prime_ftfont_create(prime_ftlib_t *lib, uint32_t face_index, uint32_t px,
                               unsigned flags, size_t cache_bytes, const lv_font_t *fallback);
void prime_ftfont_destroy(lv_font_t *font);

/* "Noto Sans Mono CJK HK", "Noto Sans CJK HK Bold" (FreeType family and
 * style names; "Regular" is left out). */
void prime_ftfont_describe(const lv_font_t *font, char *buf, size_t size);

/* Glyph cache statistics (tests, logs). */
typedef struct prime_ftfont_stats {
    uint32_t glyphs;   /* glyphs in the cache */
    size_t bytes;      /* their size */
    uint32_t renders;  /* glyphs rendered so far */
} prime_ftfont_stats_t;
void prime_ftfont_stats(const lv_font_t *font, prime_ftfont_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif
