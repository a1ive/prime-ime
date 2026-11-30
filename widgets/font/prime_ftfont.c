/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_ftfont.h"

#include <string.h>

#include <ft2build.h>
#include <freetype/freetype.h>
#include <freetype/ftmodapi.h>
#include <freetype/ftsizes.h>
#include <freetype/ftsynth.h>
#include <freetype/tttables.h>

/* ---------------------------------------------------- library, faces --- */

typedef struct face_entry {
    struct face_entry *next;
    uint32_t index;
    unsigned refs;
    FT_StreamRec stream; /* one per face: FreeType keeps the position in it */
    FT_Face face;
} face_entry_t;

struct prime_ftlib {
    struct FT_MemoryRec_ memory;
    FT_Library ft;
    prime_fontfile_t *file;
    face_entry_t *faces;
    unsigned fonts;
};

/* FreeType allocations go to the LVGL heap like the rest of the UI. */
static void *ft_alloc(FT_Memory memory, long size)
{
    (void)memory;
    return lv_malloc((size_t)size);
}

static void *ft_realloc(FT_Memory memory, long cur_size, long new_size, void *block)
{
    (void)memory;
    (void)cur_size;
    return lv_realloc(block, (size_t)new_size);
}

static void ft_free(FT_Memory memory, void *block)
{
    (void)memory;
    lv_free(block);
}

/* FT_Stream read: count == 0 is a seek (0 = success); else bytes read. */
static unsigned long stream_read(FT_Stream s, unsigned long offset, unsigned char *buf,
                                 unsigned long count)
{
    prime_ftlib_t *lib = s->descriptor.pointer;
    if (count == 0)
        return offset <= s->size ? 0 : 1;
    if (offset >= s->size)
        return 0;
    if (count > s->size - offset)
        count = s->size - offset;
    return prime_fontfile_read(lib->file, offset, buf, count) == PRIME_OK ? count : 0;
}

prime_status_t prime_ftlib_create(prime_fontfile_t *file, prime_ftlib_t **out)
{
    *out = NULL;
    /* FT_Stream sizes are unsigned long (32 bits on Windows targets). */
    if (prime_fontfile_size(file) > (unsigned long)-1) {
        prime_fontfile_close(file);
        return PRIME_E_UNSUPPORTED;
    }
    prime_ftlib_t *lib = lv_malloc_zeroed(sizeof(*lib));
    if (!lib) {
        prime_fontfile_close(file);
        return PRIME_E_NOMEM;
    }
    lib->file = file;
    lib->memory.alloc = ft_alloc;
    lib->memory.realloc = ft_realloc;
    lib->memory.free = ft_free;
    if (FT_New_Library(&lib->memory, &lib->ft) != 0) {
        prime_fontfile_close(file);
        lv_free(lib);
        return PRIME_E_NOMEM;
    }
    FT_Add_Default_Modules(lib->ft);
    FT_Set_Default_Properties(lib->ft);
    *out = lib;
    return PRIME_OK;
}

void prime_ftlib_destroy(prime_ftlib_t *lib)
{
    if (!lib)
        return;
    LV_ASSERT(lib->fonts == 0 && lib->faces == NULL);
    FT_Done_Library(lib->ft);
    prime_fontfile_close(lib->file);
    lv_free(lib);
}

prime_fontfile_t *prime_ftlib_file(prime_ftlib_t *lib)
{
    return lib->file;
}

static face_entry_t *face_acquire(prime_ftlib_t *lib, uint32_t index)
{
    for (face_entry_t *e = lib->faces; e; e = e->next) {
        if (e->index == index) {
            e->refs++;
            return e;
        }
    }
    face_entry_t *e = lv_malloc_zeroed(sizeof(*e));
    if (!e)
        return NULL;
    e->index = index;
    e->stream.size = (unsigned long)prime_fontfile_size(lib->file);
    e->stream.descriptor.pointer = lib;
    e->stream.read = stream_read;

    FT_Open_Args args;
    memset(&args, 0, sizeof(args));
    args.flags = FT_OPEN_STREAM;
    args.stream = &e->stream;
    FT_Error err = FT_Open_Face(lib->ft, &args, (FT_Long)index, &e->face);
    if (err || !(e->face->face_flags & FT_FACE_FLAG_SCALABLE) || !e->face->charmap) {
        LV_LOG_WARN("ftfont: cannot open face %u (FreeType error %d)", (unsigned)index, err);
        if (!err)
            FT_Done_Face(e->face);
        lv_free(e);
        return NULL;
    }
    e->refs = 1;
    e->next = lib->faces;
    lib->faces = e;
    return e;
}

