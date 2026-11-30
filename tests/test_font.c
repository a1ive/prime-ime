/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Outline fonts (plan.md §9.2): the block cache and face list of
 * prime_fontfile.c, FreeType fonts (prime_ftfont.c) and font sets
 * (prime_fontset.c). Runs on the SDL platform (for LVGL and the file API)
 * with --data <stage>; the Noto Sans CJK checks run when the stage has
 * fonts/NotoSansCJK.ttc.
 */
#include <stdlib.h>
#include <string.h>

#include "prime_fontset.h"
#include "prime_ftfont.h"
#include "prime_platform_lv.h"
#include "test.h"

int g_checks, g_failures;

static uint32_t g_rand = 12345;
static uint32_t rnd(void)
{
    g_rand = g_rand * 1103515245u + 12345u;
    return g_rand >> 8;
}

/* -------------------------------------------------------- memory source --- */

typedef struct {
    const uint8_t *data;
    size_t size;
    unsigned reads;
    bool fail;
    bool closed;
} mem_t;

static bool mem_read(void *user, uint64_t off, void *buf, size_t len)
{
    mem_t *m = user;
    m->reads++;
    if (m->fail || off > m->size || len > m->size - off)
        return false;
    memcpy(buf, m->data + off, len);
    return true;
}

static void mem_close(void *user)
{
    ((mem_t *)user)->closed = true;
}

static prime_fontfile_t *mem_open(mem_t *m, const void *data, size_t size, size_t cache)
{
    memset(m, 0, sizeof(*m));
    m->data = data;
    m->size = size;
    prime_font_source_t src = { m, size, mem_read, mem_close };
    prime_fontfile_t *f = NULL;
    CHECK(prime_fontfile_open(&src, cache, &f) == PRIME_OK);
    return f;
}

static void check_cache(void)
{
    size_t size = 300000;
    uint8_t *data = malloc(size), buf[20000];
    for (size_t i = 0; i < size; i++)
        data[i] = (uint8_t)rnd();

    mem_t m;
    prime_fontfile_t *f = mem_open(&m, data, size, 5 * PRIME_FONTFILE_BLOCK); /* rounds to 4 */
    CHECK(prime_fontfile_size(f) == size);
    bool same = true;
    for (int i = 0; i < 3000; i++) {
        size_t len = i % 10 == 0 ? rnd() % sizeof(buf) : rnd() % 300;
        uint64_t off = rnd() % (size - len + 1);
        if (prime_fontfile_read(f, off, buf, len) != PRIME_OK || memcmp(buf, data + off, len))
            same = false;
    }
    CHECK(same);
    /* Repeated small reads hit the cache. */
    unsigned before = m.reads;
    for (int i = 0; i < 100; i++)
        CHECK(prime_fontfile_read(f, 1000 + (uint64_t)i, buf, 8) == PRIME_OK);
    CHECK(m.reads - before <= 1);
    CHECK(prime_fontfile_source_reads(f) == m.reads);
    /* The last, partial block. */
    CHECK(prime_fontfile_read(f, size - 3, buf, 3) == PRIME_OK && !memcmp(buf, data + size - 3, 3));
    CHECK(prime_fontfile_read(f, size, buf, 0) == PRIME_OK);
    CHECK(prime_fontfile_read(f, size - 3, buf, 4) == PRIME_E_INVALID);
    CHECK(prime_fontfile_read(f, UINT64_MAX, buf, 1) == PRIME_E_INVALID);
    /* Source errors are reported and not cached. */
    m.fail = true;
    CHECK(prime_fontfile_read(f, 200000, buf, 10) == PRIME_E_IO);
    CHECK(prime_fontfile_read(f, 0, buf, sizeof(buf)) == PRIME_E_IO);
    m.fail = false;
    CHECK(prime_fontfile_read(f, 200000, buf, 10) == PRIME_OK && !memcmp(buf, data + 200000, 10));
    prime_fontfile_close(f);
    CHECK(m.closed);

    /* A source without read is closed and refused. */
    memset(&m, 0, sizeof(m));
    prime_font_source_t bad = { &m, 10, NULL, mem_close };
    CHECK(prime_fontfile_open(&bad, 0, &f) == PRIME_E_INVALID && !f && m.closed);
    free(data);
}

/* ------------------------------------------------------- synthetic TTC --- */

typedef struct {
    uint8_t b[8192];
    size_t n;
} out_t;

