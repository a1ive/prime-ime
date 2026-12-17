/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_fontset.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime_ftfont.h"
#include "prime_platform.h"
#include "prime_unifont.h"

/* ------------------------------------------------------------- config --- */

void prime_font_config_init(prime_font_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->unifont, sizeof(cfg->unifont), "fonts/unifont.bin");
    cfg->region_auto = true;
    cfg->cache_kb = PRIME_FTFONT_CACHE_DEFAULT / 1024u;
}

static bool span_copy(prime_span_t v, char *out, size_t size)
{
    if (v.len >= size)
        return false;
    memcpy(out, v.ptr, v.len);
    out[v.len] = '\0';
    return true;
}

static bool span_uint(prime_span_t v, unsigned max, unsigned *out)
{
    unsigned n = 0;
    if (v.len == 0 || v.len > 9)
        return false;
    for (size_t i = 0; i < v.len; i++) {
        if (v.ptr[i] < '0' || v.ptr[i] > '9')
            return false;
        n = n * 10 + (unsigned)(v.ptr[i] - '0');
    }
    if (n > max)
        return false;
    *out = n;
    return true;
}

bool prime_font_config_set(prime_font_config_t *cfg, prime_span_t key, prime_span_t value)
{
    char buf[16];
    unsigned n;

    if (prime_span_eq(key, "file"))
        return value.len && span_copy(value, cfg->unifont, sizeof(cfg->unifont));
    if (prime_span_eq(key, "outline"))
        return span_copy(value, cfg->outline, sizeof(cfg->outline));
    if (prime_span_eq(key, "region")) {
        prime_font_region_t r;
        if (!span_copy(value, buf, sizeof(buf)))
            return false;
        if (!strcmp(buf, "auto") || !buf[0]) {
            cfg->region_auto = true;
            return true;
        }
        if (!prime_font_region_parse(buf, &r))
            return false;
        cfg->region_auto = false;
        cfg->region = r;
        return true;
    }
    if (prime_span_eq(key, "size")) {
        if (!span_uint(value, 256, &n) || (n && n < 8))
            return false;
        cfg->size = n;
        return true;
    }
    if (prime_span_eq(key, "cache")) {
        if (!span_uint(value, 65536, &n) || n < 64)
            return false;
        cfg->cache_kb = n;
        return true;
    }
    return false;
}

prime_font_region_t prime_font_config_region(const prime_font_config_t *cfg, const char *language,
                                             prime_font_region_t keep)
{
    prime_font_region_t r;
    if (!cfg->region_auto)
        return cfg->region;
    if (language && prime_font_region_for_language(language, &r))
        return r;
    return keep;
}

/* ------------------------------------------------------------ the set --- */

#define MAX_OWNED 8

struct prime_fontset {
    const lv_font_t *role[PRIME_FONT_ROLES];
    prime_font_region_t region;
    bool outline;      /* outline font in use */
    bool want_outline; /* configured (Unifont not chosen) */
    void *uf_data;
    size_t uf_size;
    char uf_file[sizeof(((prime_font_config_t *)0)->unifont) + 4];
    struct {
        lv_font_t *font;
        unsigned scale;
        bool bold;
    } uf[MAX_OWNED];
    unsigned n_uf;
    lv_font_t *ft[MAX_OWNED];
    unsigned n_ft;
    prime_ftlib_t *lib;
    char desc[128];
    uint32_t load_ms;
};

static const lv_font_t *montserrat(unsigned scale)
{
    return scale >= 2 ? &lv_font_montserrat_32 : &lv_font_montserrat_16;
}

