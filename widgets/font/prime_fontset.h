/* SPDX-License-Identifier: MPL-2.0 */
/*
 * The fonts of an application, from prime.ini [font] (plan.md §9.2):
 *
 *   [font]
 *   file    = fonts/unifont.bin      ; Unifont: fallback, or the only font
 *   outline = fonts/NotoSansCJK.ttc  ; FreeType font; empty = Unifont only
 *   region  = auto                   ; auto, sc, tc, hk, jp, kr
 *   size    = 0                      ; pixels per em, 0 = 16 x display scale
 *   cache   = 1024                   ; KiB of rendered glyphs per font
 *
 * Each role gets the face of the region that fits it (Noto Sans Mono CJK
 * for the UI, Noto Sans CJK Regular / Bold for Markdown text). Glyphs the
 * outline font lacks come from Unifont, then from Montserrat (LV_SYMBOL_*).
 * Unifont-only sets use unifont_jp.bin for the JP region when it exists.
 */
#ifndef PRIME_FONTSET_H
#define PRIME_FONTSET_H

#include "lvgl.h"
#include "prime.h"
#include "prime_fontfile.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum prime_font_role {
    PRIME_FONT_UI = 0, /* monospace: UI, editor, candidates, Markdown code */
    PRIME_FONT_TEXT,   /* proportional: Markdown body */
    PRIME_FONT_BOLD,   /* proportional bold */
    PRIME_FONT_H1,     /* bold, twice the size */
    PRIME_FONT_H2,     /* 1.5x (Unifont: 2x) */
    PRIME_FONT_LARGE,  /* monospace, twice the size */
    PRIME_FONT_ROLES
} prime_font_role_t;

#define PRIME_FONT_ROLE_BIT(r) (1u << (r))
#define PRIME_FONT_ROLES_ALL ((1u << PRIME_FONT_ROLES) - 1u)

typedef struct prime_font_config {
    char unifont[256];
    char outline[256];
    bool region_auto;
    prime_font_region_t region; /* when !region_auto */
    unsigned size;
    unsigned cache_kb;
} prime_font_config_t;

/* Defaults: Unifont only, region auto. */
void prime_font_config_init(prime_font_config_t *cfg);
/* Apply one key of the [font] section; false if the key is unknown or the
 * value invalid (the setting is then unchanged). */
bool prime_font_config_set(prime_font_config_t *cfg, prime_span_t key, prime_span_t value);

/*
 * The region to use: the configured one, or for "auto" the region of the
 * input method's language (prime_method_info_t.language, may be NULL),
 * else keep.
 */
prime_font_region_t prime_font_config_region(const prime_font_config_t *cfg, const char *language,
                                             prime_font_region_t keep);

typedef struct prime_fontset prime_fontset_t;

/*
 * Create the fonts of the roles in `roles` (PRIME_FONT_ROLE_BIT) for a
 * display scale (>= 1). Files that cannot be used are logged and replaced
 * (outline -> Unifont -> Montserrat), so this only fails (NULL) when memory
 * runs out. Roles not asked for return the UI font.
 */
prime_fontset_t *prime_fontset_create(const prime_font_config_t *cfg, unsigned scale,
                                      prime_font_region_t region, unsigned roles);
void prime_fontset_destroy(prime_fontset_t *set);

const lv_font_t *prime_fontset_get(const prime_fontset_t *set, prime_font_role_t role);
prime_font_region_t prime_fontset_region(const prime_fontset_t *set);
/* The outline font is in use (else Unifont). */
bool prime_fontset_outline(const prime_fontset_t *set);
/* "Noto Sans Mono CJK HK 16px" / "fonts/unifont_jp.bin 2x". */
const char *prime_fontset_describe(const prime_fontset_t *set);
/* Time prime_fontset_create() took. */
uint32_t prime_fontset_load_ms(const prime_fontset_t *set);

/*
 * The choices F5 (Notepad) and F2 (Keyboard Inspector) cycle through:
 * auto (prime_font_config_region()), each region, and Unifont only (when an
 * outline font is configured).
 */
#define PRIME_FONT_CHOICE_AUTO (-1)
#define PRIME_FONT_CHOICE_UNIFONT ((int)PRIME_FONT_REGION_COUNT)
int prime_font_choice_next(const prime_font_config_t *cfg, int choice);

/* prime_fontset_create() for a choice; language as in prime_font_config_region(). */
prime_fontset_t *prime_fontset_create_choice(const prime_font_config_t *cfg, unsigned scale,
                                             int choice, const char *language, unsigned roles);
/* Would prime_fontset_create_choice() make the same set (same region and
 * outline use)? Applications call it when the input method changes. */
bool prime_fontset_is_choice(const prime_fontset_t *set, const prime_font_config_t *cfg,
                             int choice, const char *language);

#ifdef __cplusplus
}
#endif

#endif