static void put16(out_t *o, unsigned v)
{
    o->b[o->n++] = (uint8_t)(v >> 8);
    o->b[o->n++] = (uint8_t)v;
}

static void put32(out_t *o, uint32_t v)
{
    put16(o, v >> 16);
    put16(o, v & 0xffff);
}

static void set32(out_t *o, size_t at, uint32_t v)
{
    o->b[at] = (uint8_t)(v >> 24);
    o->b[at + 1] = (uint8_t)(v >> 16);
    o->b[at + 2] = (uint8_t)(v >> 8);
    o->b[at + 3] = (uint8_t)v;
}

typedef struct {
    unsigned platform, encoding, language, id;
    const char *text; /* ASCII; "\x01" marks U+20000 (a surrogate pair) */
} name_rec_t;

/* An sfnt offset table with a 'head' and a 'name' table at o->n. */
static void put_face(out_t *o, const name_rec_t *recs, unsigned nrec)
{
    size_t start = o->n;
    put32(o, 0x4f54544f); /* OTTO */
    put16(o, 2);
    put16(o, 32);
    put16(o, 1);
    put16(o, 0);
    size_t head_rec = o->n;
    put32(o, 0x68656164); /* head: 4 dummy bytes */
    put32(o, 0);
    put32(o, 0);
    put32(o, 4);
    size_t name_rec = o->n;
    put32(o, 0x6e616d65); /* name */
    put32(o, 0);
    put32(o, 0);
    put32(o, 0);
    set32(o, head_rec + 8, (uint32_t)o->n);
    put32(o, 0);

    size_t name = o->n;
    put16(o, 0);
    put16(o, nrec);
    put16(o, 6 + 12 * nrec);
    unsigned off = 0;
    for (unsigned i = 0; i < nrec; i++) {
        unsigned len = 0;
        for (const char *p = recs[i].text; *p; p++)
            len += *p == '\x01' ? 4 : recs[i].platform == 1 ? 1 : 2;
        put16(o, recs[i].platform);
        put16(o, recs[i].encoding);
        put16(o, recs[i].language);
        put16(o, recs[i].id);
        put16(o, len);
        put16(o, off);
        off += len;
    }
    for (unsigned i = 0; i < nrec; i++) {
        for (const char *p = recs[i].text; *p; p++) {
            if (*p == '\x01') {
                put16(o, 0xd840);
                put16(o, 0xdc00);
            } else if (recs[i].platform == 1) {
                o->b[o->n++] = (uint8_t)*p;
            } else {
                put16(o, (uint8_t)*p);
            }
        }
    }
    set32(o, name_rec + 8, (uint32_t)name);
    set32(o, name_rec + 12, (uint32_t)(o->n - name));
    (void)start;
}

static void build_ttc(out_t *o)
{
    static const name_rec_t a[] = {
        { 1, 0, 0, 1, "Mac Family" },          /* worse than Windows English */
        { 3, 1, 0x411, 1, "Japanese Family" }, /* worse than English */
        { 3, 1, 0x409, 1, "Noto Sans CJK SC Thin" },
        { 3, 1, 0x409, 2, "Regular" },
        { 3, 1, 0x409, 16, "Noto Sans CJK SC" },
        { 3, 1, 0x409, 17, "Thin" },
    };
    static const name_rec_t b[] = {
        { 3, 1, 0x409, 1, "Noto Sans Mono CJK HK" },
        { 3, 1, 0x409, 2, "Bold" },
    };
    static const name_rec_t c[] = {
        { 1, 0, 0, 1, "Mac Only" },
        { 3, 1, 0x409, 2, "Ext\x01" },
    };
    memset(o, 0, sizeof(*o));
    put32(o, 0x74746366); /* ttcf */
    put32(o, 0x00010000);
    put32(o, 3);
    size_t dir = o->n;
    put32(o, 0);
    put32(o, 0);
    put32(o, 0);
    set32(o, dir, (uint32_t)o->n);
    put_face(o, a, 6);
    set32(o, dir + 4, (uint32_t)o->n);
    put_face(o, b, 2);
    set32(o, dir + 8, (uint32_t)o->n);
    put_face(o, c, 2);
}

static bool valid_name(const char *s, size_t cap)
{
    size_t n = strnlen(s, cap);
    if (n == cap)
        return false;
    for (size_t i = 0; i < n;) {
        uint32_t cp;
        size_t k = prime_utf8_decode(s + i, n - i, &cp);
        /* U+FFFD may be in the name (bad UTF-16), but only well-formed. */
        if (k == 0 || cp < 0x20 ||
            (cp == PRIME_UTF8_REPLACEMENT && (k != 3 || memcmp(s + i, "\xef\xbf\xbd", 3))))
            return false;
        i += k;
    }
    return true;
}