/* Unifont at scale (shared between roles); Montserrat without Unifont. */
static const lv_font_t *unifont(prime_fontset_t *s, unsigned scale, bool bold)
{
    if (scale > 8)
        scale = 8;
    if (!s->uf_data)
        return montserrat(scale);
    for (unsigned i = 0; i < s->n_uf; i++) {
        if (s->uf[i].scale == scale && s->uf[i].bold == bold)
            return s->uf[i].font;
    }
    if (s->n_uf == MAX_OWNED)
        return montserrat(scale);
    lv_font_t *f = prime_unifont_create_ex(s->uf_data, s->uf_size, scale,
                                           bold ? PRIME_UNIFONT_BOLD : 0, montserrat(scale));
    if (!f)
        return montserrat(scale);
    s->uf[s->n_uf].font = f;
    s->uf[s->n_uf].scale = scale;
    s->uf[s->n_uf].bold = bold;
    s->n_uf++;
    return f;
}

/* "fonts/unifont.bin" -> "fonts/unifont_jp.bin". */
static bool jp_variant(const char *file, char *out, size_t size)
{
    const char *dot = strrchr(file, '.');
    const char *slash = strrchr(file, '/');
    if (strstr(file, "_jp") || !dot || (slash && dot < slash))
        return false;
    int n = snprintf(out, size, "%.*s_jp%s", (int)(dot - file), file, dot);
    return n > 0 && (size_t)n < size;
}

static bool load_unifont(prime_fontset_t *s, const prime_font_config_t *cfg)
{
    char jp[sizeof(cfg->unifont) + 4];
    const char *files[2];
    int n = 0;

    if (s->region == PRIME_FONT_REGION_JP && jp_variant(cfg->unifont, jp, sizeof(jp)))
        files[n++] = jp;
    files[n++] = cfg->unifont;
    for (int i = 0; i < n; i++) {
        void *data;
        size_t size;
        prime_unifont_data_t check;
        prime_status_t st = prime_platform_read_asset(files[i], &data, &size);
        if (st != PRIME_OK) {
            if (i == n - 1 || st != PRIME_E_NOT_FOUND)
                prime_platform_log("%s: cannot read", files[i]);
            continue;
        }
        if (prime_unifont_open(&check, data, size) != PRIME_OK) {
            prime_platform_log("%s: invalid font file", files[i]);
            prime_platform_free_file(data);
            continue;
        }
        s->uf_data = data;
        s->uf_size = size;
        snprintf(s->uf_file, sizeof(s->uf_file), "%s", files[i]);
        return true;
    }
    return false;
}

/* ------------------------------------------------------ outline font --- */

static bool src_read(void *user, uint64_t offset, void *buf, size_t len)
{
    return prime_platform_file_read(user, offset, buf, len) == PRIME_OK;
}

static void src_close(void *user)
{
    prime_platform_file_close(user);
}

static prime_ftlib_t *open_outline(const prime_font_config_t *cfg, prime_font_face_info_t **faces,
                                   uint32_t *count)
{
    prime_platform_file_t *file;
    uint64_t size;
    prime_status_t st = prime_platform_file_open(cfg->outline, &file, &size);
    if (st != PRIME_OK) {
        prime_platform_log("%s: cannot open (%d)", cfg->outline, (int)st);
        return NULL;
    }
    prime_font_source_t src = { file, size, src_read, src_close };
    prime_fontfile_t *ff;
    if (prime_fontfile_open(&src, PRIME_FONTFILE_CACHE_DEFAULT, &ff) != PRIME_OK)
        return NULL;

    *faces = malloc(PRIME_FONT_MAX_FACES * sizeof(**faces));
    st = *faces ? prime_fontfile_faces(ff, *faces, PRIME_FONT_MAX_FACES, count) : PRIME_E_NOMEM;
    if (st != PRIME_OK) {
        prime_platform_log("%s: not an OpenType font (%d)", cfg->outline, (int)st);
        free(*faces);
        *faces = NULL;
        prime_fontfile_close(ff);
        return NULL;
    }
    prime_ftlib_t *lib;
    if (prime_ftlib_create(ff, &lib) != PRIME_OK) {
        free(*faces);
        *faces = NULL;
        return NULL;
    }
    return lib;
}