static void face_release(prime_ftlib_t *lib, face_entry_t *e)
{
    if (--e->refs)
        return;
    for (face_entry_t **p = &lib->faces; *p; p = &(*p)->next) {
        if (*p == e) {
            *p = e->next;
            break;
        }
    }
    FT_Done_Face(e->face);
    lv_free(e);
}

/* -------------------------------------------------------- glyph cache --- */

#define BUCKETS 1024u
#define MAX_BOX 1024u

typedef struct glyph {
    uint32_t cp;
    uint32_t gid; /* 0: the face has no glyph (fallback) */
    uint16_t adv_w, box_w, box_h;
    int16_t ofs_x, ofs_y;
    uint8_t *bitmap; /* box_w * box_h, A8; NULL when empty */
    struct glyph *hnext;
    struct glyph *prev, *next; /* LRU, most recent first */
} glyph_t;

typedef struct {
    prime_ftlib_t *lib;
    face_entry_t *fe;
    FT_Size size;
    unsigned flags;
    glyph_t *buckets[BUCKETS];
    glyph_t lru; /* sentinel */
    uint32_t glyphs, renders;
    size_t bytes, budget;
} ftfont_t;

static uint32_t bucket_of(uint32_t cp)
{
    return (cp * 2654435761u) >> 22; /* top 10 bits: BUCKETS = 1024 */
}

static size_t glyph_bytes(const glyph_t *g)
{
    return sizeof(*g) + (size_t)g->box_w * g->box_h;
}

static void lru_unlink(glyph_t *g)
{
    g->prev->next = g->next;
    g->next->prev = g->prev;
}

static void lru_front(ftfont_t *d, glyph_t *g)
{
    g->next = d->lru.next;
    g->prev = &d->lru;
    d->lru.next->prev = g;
    d->lru.next = g;
}

static void glyph_free(ftfont_t *d, glyph_t *g)
{
    glyph_t **p = &d->buckets[bucket_of(g->cp)];
    while (*p != g)
        p = &(*p)->hnext;
    *p = g->hnext;
    lru_unlink(g);
    d->bytes -= glyph_bytes(g);
    d->glyphs--;
    lv_free(g->bitmap);
    lv_free(g);
}

static glyph_t *lookup(ftfont_t *d, uint32_t cp)
{
    for (glyph_t *g = d->buckets[bucket_of(cp)]; g; g = g->hnext) {
        if (g->cp == cp) {
            lru_unlink(g);
            lru_front(d, g);
            return g;
        }
    }
    return NULL;
}

/* Render cp into a new cache entry (gid 0 when the face lacks it). */
static glyph_t *load(ftfont_t *d, uint32_t cp)
{
    FT_Face face = d->fe->face;
    glyph_t *g = lv_malloc_zeroed(sizeof(*g));
    if (!g)
        return NULL;
    g->cp = cp;
    g->gid = FT_Get_Char_Index(face, cp);
    if (g->gid) {
        FT_Activate_Size(d->size);
        FT_Error err = FT_Load_Glyph(face, g->gid, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP);
        if (!err) {
            FT_GlyphSlot slot = face->glyph;
            if (d->flags & PRIME_FTFONT_BOLD)
                FT_GlyphSlot_Embolden(slot);
            err = FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL);
            long adv = (slot->advance.x + 32) >> 6;
            g->adv_w = (uint16_t)(adv < 0 ? 0 : adv > 0xffff ? 0xffff : adv);
            const FT_Bitmap *bm = &slot->bitmap;
            if (!err && bm->pixel_mode == FT_PIXEL_MODE_GRAY && bm->width && bm->rows &&
                bm->width <= MAX_BOX && bm->rows <= MAX_BOX) {
                g->bitmap = lv_malloc((size_t)bm->width * bm->rows);
                if (!g->bitmap) {
                    lv_free(g);
                    return NULL;
                }
                for (unsigned y = 0; y < bm->rows; y++) {
                    const uint8_t *src = bm->pitch >= 0 ? bm->buffer + (size_t)y * (unsigned)bm->pitch
                                                        : bm->buffer + (size_t)(bm->rows - 1 - y) * (unsigned)-bm->pitch;
                    memcpy(g->bitmap + (size_t)y * bm->width, src, bm->width);
                }
                g->box_w = (uint16_t)bm->width;
                g->box_h = (uint16_t)bm->rows;
                g->ofs_x = (int16_t)slot->bitmap_left;
                g->ofs_y = (int16_t)(slot->bitmap_top - (FT_Int)bm->rows);
            }
            d->renders++;
        } else {
            g->gid = 0; /* broken glyph: let the fallback draw it */
        }
    }

    glyph_t **head = &d->buckets[bucket_of(cp)];
    g->hnext = *head;
    *head = g;
    lru_front(d, g);
    d->bytes += glyph_bytes(g);
    d->glyphs++;
    /* Evict the least recently used glyphs, never the new one. */
    while (d->bytes > d->budget && d->lru.prev != g)
        glyph_free(d, d->lru.prev);
    return g;
}

