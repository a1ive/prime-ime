/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_unifont.h"

#include <string.h>

/* ---------------------------------------------------- format (no LVGL) --- */

/* The file is little-endian and read in place. */
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "unifont*.bin is read in place and requires a little-endian target"
#endif

prime_status_t prime_unifont_open(prime_unifont_data_t *out, const void *data, size_t size)
{
    const uint8_t *b = data;
    const prime_ufnt_header_t *h = data;

    memset(out, 0, sizeof(*out));
    if (!data || size < PRIME_UFNT_HEADER_SIZE || ((uintptr_t)data & 3))
        return PRIME_E_INVALID;
    if (memcmp(h->magic, PRIME_UFNT_MAGIC, PRIME_UFNT_MAGIC_LEN) != 0)
        return PRIME_E_FORMAT;
    if (h->version != PRIME_UFNT_VERSION || h->header_size != PRIME_UFNT_HEADER_SIZE)
        return PRIME_E_FORMAT;
    if (h->file_size != size || h->height == 0 || h->height > 64 || h->descent > h->height)
        return PRIME_E_FORMAT;

    uint64_t range_end = (uint64_t)h->range_offset + (uint64_t)h->range_count * PRIME_UFNT_RANGE_SIZE;
    uint64_t bitmap_end = (uint64_t)h->bitmap_offset + h->bitmap_size;
    uint64_t info_end = (uint64_t)h->info_offset + h->info_size;
    if (h->range_offset < PRIME_UFNT_HEADER_SIZE || (h->range_offset & 3) || range_end > size ||
        h->bitmap_offset < range_end || bitmap_end > size || h->info_offset < bitmap_end ||
        info_end > size || h->info_size == 0 || b[info_end - 1] != '\0')
        return PRIME_E_FORMAT;

    const prime_ufnt_range_t *r = (const prime_ufnt_range_t *)(b + h->range_offset);
    uint64_t prev_end = 0, glyphs = 0;
    for (uint32_t i = 0; i < h->range_count; i++) {
        unsigned w = r[i].width;
        if (r[i].count == 0 || (w != 8 && w != 16 && w != 24 && w != 32))
            return PRIME_E_FORMAT;
        if (r[i].first < prev_end || (uint64_t)r[i].first + r[i].count > 0x110000)
            return PRIME_E_FORMAT;
        uint64_t bytes = (uint64_t)r[i].count * (w / 8) * h->height;
        if ((uint64_t)r[i].bitmap + bytes > h->bitmap_size)
            return PRIME_E_FORMAT;
        prev_end = (uint64_t)r[i].first + r[i].count;
        glyphs += r[i].count;
    }
    if (glyphs != h->glyph_count)
        return PRIME_E_FORMAT;

    out->base = b;
    out->size = size;
    out->hdr = h;
    out->ranges = r;
    out->bitmaps = b + h->bitmap_offset;
    out->info = (const char *)(b + h->info_offset);
    return PRIME_OK;
}