static void check_faces(void)
{
    static out_t o;
    prime_font_face_info_t faces[4];
    uint32_t n;
    mem_t m;

    build_ttc(&o);
    prime_fontfile_t *f = mem_open(&m, o.b, o.n, 0);
    CHECK(prime_fontfile_faces(f, faces, 4, &n) == PRIME_OK && n == 3);
    CHECK_STR(faces[0].family, "Noto Sans CJK SC");
    CHECK_STR(faces[0].style, "Thin");
    CHECK_STR(faces[1].family, "Noto Sans Mono CJK HK");
    CHECK_STR(faces[1].style, "Bold");
    CHECK_STR(faces[2].family, "Mac Only");
    CHECK_STR(faces[2].style, "Ext\xf0\xa0\x80\x80");
    CHECK(faces[2].index == 2);
    CHECK(prime_fontfile_faces(f, faces, 2, &n) == PRIME_E_BUFFER_TOO_SMALL && n == 3);
    prime_fontfile_close(f);

    /* A single font (not a collection) has one face. */
    static out_t one;
    static const name_rec_t rec[] = { { 0, 3, 0, 1, "Unicode Name" } };
    memset(&one, 0, sizeof(one));
    put_face(&one, rec, 1);
    f = mem_open(&m, one.b, one.n, 0);
    CHECK(prime_fontfile_faces(f, faces, 4, &n) == PRIME_OK && n == 1);
    CHECK_STR(faces[0].family, "Unicode Name");
    CHECK_STR(faces[0].style, "");
    prime_fontfile_close(f);
    static const uint8_t junk[] = "this is not a font file";
    f = mem_open(&m, junk, sizeof(junk), 0);
    CHECK(prime_fontfile_faces(f, faces, 4, &n) == PRIME_E_FORMAT);
    prime_fontfile_close(f);
    f = mem_open(&m, junk, 3, 0);
    CHECK(prime_fontfile_faces(f, faces, 4, &n) == PRIME_E_FORMAT);
    prime_fontfile_close(f);

    /* Truncated and corrupted files: never out of bounds, names stay
     * NUL-terminated valid UTF-8. */
    static out_t bad;
    bool names_ok = true;
    for (size_t len = 0; len <= o.n; len++) {
        f = mem_open(&m, o.b, len, 0);
        if (prime_fontfile_faces(f, faces, 4, &n) == PRIME_OK) {
            for (uint32_t i = 0; i < n; i++)
                names_ok &= valid_name(faces[i].family, sizeof(faces[i].family)) &&
                            valid_name(faces[i].style, sizeof(faces[i].style));
        }
        prime_fontfile_close(f);
    }
    for (int i = 0; i < 3000; i++) {
        bad = o;
        for (int k = 0; k < 1 + i % 4; k++)
            bad.b[rnd() % o.n] = (uint8_t)rnd();
        f = mem_open(&m, bad.b, bad.n, 0);
        prime_status_t st = prime_fontfile_faces(f, faces, 4, &n);
        if (st == PRIME_OK) {
            for (uint32_t k = 0; k < n; k++)
                names_ok &= valid_name(faces[k].family, sizeof(faces[k].family)) &&
                            valid_name(faces[k].style, sizeof(faces[k].style));
        } else {
            names_ok &= st == PRIME_E_FORMAT || st == PRIME_E_BUFFER_TOO_SMALL;
        }
        prime_fontfile_close(f);
    }
    CHECK(names_ok);
}

/* The face list of the Noto Sans CJK 2.004 Super OTC. */
static uint32_t noto_faces(prime_font_face_info_t *faces)
{
    static const char *const regions[] = { "JP", "KR", "SC", "TC", "HK" };
    static const char *const weights[] = { "Thin", "Light", "DemiLight", "Medium", "Black" };
    uint32_t n = 0;
    for (int w = 0; w < 5; w++) {
        for (int r = 0; r < 5; r++, n++) {
            faces[n].index = n;
            snprintf(faces[n].family, sizeof(faces[n].family), "Noto Sans CJK %s", regions[r]);
            snprintf(faces[n].style, sizeof(faces[n].style), "%s", weights[w]);
        }
    }
    for (int k = 0; k < 4; k++) {
        for (int r = 0; r < 5; r++, n++) {
            faces[n].index = n;
            snprintf(faces[n].family, sizeof(faces[n].family), "Noto Sans %sCJK %s",
                     k % 2 ? "Mono " : "", regions[r]);
            snprintf(faces[n].style, sizeof(faces[n].style), "%s", k < 2 ? "Regular" : "Bold");
        }
    }
    return n;
}