static glyph_t *get(ftfont_t *d, uint32_t cp)
{
    glyph_t *g = lookup(d, cp);
    return g ? g : load(d, cp);
}

/* ---------------------------------------------------------- LVGL font --- */

static bool get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
                          uint32_t letter_next)
{
    ftfont_t *d = (ftfont_t *)font->dsc;
    (void)letter_next;

    /* Control characters: no glyph and no advance (as in prime_unifont.c). */
    if (letter < 0x20 || (letter >= 0x7f && letter < 0xa0)) {
        dsc->adv_w = 0;
        dsc->box_w = 0;
        dsc->box_h = 0;
        dsc->ofs_x = 0;
        dsc->ofs_y = 0;
        dsc->format = LV_FONT_GLYPH_FORMAT_NONE;
        dsc->gid.index = 0;
        dsc->is_placeholder = 0;
        return true;
    }
    glyph_t *g = get(d, letter);
    if (!g || !g->gid)
        return false;
    dsc->adv_w = g->adv_w;
    dsc->box_w = g->box_w;
    dsc->box_h = g->box_h;
    dsc->ofs_x = g->ofs_x;
    dsc->ofs_y = g->ofs_y;
    dsc->format = g->bitmap ? LV_FONT_GLYPH_FORMAT_A8 : LV_FONT_GLYPH_FORMAT_NONE;
    dsc->stride = 0;
    dsc->gid.index = letter;
    dsc->is_placeholder = 0;
    return true;
}

static const void *get_glyph_bitmap(lv_font_glyph_dsc_t *gd, lv_draw_buf_t *draw_buf)
{
    ftfont_t *d = (ftfont_t *)gd->resolved_font->dsc;

    if (gd->gid.index == 0)
        return NULL;
    /* The glyph may have been evicted since get_glyph_dsc: render again. */
    glyph_t *g = get(d, gd->gid.index);
    if (!g || !g->bitmap || g->box_w != gd->box_w || g->box_h != gd->box_h)
        return NULL;
    if (gd->req_raw_bitmap)
        return g->bitmap; /* packed A8; valid until the next request */
    if (!draw_buf || draw_buf->header.w < g->box_w || draw_buf->header.h < g->box_h)
        return NULL;
    for (uint32_t y = 0; y < g->box_h; y++)
        memcpy(draw_buf->data + (size_t)y * draw_buf->header.stride,
               g->bitmap + (size_t)y * g->box_w, g->box_w);
    lv_draw_buf_flush_cache(draw_buf, NULL);
    return draw_buf;
}

static int32_t round26(FT_Pos v)
{
    return (int32_t)((v + 32) >> 6);
}

/*
 * Line metrics: the OS/2 typographic box (1 em for Noto Sans CJK) plus a
 * quarter em of line spacing; FreeType's hhea-based size metrics when the
 * face has no usable OS/2 table.
 */