static lv_font_t *outline_font(prime_fontset_t *s, const prime_font_config_t *cfg,
                               const prime_font_face_info_t *faces, uint32_t count, bool mono,
                               bool bold, uint32_t px, unsigned scale)
{
    if (s->n_ft == MAX_OWNED)
        return NULL;
    uint32_t index = prime_font_select_face(faces, count, s->region, mono, bold, NULL);
    const prime_font_face_info_t *info = NULL;
    for (uint32_t i = 0; i < count; i++) {
        if (faces[i].index == index)
            info = &faces[i];
    }
    /* No bold face (e.g. a single-face TTF): embolden the outlines. */
    unsigned flags = bold && info && strcmp(info->style, "Bold") != 0 ? PRIME_FTFONT_BOLD : 0;
    lv_font_t *f = prime_ftfont_create(s->lib, index, px, flags, (size_t)cfg->cache_kb * 1024u,
                                       unifont(s, scale, false));
    if (f)
        s->ft[s->n_ft++] = f;
    return f;
}

prime_fontset_t *prime_fontset_create(const prime_font_config_t *cfg, unsigned scale,
                                      prime_font_region_t region, unsigned roles)
{
    uint32_t t0 = prime_platform_ticks_ms();
    prime_fontset_t *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    if (scale < 1)
        scale = 1;
    if (scale > 4)
        scale = 4;
    s->region = (unsigned)region < PRIME_FONT_REGION_COUNT ? region : PRIME_FONT_REGION_SC;
    roles |= PRIME_FONT_ROLE_BIT(PRIME_FONT_UI);
    s->want_outline = cfg->outline[0] != '\0';
    load_unifont(s, cfg);

    /* Unifont (or Montserrat) for every role first. */
    unsigned big = scale * 2;
    s->role[PRIME_FONT_UI] = unifont(s, scale, false);
    s->role[PRIME_FONT_TEXT] = s->role[PRIME_FONT_UI];
    s->role[PRIME_FONT_BOLD] = (roles & PRIME_FONT_ROLE_BIT(PRIME_FONT_BOLD)) ? unifont(s, scale, true)
                                                                              : s->role[PRIME_FONT_UI];
    s->role[PRIME_FONT_H1] = (roles & PRIME_FONT_ROLE_BIT(PRIME_FONT_H1)) ? unifont(s, big, true)
                                                                          : s->role[PRIME_FONT_UI];
    s->role[PRIME_FONT_H2] = (roles & PRIME_FONT_ROLE_BIT(PRIME_FONT_H2)) ? unifont(s, big, false)
                                                                          : s->role[PRIME_FONT_UI];
    s->role[PRIME_FONT_LARGE] = (roles & PRIME_FONT_ROLE_BIT(PRIME_FONT_LARGE)) ? unifont(s, big, false)
                                                                                : s->role[PRIME_FONT_UI];
    if (s->uf_data)
        snprintf(s->desc, sizeof(s->desc), "%s %ux", s->uf_file, scale);
    else
        snprintf(s->desc, sizeof(s->desc), "Montserrat (no Unifont)");

    /* Then the outline font where it can be opened. */
    prime_font_face_info_t *faces = NULL;
    uint32_t count = 0;
    if (cfg->outline[0] && (s->lib = open_outline(cfg, &faces, &count)) != NULL) {
        uint32_t px = cfg->size ? cfg->size : 16u * scale;
        static const struct {
            prime_font_role_t role;
            bool mono, bold;
            unsigned num, den; /* size: px * num / den */
        } spec[] = {
            { PRIME_FONT_UI, true, false, 1, 1 },    { PRIME_FONT_TEXT, false, false, 1, 1 },
            { PRIME_FONT_BOLD, false, true, 1, 1 },  { PRIME_FONT_H1, false, true, 2, 1 },
            { PRIME_FONT_H2, false, true, 3, 2 },    { PRIME_FONT_LARGE, true, false, 2, 1 },
        };
        for (size_t i = 0; i < sizeof(spec) / sizeof(spec[0]); i++) {
            if (!(roles & PRIME_FONT_ROLE_BIT(spec[i].role)))
                continue;
            uint32_t rpx = px * spec[i].num / spec[i].den;
            unsigned uscale = (rpx + 8) / 16 ? (rpx + 8) / 16 : 1;
            lv_font_t *f = outline_font(s, cfg, faces, count, spec[i].mono, spec[i].bold, rpx, uscale);
            if (f)
                s->role[spec[i].role] = f;
        }
        for (int r = 0; r < PRIME_FONT_ROLES; r++) {
            if (!(roles & PRIME_FONT_ROLE_BIT(r)))
                s->role[r] = s->role[PRIME_FONT_UI];
        }
        if (s->n_ft) {
            char name[96];
            s->outline = true;
            prime_ftfont_describe(s->ft[0], name, sizeof(name));
            if (s->role[PRIME_FONT_UI] == s->ft[0])
                snprintf(s->desc, sizeof(s->desc), "%s %upx", name, (unsigned)px);
            else
                snprintf(s->desc, sizeof(s->desc), "%s (UI uses fallback)", name);
        } else {
            prime_platform_log("%s: no usable face", cfg->outline);
            prime_ftlib_destroy(s->lib);
            s->lib = NULL;
        }
    }
    free(faces);
    s->load_ms = prime_platform_ticks_ms() - t0;
    prime_platform_log("font: %s, region %s (%u ms)", s->desc, prime_font_region_name(s->region),
                       (unsigned)s->load_ms);
    return s;
}

