/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Markdown renderer widget (plan.md §8.2): MD4C (prime_md.h) and native
 * LVGL widgets, no HTML. A scrollable column with one child per top-level
 * block:
 *
 *   paragraphs, headings  lv_spangroup (one span per styled run)
 *   code blocks           lv_label on a shaded box, lines wrapped
 *   tables                grid of spangroup cells, column widths fitted to
 *                         the available width (text wraps inside cells)
 *   lists, quotes, admonitions, footnotes   nested flex containers
 *
 * Fonts: headings use the large fonts, code a monospace one when given.
 * With Unifont, the large fonts are integer-scaled and bold is faked
 * (prime_unifont_create_ex); italics are always a color (Unifont and Noto
 * Sans CJK have no italics).
 *
 * Updates re-parse the whole source (no incremental parsing) but keep the
 * widgets of top-level blocks that did not change, so streaming with
 * prime_markdown_append_text() only rebuilds the last blocks.
 */
#ifndef PRIME_MARKDOWN_H
#define PRIME_MARKDOWN_H

#include "lvgl.h"
#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_markdown_fonts {
    const lv_font_t *regular; /* body text */
    const lv_font_t *bold;    /* strong, h3-h6, table headers */
    const lv_font_t *h1;      /* large bold */
    const lv_font_t *h2;      /* large */
    const lv_font_t *code;    /* code blocks and spans (monospace); NULL: regular */
} prime_markdown_fonts_t;

lv_obj_t *prime_markdown_create(lv_obj_t *parent);

/* Fonts must stay valid while the widget uses them. NULL members fall back
 * to the widget's text_font. Rebuilds the content. */
void prime_markdown_set_fonts(lv_obj_t *obj, const prime_markdown_fonts_t *fonts);

/* Replace / extend / remove the source text (UTF-8). On PRIME_E_NOMEM the
 * widget keeps showing the previous content. */
prime_status_t prime_markdown_set_text(lv_obj_t *obj, const char *text, size_t len);
prime_status_t prime_markdown_append_text(lv_obj_t *obj, const char *text, size_t len);
void prime_markdown_clear(lv_obj_t *obj);

/* Number of top-level blocks, and how many of them the last update built. */
uint32_t prime_markdown_block_count(lv_obj_t *obj);
uint32_t prime_markdown_rebuilt_count(lv_obj_t *obj);

/* Scroll so that the block containing source byte offset `offset` is at
 * the top (raw -> preview keeps the caret's place). */
void prime_markdown_scroll_to_source(lv_obj_t *obj, size_t offset);

/* Scrolling keys: Up/Down, PageUp/PageDown, Space / Shift+Space,
 * (Ctrl+)Home/End. Returns true if the key was used. */
bool prime_markdown_handle_key(lv_obj_t *obj, const prime_key_event_t *ev);

#ifdef __cplusplus
}
#endif

#endif
