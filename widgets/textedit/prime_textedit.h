/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PRIME text editor widget (plan.md §8.1). Replaces lv_textarea, which
 * keeps the whole text in one label and cannot underline IME segments.
 *
 * - Text in a gap buffer (prime_textbuf.h); only visible lines are drawn.
 * - No line wrapping: long lines scroll horizontally.
 * - Keys arrive as prime_key_event_t through prime_textedit_handle_key()
 *   (not LV_EVENT_KEY, which has no modifiers), after the IME has had its
 *   turn. Mouse / tablet: click to place the caret, drag to select.
 * - IME preedit is drawn inline at the caret with segment underlines; the
 *   candidate window is a separate widget (widgets/ime).
 *
 * Events sent to the object:
 *   LV_EVENT_VALUE_CHANGED  text, caret or selection changed
 *   LV_EVENT_READY          Enter in single-line mode
 *   LV_EVENT_PRESSED        (LVGL) pointer press; the IME glue commits then
 *
 * The font and colors come from the object's style (text_font, text_color,
 * bg_color); the selection uses the theme's primary color.
 */
#ifndef PRIME_TEXTEDIT_H
#define PRIME_TEXTEDIT_H

#include "lvgl.h"
#include "prime_ime.h"
#include "prime_textbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t *prime_textedit_create(lv_obj_t *parent);

void prime_textedit_set_single_line(lv_obj_t *obj, bool en);
void prime_textedit_set_line_numbers(lv_obj_t *obj, bool en);
void prime_textedit_set_tab_width(lv_obj_t *obj, unsigned spaces);
/* Draw the caret (and blink it). The application marks the editor that
 * receives keys as active. */
void prime_textedit_set_active(lv_obj_t *obj, bool active);

/* Replace the text (clears undo, the caret goes to the start). */
bool prime_textedit_set_text(lv_obj_t *obj, const char *text, size_t len);
/* malloc()ed, NUL-terminated copy of the text. */
char *prime_textedit_get_text(lv_obj_t *obj, size_t *len);
prime_textbuf_t *prime_textedit_buffer(lv_obj_t *obj);

bool prime_textedit_modified(lv_obj_t *obj);
void prime_textedit_mark_saved(lv_obj_t *obj);

/* Insert at the caret, replacing the selection (typing, IME commits). */
bool prime_textedit_insert(lv_obj_t *obj, const char *text, size_t len);

/*
 * Editing keys: characters, Enter, Tab, Backspace, Delete, arrows (with
 * Shift: select; Ctrl: by word / document), Home, End, PageUp/Down,
 * Ctrl+A/C/X/V/Z/Y, Ctrl+Shift+Z. Returns true if the key was used.
 */
bool prime_textedit_handle_key(lv_obj_t *obj, const prime_key_event_t *ev);

/* Edit commands. */
void prime_textedit_select_all(lv_obj_t *obj);
bool prime_textedit_copy(lv_obj_t *obj);
bool prime_textedit_cut(lv_obj_t *obj);
bool prime_textedit_paste(lv_obj_t *obj);
bool prime_textedit_undo(lv_obj_t *obj);
bool prime_textedit_redo(lv_obj_t *obj);

/* Caret and selection (byte offsets). */
size_t prime_textedit_get_cursor(lv_obj_t *obj);
void prime_textedit_set_cursor(lv_obj_t *obj, size_t pos, bool extend);
bool prime_textedit_get_selection(lv_obj_t *obj, size_t *start, size_t *end);
void prime_textedit_select(lv_obj_t *obj, size_t start, size_t end);
/* 0-based line and column (in characters) of the caret. */
void prime_textedit_get_line_col(lv_obj_t *obj, size_t *line, size_t *col);
void prime_textedit_goto_line(lv_obj_t *obj, size_t line);

/*
 * Find and select the next / previous match from the caret (wraps around).
 * ASCII case-insensitive. Returns false if there is none.
 */
bool prime_textedit_find(lv_obj_t *obj, const char *needle, size_t len, bool forward);

/*
 * IME preedit shown at the caret: text, segments (byte ranges within the
 * preedit) and the caret inside the preedit. len == 0 removes it.
 */
void prime_textedit_set_preedit(lv_obj_t *obj, const char *text, size_t len,
                                const prime_segment_t *segs, uint32_t nseg, uint32_t caret);

/*
 * Screen area of the preedit (or of the caret when there is none) on its
 * line: where the candidate window is anchored.
 */
void prime_textedit_get_anchor(lv_obj_t *obj, lv_area_t *area);

/*
 * Called when the pointer is pressed, before the caret moves: the IME glue
 * commits the composition there so it lands at the old caret position.
 */
void prime_textedit_set_before_click(lv_obj_t *obj, void (*cb)(lv_obj_t *obj, void *user),
                                     void *user);

/* Height of one line including padding (for single-line editors). */
int32_t prime_textedit_line_height(lv_obj_t *obj);

#ifdef __cplusplus
}
#endif

#endif