void prime_fontset_destroy(prime_fontset_t *s)
{
    if (!s)
        return;
    for (unsigned i = 0; i < s->n_ft; i++)
        prime_ftfont_destroy(s->ft[i]);
    prime_ftlib_destroy(s->lib);
    for (unsigned i = 0; i < s->n_uf; i++)
        prime_unifont_destroy(s->uf[i].font);
    if (s->uf_data)
        prime_platform_free_file(s->uf_data);
    free(s);
}

const lv_font_t *prime_fontset_get(const prime_fontset_t *s, prime_font_role_t role)
{
    return (unsigned)role < PRIME_FONT_ROLES ? s->role[role] : s->role[PRIME_FONT_UI];
}

prime_font_region_t prime_fontset_region(const prime_fontset_t *s)
{
    return s->region;
}

bool prime_fontset_outline(const prime_fontset_t *s)
{
    return s->outline;
}

const char *prime_fontset_describe(const prime_fontset_t *s)
{
    return s->desc;
}

uint32_t prime_fontset_load_ms(const prime_fontset_t *s)
{
    return s->load_ms;
}

/* ------------------------------------------------------------ choices --- */

int prime_font_choice_next(const prime_font_config_t *cfg, int choice)
{
    int last = cfg->outline[0] ? PRIME_FONT_CHOICE_UNIFONT : PRIME_FONT_CHOICE_UNIFONT - 1;
    return choice >= last ? PRIME_FONT_CHOICE_AUTO : choice + 1;
}

static prime_font_region_t choice_region(const prime_font_config_t *cfg, int choice,
                                         const char *language, prime_font_region_t keep)
{
    if (choice >= 0 && choice < (int)PRIME_FONT_REGION_COUNT)
        return (prime_font_region_t)choice;
    return prime_font_config_region(cfg, language, keep);
}

prime_fontset_t *prime_fontset_create_choice(const prime_font_config_t *cfg, unsigned scale,
                                             int choice, const char *language, unsigned roles)
{
    prime_font_config_t c = *cfg;
    if (choice == PRIME_FONT_CHOICE_UNIFONT)
        c.outline[0] = '\0';
    return prime_fontset_create(&c, scale, choice_region(cfg, choice, language, PRIME_FONT_REGION_SC),
                                roles);
}

bool prime_fontset_is_choice(const prime_fontset_t *set, const prime_font_config_t *cfg,
                             int choice, const char *language)
{
    bool outline = cfg->outline[0] && choice != PRIME_FONT_CHOICE_UNIFONT;
    return set->want_outline == outline &&
           set->region == choice_region(cfg, choice, language, set->region);
}