static void check_regions(void)
{
    prime_font_region_t r;
    CHECK(prime_font_region_parse("sc", &r) && r == PRIME_FONT_REGION_SC);
    CHECK(prime_font_region_parse("HK", &r) && r == PRIME_FONT_REGION_HK);
    CHECK(!prime_font_region_parse("auto", &r) && !prime_font_region_parse("", &r));
    CHECK_STR(prime_font_region_name(PRIME_FONT_REGION_KR), "KR");
    CHECK_STR(prime_font_region_name(PRIME_FONT_REGION_COUNT), "");

    static const struct {
        const char *lang;
        int region; /* -1: none */
    } langs[] = {
        { "zh_CN", PRIME_FONT_REGION_SC }, { "zh_SG", PRIME_FONT_REGION_SC },
        { "zh", PRIME_FONT_REGION_SC },    { "zh-Hans", PRIME_FONT_REGION_SC },
        { "zh_TW", PRIME_FONT_REGION_TC }, { "zh-Hant", PRIME_FONT_REGION_TC },
        { "zh_HK", PRIME_FONT_REGION_HK }, { "zh_MO", PRIME_FONT_REGION_HK },
        { "yue_HK", PRIME_FONT_REGION_HK }, { "ja_JP", PRIME_FONT_REGION_JP },
        { "ja", PRIME_FONT_REGION_JP },    { "ko_KR", PRIME_FONT_REGION_KR },
        { "en_US", -1 },                   { "", -1 },
        { "zhx", -1 },
    };
    for (size_t i = 0; i < sizeof(langs) / sizeof(langs[0]); i++) {
        bool ok = prime_font_region_for_language(langs[i].lang, &r);
        CHECK(ok == (langs[i].region >= 0) && (!ok || (int)r == langs[i].region));
    }

    static prime_font_face_info_t faces[64];
    uint32_t n = noto_faces(faces);
    bool exact;
    CHECK(n == 45);
    CHECK(prime_font_select_face(faces, n, PRIME_FONT_REGION_SC, true, false, &exact) == 32 && exact);
    CHECK(prime_font_select_face(faces, n, PRIME_FONT_REGION_HK, false, true, &exact) == 39 && exact);
    CHECK(prime_font_select_face(faces, n, PRIME_FONT_REGION_JP, false, false, &exact) == 25 && exact);
    CHECK(prime_font_select_face(faces, n, PRIME_FONT_REGION_KR, true, true, &exact) == 41 && exact);
    /* Without the Mono faces: the region's sans face. */
    CHECK(prime_font_select_face(faces, 30, PRIME_FONT_REGION_TC, true, false, &exact) == 28 && !exact);
    /* A single-face font, and no faces. */
    prime_font_face_info_t one = { 0, "Liberation Sans", "Regular" };
    CHECK(prime_font_select_face(&one, 1, PRIME_FONT_REGION_JP, true, true, &exact) == 0 && !exact);
    CHECK(prime_font_select_face(faces, 0, PRIME_FONT_REGION_JP, true, true, NULL) == 0);
}

/* ------------------------------------------------------ FreeType fonts --- */

static bool file_src_read(void *user, uint64_t off, void *buf, size_t len)
{
    return prime_platform_file_read(user, off, buf, len) == PRIME_OK;
}

static void file_src_close(void *user)
{
    prime_platform_file_close(user);
}

static prime_ftlib_t *open_lib(const char *path)
{
    prime_platform_file_t *file;
    uint64_t size;
    if (prime_platform_file_open(path, &file, &size) != PRIME_OK)
        return NULL;
    prime_font_source_t src = { file, size, file_src_read, file_src_close };
    prime_fontfile_t *ff;
    prime_ftlib_t *lib;
    if (prime_fontfile_open(&src, 0, &ff) != PRIME_OK || prime_ftlib_create(ff, &lib) != PRIME_OK)
        return NULL;
    return lib;
}

