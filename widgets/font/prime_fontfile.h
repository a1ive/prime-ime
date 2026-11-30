/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Outline font files read on demand (plan.md §9.2): a block cache over a
 * random-access source, the face list of an OpenType collection (TTC /
 * Super OTC) from its 'name' tables, and the choice of a face for a region.
 *
 * No LVGL or FreeType dependency (prime_ftfont.h builds on it). Nothing in
 * the file is trusted: every offset is checked against the file size.
 */
#ifndef PRIME_FONTFILE_H
#define PRIME_FONTFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Random-access byte source, e.g. prime_platform_file_*. */
typedef struct prime_font_source {
    void *user;
    uint64_t size;
    /* Exactly len bytes at offset (offset + len <= size); false on errors. */
    bool (*read)(void *user, uint64_t offset, void *buf, size_t len);
    void (*close)(void *user); /* may be NULL */
} prime_font_source_t;

typedef struct prime_fontfile prime_fontfile_t;

/* Smallest and default cache sizes (bytes); the cache is cut into 4 KiB blocks. */
#define PRIME_FONTFILE_BLOCK 4096u
#define PRIME_FONTFILE_CACHE_DEFAULT (1024u * 1024u)

/*
 * Take over src (closed by prime_fontfile_close(), also when opening
 * fails). cache_bytes is rounded down to whole blocks, at least 4.
 */
prime_status_t prime_fontfile_open(const prime_font_source_t *src, size_t cache_bytes,
                                   prime_fontfile_t **out);
void prime_fontfile_close(prime_fontfile_t *f);

uint64_t prime_fontfile_size(const prime_fontfile_t *f);

/* Exactly len bytes at offset. PRIME_E_INVALID past the end, PRIME_E_IO
 * when the source fails. */
prime_status_t prime_fontfile_read(prime_fontfile_t *f, uint64_t offset, void *buf, size_t len);

/* Source reads so far (cache misses and large direct reads). */
uint64_t prime_fontfile_source_reads(const prime_fontfile_t *f);

/* ---------------------------------------------------------- face list --- */

#define PRIME_FONT_MAX_FACES 256u

typedef struct prime_font_face_info {
    uint32_t index;   /* face index in the file (FreeType face_index) */
    char family[64];  /* typographic family (name ID 16, else 1), UTF-8 */
    char style[32];   /* typographic subfamily (name ID 17, else 2) */
} prime_font_face_info_t;

/*
 * List the faces of an OpenType font or collection. Faces without a usable
 * 'name' table get empty names. Returns PRIME_E_FORMAT if the file is not a
 * font, PRIME_E_BUFFER_TOO_SMALL (with *count = faces in the file) if cap
 * is too small.
 */
prime_status_t prime_fontfile_faces(prime_fontfile_t *f, prime_font_face_info_t *faces,
                                    uint32_t cap, uint32_t *count);

/* ------------------------------------------------------------ regions --- */

/* Regional glyph shapes: the Noto Sans CJK family suffixes. */
typedef enum prime_font_region {
    PRIME_FONT_REGION_SC = 0, /* Simplified Chinese (mainland) */
    PRIME_FONT_REGION_TC,     /* Traditional Chinese (Taiwan) */
    PRIME_FONT_REGION_HK,     /* Traditional Chinese (Hong Kong) */
    PRIME_FONT_REGION_JP,
    PRIME_FONT_REGION_KR,
    PRIME_FONT_REGION_COUNT
} prime_font_region_t;

/* "SC", "TC", ... */
const char *prime_font_region_name(prime_font_region_t r);
/* "sc" / "SC" ... -> region; false if unknown (e.g. "auto"). */
bool prime_font_region_parse(const char *s, prime_font_region_t *r);
/*
 * Region of an input method language ("zh_CN", "yue_HK", "ja_JP"...;
 * prime_method_info_t.language); false if it is not a CJK language.
 */
bool prime_font_region_for_language(const char *lang, prime_font_region_t *r);

/*
 * Pick the face for a region: the family's last word is the region code
 * ("Noto Sans CJK HK"), "Mono" is one of its words when mono is asked for,
 * and the style is "Bold" or "Regular". When no face matches everything,
 * the region counts most, then mono, then the style; ties go to the lower
 * index. Returns the face index in the file (faces[i].index), 0 when n == 0.
 * *exact (may be NULL) tells whether all three matched.
 */
uint32_t prime_font_select_face(const prime_font_face_info_t *faces, uint32_t n,
                                prime_font_region_t region, bool mono, bool bold, bool *exact);

#ifdef __cplusplus
}
#endif

#endif
