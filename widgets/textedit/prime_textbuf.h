/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Text buffer of the PRIME editor widget (plan.md §8.1): a gap buffer of
 * UTF-8 bytes with a line index and undo / redo. No LVGL dependency, so it
 * is unit-tested on the host (tests/test_textbuf.c).
 *
 * Positions are byte offsets. Lines are separated by '\n' (files with CRLF
 * are converted when loaded, see prime_textcodec.h). Invalid UTF-8 bytes
 * are kept as they are; cursor movement steps over them one byte at a time.
 */
#ifndef PRIME_TEXTBUF_H
#define PRIME_TEXTBUF_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_textbuf_op prime_textbuf_op_t;

typedef struct prime_textbuf {
    char *buf;           /* text = buf[0, gap_start) + buf[gap_end, cap) */
    size_t gap_start, gap_end, cap;
    size_t *lines;       /* start offset of each line; lines[0] == 0 */
    size_t line_count, line_cap;

    prime_textbuf_op_t *ops; /* undo history; [0, op_pos) can be undone */
    size_t op_count, op_cap, op_pos;
    uint32_t group;      /* group of the next edit */
    bool group_open;     /* next edit may merge into the last op */
    uint32_t serial;     /* last serial number handed out */
    uint32_t saved;      /* serial of the top op when last saved (0 = empty) */
} prime_textbuf_t;

void prime_textbuf_init(prime_textbuf_t *tb);
void prime_textbuf_free(prime_textbuf_t *tb);

/* Replace all text; clears the undo history and the modified state. */
bool prime_textbuf_set(prime_textbuf_t *tb, const char *text, size_t len);

size_t prime_textbuf_length(const prime_textbuf_t *tb);
unsigned char prime_textbuf_byte(const prime_textbuf_t *tb, size_t pos);
/* Copy [start, end) to out (no NUL added). Returns the byte count. */
size_t prime_textbuf_copy(const prime_textbuf_t *tb, size_t start, size_t end, char *out);
/* malloc()ed, NUL-terminated copy of [start, end). */
char *prime_textbuf_dup(const prime_textbuf_t *tb, size_t start, size_t end, size_t *len);
/* Move the gap to the end and return the text as one block (not NUL-terminated). */
const char *prime_textbuf_contiguous(prime_textbuf_t *tb);

/* Edits; recorded for undo. */
bool prime_textbuf_insert(prime_textbuf_t *tb, size_t pos, const char *text, size_t len);
bool prime_textbuf_delete(prime_textbuf_t *tb, size_t start, size_t end);

/*
 * Undo grouping. Every edit joins the current group; prime_textbuf_break()
 * starts a new group for the next edit. Consecutive edits of one group
 * that continue each other (typing, Backspace, Delete) are merged into one
 * step, so the editor calls break() before every user action except plain
 * typing.
 */
void prime_textbuf_break(prime_textbuf_t *tb);

/* Undo / redo one group. *cursor receives a sensible caret position. */
bool prime_textbuf_undo(prime_textbuf_t *tb, size_t *cursor);
bool prime_textbuf_redo(prime_textbuf_t *tb, size_t *cursor);
bool prime_textbuf_can_undo(const prime_textbuf_t *tb);
bool prime_textbuf_can_redo(const prime_textbuf_t *tb);

/* Modified since set() / mark_saved(), taking undo into account. */
bool prime_textbuf_modified(const prime_textbuf_t *tb);
void prime_textbuf_mark_saved(prime_textbuf_t *tb);

/* Lines. */
size_t prime_textbuf_line_count(const prime_textbuf_t *tb);
size_t prime_textbuf_line_start(const prime_textbuf_t *tb, size_t line);
/* End of the line's text, before its '\n'. */
size_t prime_textbuf_line_end(const prime_textbuf_t *tb, size_t line);
size_t prime_textbuf_line_of(const prime_textbuf_t *tb, size_t pos);

/* Code point stepping and decoding. */
size_t prime_textbuf_next(const prime_textbuf_t *tb, size_t pos);
size_t prime_textbuf_prev(const prime_textbuf_t *tb, size_t pos);
uint32_t prime_textbuf_char(const prime_textbuf_t *tb, size_t pos);
/* Word movement (Ctrl+Left / Ctrl+Right). */
size_t prime_textbuf_word_left(const prime_textbuf_t *tb, size_t pos);
size_t prime_textbuf_word_right(const prime_textbuf_t *tb, size_t pos);

/*
 * Find needle starting at from (forward) or ending before from (backward).
 * ASCII letters compare case-insensitively when fold is set. Wraps around.
 * Returns the match position or SIZE_MAX.
 */
size_t prime_textbuf_find(prime_textbuf_t *tb, size_t from, const char *needle, size_t len,
                          bool forward, bool fold);

#ifdef __cplusplus
}
#endif

#endif