bool prime_unifont_find(const prime_unifont_data_t *f, uint32_t cp, prime_unifont_glyph_t *g)
{
    if (!f->hdr)
        return false;

    uint32_t lo = 0, hi = f->hdr->range_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        const prime_ufnt_range_t *r = &f->ranges[mid];
        if (cp < r->first) {
            hi = mid;
        } else if (cp >= r->first + r->count) {
            lo = mid + 1;
        } else {
            size_t glyph_bytes = (size_t)(r->width / 8) * f->hdr->height;
            g->width = r->width;
            g->x_offset = r->x_offset;
            g->combining = (r->flags & PRIME_UFNT_RANGE_COMBINING) != 0;
            g->bitmap = f->bitmaps + r->bitmap + (size_t)(cp - r->first) * glyph_bytes;
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------ LVGL font --- */

#ifdef PRIME_UNIFONT_LVGL

typedef struct {
    prime_unifont_data_t data;
    unsigned scale;
    unsigned bold;    /* 1: extra column of the emboldened glyph */
    uint8_t *scratch; /* raw-bitmap requests */
    size_t scratch_size;
} unifont_dsc_t;

static bool get_glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t letter,
                          uint32_t letter_next)
{
    const unifont_dsc_t *d = font->dsc;
    prime_unifont_glyph_t g;
    int32_t s = (int32_t)d->scale;

    (void)letter_next;
    /* Control characters: no glyph and no advance (Unifont draws boxes). */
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
    if (!prime_unifont_find(&d->data, letter, &g))
        return false;

    int32_t w = (int32_t)(g.width + d->bold);
    dsc->adv_w = (uint16_t)(g.combining ? 0 : w * s);
    dsc->box_w = (uint16_t)(w * s);
    dsc->box_h = (uint16_t)(d->data.hdr->height * s);
    dsc->ofs_x = (int16_t)(g.x_offset * s);
    dsc->ofs_y = (int16_t)(-(int32_t)d->data.hdr->descent * s);
    dsc->format = LV_FONT_GLYPH_FORMAT_A8;
    dsc->stride = 0;
    dsc->gid.index = letter;
    dsc->is_placeholder = 0;
    return true;
}

static bool glyph_pixel(const uint8_t *row, unsigned width, unsigned x)
{
    return x < width && (row[x >> 3] & (0x80u >> (x & 7)));
}

static void render_a8(const unifont_dsc_t *d, const prime_unifont_glyph_t *g, uint8_t *out,
                      uint32_t stride)
{
    unsigned s = d->scale, h = d->data.hdr->height, bpr = g->width / 8u;
    unsigned w = g->width + d->bold;

    for (unsigned y = 0; y < h; y++) {
        const uint8_t *row = g->bitmap + y * bpr;
        uint8_t *dst = out + (size_t)y * s * stride;
        for (unsigned x = 0; x < w; x++) {
            bool on = glyph_pixel(row, g->width, x) || (d->bold && x && glyph_pixel(row, g->width, x - 1));
            uint8_t v = on ? 0xff : 0x00;
            for (unsigned k = 0; k < s; k++)
                dst[x * s + k] = v;
        }
        for (unsigned k = 1; k < s; k++)
            memcpy(dst + (size_t)k * stride, dst, (size_t)w * s);
    }
}

static const void *get_glyph_bitmap(lv_font_glyph_dsc_t *gd, lv_draw_buf_t *draw_buf)
{
    const lv_font_t *font = gd->resolved_font;
    unifont_dsc_t *d = (unifont_dsc_t *)font->dsc;
    prime_unifont_glyph_t g;

    if (gd->gid.index == 0 || !prime_unifont_find(&d->data, gd->gid.index, &g))
        return NULL;

    uint32_t w = (uint32_t)(g.width + d->bold) * d->scale, h = (uint32_t)d->data.hdr->height * d->scale;
    if (gd->req_raw_bitmap) {
        /* Packed A8, stride == box_w. Valid until the next request. */
        if (d->scratch_size < (size_t)w * h)
            return NULL;
        render_a8(d, &g, d->scratch, w);
        return d->scratch;
    }

    if (!draw_buf || draw_buf->header.w < w || draw_buf->header.h < h)
        return NULL;
    render_a8(d, &g, draw_buf->data, draw_buf->header.stride);
    lv_draw_buf_flush_cache(draw_buf, NULL);
    return draw_buf;
}

lv_font_t *prime_unifont_create(const void *data, size_t size, unsigned scale,
                                const lv_font_t *fallback)
{
    return prime_unifont_create_ex(data, size, scale, 0, fallback);
}

lv_font_t *prime_unifont_create_ex(const void *data, size_t size, unsigned scale, unsigned flags,
                                   const lv_font_t *fallback)
{
    unifont_dsc_t *d;
    lv_font_t *font;

    if (scale < 1 || scale > 8)
        return NULL;
    d = lv_malloc_zeroed(sizeof(*d));
    font = lv_malloc_zeroed(sizeof(*font));
    if (!d || !font)
        goto fail;
    if (prime_unifont_open(&d->data, data, size) != PRIME_OK) {
        LV_LOG_WARN("unifont: invalid font data");
        goto fail;
    }
    d->scale = scale;
    d->bold = (flags & PRIME_UNIFONT_BOLD) ? 1 : 0;
    d->scratch_size = (size_t)(32 + d->bold) * scale * d->data.hdr->height * scale;
    d->scratch = lv_malloc(d->scratch_size);
    if (!d->scratch)
        goto fail;

    int32_t h = (int32_t)d->data.hdr->height * (int32_t)scale;
    font->dsc = d;
    font->get_glyph_dsc = get_glyph_dsc;
    font->get_glyph_bitmap = get_glyph_bitmap;
    font->release_glyph = NULL;
    font->line_height = h;
    font->base_line = (int32_t)d->data.hdr->descent * (int32_t)scale;
    font->cap_height = 10 * (int32_t)scale;
    font->x_height = 7 * (int32_t)scale;
    font->subpx = LV_FONT_SUBPX_NONE;
    font->kerning = LV_FONT_KERNING_NONE;
    font->static_bitmap = 0;
    font->underline_position = (int8_t)(-1 * (int32_t)scale);
    font->underline_thickness = (int8_t)scale;
    font->fallback = fallback;
    return font;

fail:
    if (d)
        lv_free(d->scratch);
    lv_free(d);
    lv_free(font);
    return NULL;
}

void prime_unifont_destroy(lv_font_t *font)
{
    if (!font)
        return;
    unifont_dsc_t *d = (unifont_dsc_t *)font->dsc;
    if (d)
        lv_free(d->scratch);
    lv_free(d);
    lv_free(font);
}

const char *prime_unifont_info(const lv_font_t *font)
{
    const unifont_dsc_t *d = font->dsc;
    return d->data.info;
}

#endif /* PRIME_UNIFONT_LVGL */