static void set_metrics(lv_font_t *font, FT_Face face, uint32_t px)
{
    const TT_OS2 *os2 = FT_Get_Sfnt_Table(face, FT_SFNT_OS2);
    const FT_Size_Metrics *m = &face->size->metrics;
    int32_t asc, desc;

    if (os2 && os2->sTypoAscender > 0 && os2->sTypoDescender <= 0 && face->units_per_EM) {
        int32_t upm = face->units_per_EM, gap = (int32_t)(px + 2) / 4;
        asc = (int32_t)(((int64_t)os2->sTypoAscender * px + upm / 2) / upm);
        desc = (int32_t)(((int64_t)-os2->sTypoDescender * px + upm / 2) / upm);
        asc += gap - gap / 2;
        desc += gap / 2;
    } else {
        asc = (int32_t)((m->ascender + 63) >> 6);
        desc = (int32_t)((-m->descender + 63) >> 6);
    }
    if (asc + desc < (int32_t)px)
        asc = (int32_t)px - desc;
    font->line_height = asc + desc;
    font->base_line = desc;

    int32_t up = round26(FT_MulFix(face->underline_position, m->y_scale));
    int32_t ut = round26(FT_MulFix(face->underline_thickness, m->y_scale));
    font->underline_position = (int8_t)LV_CLAMP(-desc, up, 0);
    font->underline_thickness = (int8_t)LV_CLAMP(1, ut, 16);

    FT_UInt x = FT_Get_Char_Index(face, 'x'), h = FT_Get_Char_Index(face, 'H');
    font->x_height = (int32_t)px / 2;
    font->cap_height = (int32_t)px * 7 / 10;
    if (x && FT_Load_Glyph(face, x, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP) == 0)
        font->x_height = round26(face->glyph->metrics.horiBearingY);
    if (h && FT_Load_Glyph(face, h, FT_LOAD_DEFAULT | FT_LOAD_NO_BITMAP) == 0)
        font->cap_height = round26(face->glyph->metrics.horiBearingY);
}

lv_font_t *prime_ftfont_create(prime_ftlib_t *lib, uint32_t face_index, uint32_t px,
                               unsigned flags, size_t cache_bytes, const lv_font_t *fallback)
{
    if (!lib || px < 4 || px > 256)
        return NULL;
    ftfont_t *d = lv_malloc_zeroed(sizeof(*d));
    lv_font_t *font = lv_malloc_zeroed(sizeof(*font));
    if (!d || !font)
        goto fail;
    d->lib = lib;
    d->flags = flags;
    d->budget = cache_bytes ? cache_bytes : PRIME_FTFONT_CACHE_DEFAULT;
    d->lru.next = d->lru.prev = &d->lru;
    d->fe = face_acquire(lib, face_index);
    if (!d->fe)
        goto fail;
    FT_Face face = d->fe->face;
    if (FT_New_Size(face, &d->size) != 0) {
        d->size = NULL;
        goto fail;
    }
    FT_Activate_Size(d->size);
    if (FT_Set_Pixel_Sizes(face, 0, px) != 0)
        goto fail;

    font->dsc = d;
    font->get_glyph_dsc = get_glyph_dsc;
    font->get_glyph_bitmap = get_glyph_bitmap;
    font->release_glyph = NULL;
    font->subpx = LV_FONT_SUBPX_NONE;
    font->kerning = LV_FONT_KERNING_NONE;
    font->static_bitmap = 0;
    font->fallback = fallback;
    set_metrics(font, face, px);
    lib->fonts++;
    return font;

fail:
    if (d) {
        if (d->size)
            FT_Done_Size(d->size);
        if (d->fe)
            face_release(lib, d->fe);
    }
    lv_free(d);
    lv_free(font);
    return NULL;
}

void prime_ftfont_destroy(lv_font_t *font)
{
    if (!font)
        return;
    ftfont_t *d = (ftfont_t *)font->dsc;
    while (d->lru.next != &d->lru)
        glyph_free(d, d->lru.next);
    FT_Done_Size(d->size);
    face_release(d->lib, d->fe);
    d->lib->fonts--;
    lv_free(d);
    lv_free(font);
}

void prime_ftfont_describe(const lv_font_t *font, char *buf, size_t size)
{
    const ftfont_t *d = font->dsc;
    FT_Face face = d->fe->face;
    const char *style = face->style_name ? face->style_name : "";
    lv_snprintf(buf, size, "%s%s%s", face->family_name ? face->family_name : "?",
                strcmp(style, "Regular") ? " " : "", strcmp(style, "Regular") ? style : "");
}

void prime_ftfont_stats(const lv_font_t *font, prime_ftfont_stats_t *out)
{
    const ftfont_t *d = font->dsc;
    out->glyphs = d->glyphs;
    out->bytes = d->bytes;
    out->renders = d->renders;
}