static uint32_t ink(const lv_font_t *font, uint32_t cp, uint8_t *copy, size_t cap)
{
    lv_font_glyph_dsc_t g;
    uint32_t sum = 0;
    if (!lv_font_get_glyph_dsc(font, &g, cp, 0) || !g.box_w || !g.box_h)
        return 0;
    lv_draw_buf_t *buf = lv_draw_buf_create(g.box_w, g.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if (!buf)
        return 0;
    const lv_draw_buf_t *out = lv_font_get_glyph_bitmap(&g, buf);
    if (out == buf) {
        for (uint32_t y = 0; y < g.box_h; y++) {
            for (uint32_t x = 0; x < g.box_w; x++) {
                uint8_t v = buf->data[y * buf->header.stride + x];
                sum += v;
                if (copy && y * g.box_w + x < cap)
                    copy[y * g.box_w + x] = v;
            }
        }
    }
    lv_draw_buf_destroy(buf);
    return sum;
}

static void check_ftfont_ttf(void)
{
    prime_ftlib_t *lib = open_lib(PRIME_TEST_TTF);
    CHECK(lib != NULL);
    if (!lib)
        return;
    lv_font_t *f = prime_ftfont_create(lib, 0, 20, 0, 0, NULL);
    lv_font_t *fb = prime_ftfont_create(lib, 0, 20, PRIME_FTFONT_BOLD, 0, NULL);
    CHECK(f && fb);
    CHECK(!prime_ftfont_create(lib, 1, 20, 0, 0, NULL)); /* no such face */
    CHECK(!prime_ftfont_create(lib, 0, 2, 0, 0, NULL));
    if (!f || !fb)
        return;
    char name[96];
    prime_ftfont_describe(f, name, sizeof(name));
    CHECK_STR(name, "Liberation Sans");
    CHECK(f->line_height >= 20 && f->line_height <= 28 && f->base_line > 0 &&
          f->base_line < f->line_height / 2);

    lv_font_glyph_dsc_t g;
    CHECK(lv_font_get_glyph_dsc(f, &g, 'A', 0) && g.resolved_font == f);
    CHECK(g.adv_w >= 10 && g.adv_w <= 16 && g.box_w > 0 && g.box_h >= 12 && g.ofs_y == 0);
    CHECK(g.format == LV_FONT_GLYPH_FORMAT_A8);
    uint16_t adv = g.adv_w;
    CHECK(ink(f, 'A', NULL, 0) > 255 * 20);
    CHECK(lv_font_get_glyph_dsc(fb, &g, 'A', 0) && g.adv_w >= adv);
    CHECK(ink(fb, 'A', NULL, 0) > ink(f, 'A', NULL, 0));
    CHECK(lv_font_get_glyph_dsc(f, &g, 'g', 0) && g.ofs_y < 0); /* descender */
    CHECK(lv_font_get_glyph_dsc(f, &g, ' ', 0) && g.adv_w > 0 && g.box_w == 0);
    CHECK(lv_font_get_glyph_dsc(f, &g, '\n', 0) && g.adv_w == 0);
    /* Missing glyphs go to the fallback (none here: placeholder). */
    CHECK(!lv_font_get_glyph_dsc(f, &g, 0x76f4, 0));
    f->fallback = &lv_font_montserrat_16;
    CHECK(lv_font_get_glyph_dsc(f, &g, 0xf00c /* LV_SYMBOL_OK */, 0) &&
          g.resolved_font == &lv_font_montserrat_16);
    prime_ftfont_stats_t st;
    prime_ftfont_stats(f, &st);
    CHECK(st.glyphs == 5 && st.renders == 3); /* A g space; the missing ones are not rendered */
    prime_ftfont_destroy(fb);

    /* A tiny cache keeps only the newest glyph; evicted glyphs render again. */
    lv_font_t *t = prime_ftfont_create(lib, 0, 20, 0, 1, NULL);
    uint8_t first[1024], again[1024];
    memset(first, 0, sizeof(first));
    memset(again, 0, sizeof(again));
    uint32_t a = ink(t, 'W', first, sizeof(first));
    for (uint32_t cp = 'a'; cp <= 'z'; cp++)
        CHECK(lv_font_get_glyph_dsc(t, &g, cp, 0));
    prime_ftfont_stats(t, &st);
    CHECK(st.glyphs == 1 && st.renders >= 27);
    CHECK(ink(t, 'W', again, sizeof(again)) == a && a && !memcmp(first, again, sizeof(first)));
    /* A glyph evicted between get_glyph_dsc and get_glyph_bitmap. */
    lv_font_glyph_dsc_t w;
    CHECK(lv_font_get_glyph_dsc(t, &w, 'W', 0));
    CHECK(lv_font_get_glyph_dsc(t, &g, 'M', 0));
    lv_draw_buf_t *buf = lv_draw_buf_create(w.box_w, w.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    CHECK(lv_font_get_glyph_bitmap(&w, buf) == buf);
    lv_draw_buf_destroy(buf);
    prime_ftfont_destroy(t);
    prime_ftfont_destroy(f);
    prime_ftlib_destroy(lib);
}

/* FreeType reading corrupted fonts through prime_fontfile: no crashes. */
static void check_ftfont_corrupt(void)
{
    void *data;
    size_t size;
    if (prime_platform_read_file(PRIME_TEST_TTF, &data, &size) != PRIME_OK) {
        CHECK(false);
        return;
    }
    uint8_t *copy = malloc(size);
    int opened = 0;
    for (int i = 0; i < 300; i++) {
        memcpy(copy, data, size);
        size_t len = i < 40 ? size * (size_t)i / 40 : size;
        for (int k = 0; i >= 40 && k < 1 + i % 16; k++) {
            size_t at = i % 2 ? rnd() % 4096 : rnd() % size; /* tables, or anywhere */
            copy[at] = (uint8_t)rnd();
        }
        mem_t m;
        prime_fontfile_t *ff = mem_open(&m, copy, len, 0);
        prime_ftlib_t *lib;
        if (prime_ftlib_create(ff, &lib) != PRIME_OK)
            continue;
        lv_font_t *f = prime_ftfont_create(lib, 0, 24, i % 3 == 0 ? PRIME_FTFONT_BOLD : 0, 4096, NULL);
        if (f) {
            opened++;
            for (uint32_t cp = 0x20; cp < 0x250; cp += 7)
                ink(f, cp, NULL, 0);
            prime_ftfont_destroy(f);
        }
        prime_ftlib_destroy(lib);
    }
    CHECK(opened > 0);
    free(copy);
    prime_platform_free_file(data);
}

/* ------------------------------------------------------- Noto Sans CJK --- */

static bool have_noto(void)
{
    prime_platform_file_t *file;
    uint64_t size;
    if (prime_platform_file_open("fonts/NotoSansCJK.ttc", &file, &size) != PRIME_OK)
        return false;
    prime_platform_file_close(file);
    return true;
}

static void check_noto(void)
{
    prime_ftlib_t *lib = open_lib("fonts/NotoSansCJK.ttc");
    static prime_font_face_info_t faces[PRIME_FONT_MAX_FACES], expect[64];
    uint32_t n = 0;
    CHECK(lib != NULL);
    if (!lib)
        return;
    CHECK(prime_fontfile_faces(prime_ftlib_file(lib), faces, PRIME_FONT_MAX_FACES, &n) == PRIME_OK);
    CHECK(n == 45 && noto_faces(expect) == 45);
    bool same = n == 45;
    for (uint32_t i = 0; same && i < n; i++)
        same = !strcmp(faces[i].family, expect[i].family) && !strcmp(faces[i].style, expect[i].style);
    CHECK(same);

    /* Noto Sans Mono CJK: half-width Latin, full-width ideographs. */
    lv_mem_monitor_t mon;
    lv_mem_monitor(&mon);
    size_t used = mon.total_size - mon.free_size;
    uint32_t t0 = prime_platform_ticks_ms();
    lv_font_t *sc = prime_ftfont_create(lib, 32, 16, 0, 0, NULL);
    lv_font_t *jp = prime_ftfont_create(lib, 30, 16, 0, 0, NULL);
    lv_font_t *hk_bold = prime_ftfont_create(lib, 39, 16, 0, 0, NULL);
    lv_mem_monitor(&mon);
    printf("Noto Sans CJK: 3 faces opened in %u ms, %u KiB of LVGL heap\n",
           (unsigned)(prime_platform_ticks_ms() - t0),
           (unsigned)((mon.total_size - mon.free_size - used) / 1024));
    CHECK(sc && jp && hk_bold);
    if (sc && jp && hk_bold) {
        char name[96];
        prime_ftfont_describe(sc, name, sizeof(name));
        CHECK_STR(name, "Noto Sans Mono CJK SC");
        prime_ftfont_describe(hk_bold, name, sizeof(name));
        CHECK_STR(name, "Noto Sans CJK HK Bold");
        CHECK(lv_font_get_glyph_width(sc, 0x76f4, 0) == 16);
        CHECK(lv_font_get_glyph_width(sc, 'a', 0) == 8 && lv_font_get_glyph_width(sc, 'W', 0) == 8);
        CHECK(sc->line_height == 20 && sc->base_line == 4);
        /* 直: the regional shapes differ. */
        uint8_t a[1024] = { 0 }, b[1024] = { 0 };
        CHECK(ink(sc, 0x76f4, a, sizeof(a)) && ink(jp, 0x76f4, b, sizeof(b)));
        CHECK(memcmp(a, b, sizeof(a)) != 0);
        /* The faces share the file. */
        prime_fontfile_t *ff = prime_ftlib_file(lib);
        uint64_t reads = prime_fontfile_source_reads(ff);
        for (uint32_t cp = 0x4e00; cp < 0x4e40; cp++)
            ink(sc, cp, NULL, 0);
        CHECK(prime_fontfile_source_reads(ff) - reads < 200);
    }
    prime_ftfont_destroy(sc);
    prime_ftfont_destroy(jp);
    prime_ftfont_destroy(hk_bold);
    prime_ftlib_destroy(lib);
}

/* ------------------------------------------------------------ font sets --- */

static prime_span_t span(const char *s)
{
    prime_span_t v = { s, strlen(s) };
    return v;
}

static void check_fontset(bool noto)
{
    prime_font_config_t cfg;
    prime_font_config_init(&cfg);
    CHECK_STR(cfg.unifont, "fonts/unifont.bin");
    CHECK(cfg.region_auto && !cfg.outline[0] && cfg.size == 0);
    CHECK(prime_font_config_set(&cfg, span("region"), span("hk")) && !cfg.region_auto &&
          cfg.region == PRIME_FONT_REGION_HK);
    CHECK(!prime_font_config_set(&cfg, span("region"), span("xx")) && cfg.region == PRIME_FONT_REGION_HK);
    CHECK(prime_font_config_set(&cfg, span("region"), span("auto")) && cfg.region_auto);
    CHECK(prime_font_config_set(&cfg, span("size"), span("20")) && cfg.size == 20);
    CHECK(!prime_font_config_set(&cfg, span("size"), span("4")) && cfg.size == 20);
    CHECK(!prime_font_config_set(&cfg, span("size"), span("-1")));
    CHECK(prime_font_config_set(&cfg, span("size"), span("0")) && cfg.size == 0);
    CHECK(!prime_font_config_set(&cfg, span("cache"), span("10")));
    CHECK(prime_font_config_set(&cfg, span("cache"), span("2048")) && cfg.cache_kb == 2048);
    CHECK(!prime_font_config_set(&cfg, span("file"), span("")));
    CHECK(!prime_font_config_set(&cfg, span("colour"), span("red")));
    CHECK(prime_font_config_region(&cfg, "ja_JP", PRIME_FONT_REGION_SC) == PRIME_FONT_REGION_JP);
    CHECK(prime_font_config_region(&cfg, "en_US", PRIME_FONT_REGION_TC) == PRIME_FONT_REGION_TC);
    CHECK(prime_font_config_region(&cfg, NULL, PRIME_FONT_REGION_KR) == PRIME_FONT_REGION_KR);

    /* Choices: auto, the regions, Unifont (only with an outline font). */
    int c = PRIME_FONT_CHOICE_AUTO, steps = 0;
    do {
        c = prime_font_choice_next(&cfg, c);
        steps++;
    } while (c != PRIME_FONT_CHOICE_AUTO && steps < 20);
    CHECK(steps == 6);

    /* Unifont only; the JP region uses unifont_jp.bin. */
    unsigned all = PRIME_FONT_ROLES_ALL;
    prime_fontset_t *s = prime_fontset_create_choice(&cfg, 1, PRIME_FONT_CHOICE_AUTO, "ja_JP", all);
    CHECK(s && !prime_fontset_outline(s) && prime_fontset_region(s) == PRIME_FONT_REGION_JP);
    if (s) {
        CHECK(strstr(prime_fontset_describe(s), "unifont_jp.bin 1x") != NULL);
        CHECK(lv_font_get_line_height(prime_fontset_get(s, PRIME_FONT_UI)) == 16);
        CHECK(lv_font_get_line_height(prime_fontset_get(s, PRIME_FONT_H1)) == 32);
        CHECK(prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_AUTO, "ja_JP"));
        CHECK(prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_AUTO, "en_US")); /* keeps JP */
        CHECK(!prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_AUTO, "zh_CN"));
        CHECK(!prime_fontset_is_choice(s, &cfg, PRIME_FONT_REGION_SC, "ja_JP"));
    }
    prime_fontset_destroy(s);

    /* A missing outline font: Unifont, and the set still says what it was asked. */
    snprintf(cfg.outline, sizeof(cfg.outline), "fonts/missing.ttc");
    s = prime_fontset_create_choice(&cfg, 2, PRIME_FONT_REGION_SC, NULL, all);
    CHECK(s && !prime_fontset_outline(s));
    if (s) {
        CHECK(strstr(prime_fontset_describe(s), "fonts/unifont.bin 2x") != NULL);
        CHECK(prime_fontset_is_choice(s, &cfg, PRIME_FONT_REGION_SC, NULL));
        CHECK(!prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_UNIFONT, NULL));
    }
    prime_fontset_destroy(s);
    /* Not a font. */
    snprintf(cfg.outline, sizeof(cfg.outline), "prime.ini");
    s = prime_fontset_create(&cfg, 1, PRIME_FONT_REGION_SC, all);
    CHECK(s && !prime_fontset_outline(s));
    prime_fontset_destroy(s);
    /* A single-face TrueType font: every role from face 0, bold emboldened. */
    snprintf(cfg.outline, sizeof(cfg.outline), "%s", PRIME_TEST_TTF);
    s = prime_fontset_create(&cfg, 1, PRIME_FONT_REGION_TC, all);
    CHECK(s && prime_fontset_outline(s));
    if (s) {
        CHECK(strstr(prime_fontset_describe(s), "Liberation Sans 16px") != NULL);
        const lv_font_t *ui = prime_fontset_get(s, PRIME_FONT_UI);
        const lv_font_t *bold = prime_fontset_get(s, PRIME_FONT_BOLD);
        CHECK(ink(bold, 'H', NULL, 0) > ink(ui, 'H', NULL, 0));
        CHECK(lv_font_get_line_height(prime_fontset_get(s, PRIME_FONT_H1)) >
              lv_font_get_line_height(prime_fontset_get(s, PRIME_FONT_H2)));
        /* Ideographs come from the Unifont fallback. */
        lv_font_glyph_dsc_t g;
        CHECK(lv_font_get_glyph_dsc(ui, &g, 0x76f4, 0) && g.resolved_font != ui && g.adv_w == 16);
    }
    prime_fontset_destroy(s);

    if (!noto)
        return;
    snprintf(cfg.outline, sizeof(cfg.outline), "fonts/NotoSansCJK.ttc");
    s = prime_fontset_create_choice(&cfg, 1, PRIME_FONT_CHOICE_AUTO, "zh_HK", all);
    CHECK(s && prime_fontset_outline(s) && prime_fontset_region(s) == PRIME_FONT_REGION_HK);
    if (s) {
        char name[96];
        CHECK_STR(prime_fontset_describe(s), "Noto Sans Mono CJK HK 16px");
        prime_ftfont_describe(prime_fontset_get(s, PRIME_FONT_TEXT), name, sizeof(name));
        CHECK_STR(name, "Noto Sans CJK HK");
        prime_ftfont_describe(prime_fontset_get(s, PRIME_FONT_H1), name, sizeof(name));
        CHECK_STR(name, "Noto Sans CJK HK Bold");
        CHECK(lv_font_get_glyph_width(prime_fontset_get(s, PRIME_FONT_H1), 0x76f4, 0) == 32);
        CHECK(lv_font_get_glyph_width(prime_fontset_get(s, PRIME_FONT_H2), 0x76f4, 0) == 24);
        CHECK(prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_AUTO, "yue_HK"));
        CHECK(!prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_AUTO, "zh_TW"));
        CHECK(!prime_fontset_is_choice(s, &cfg, PRIME_FONT_CHOICE_UNIFONT, "zh_HK"));
    }
    prime_fontset_destroy(s);
}

int prime_app_main(void)
{
    check_cache();
    check_faces();
    check_regions();
    check_ftfont_ttf();
    check_ftfont_corrupt();
    bool noto = have_noto();
    if (noto)
        check_noto();
    else
        printf("fonts/NotoSansCJK.ttc not staged: Noto Sans CJK checks skipped\n");
    check_fontset(noto);
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures || !g_checks;
}
