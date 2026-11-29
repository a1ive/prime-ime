/* SPDX-License-Identifier: MPL-2.0 */
/* Gap buffer, line index and undo history: see prime_textbuf.h. */
#include <stdlib.h>
#include <string.h>

#include "prime_textbuf.h"
#include "prime_utf8.h"

struct prime_textbuf_op {
    bool insert;
    uint32_t group;
    uint32_t serial;
    size_t pos;
    char *text;
    size_t len, cap;
};

void prime_textbuf_init(prime_textbuf_t *tb)
{
    memset(tb, 0, sizeof(*tb));
    tb->group = 1;
}

static void free_ops(prime_textbuf_t *tb, size_t from)
{
    for (size_t i = from; i < tb->op_count; i++)
        free(tb->ops[i].text);
    tb->op_count = from;
    if (tb->op_pos > from)
        tb->op_pos = from;
}

void prime_textbuf_free(prime_textbuf_t *tb)
{
    free_ops(tb, 0);
    free(tb->ops);
    free(tb->buf);
    free(tb->lines);
    memset(tb, 0, sizeof(*tb));
}

size_t prime_textbuf_length(const prime_textbuf_t *tb)
{
    return tb->cap - (tb->gap_end - tb->gap_start);
}

unsigned char prime_textbuf_byte(const prime_textbuf_t *tb, size_t pos)
{
    if (pos >= prime_textbuf_length(tb))
        return 0;
    return (unsigned char)(pos < tb->gap_start ? tb->buf[pos]
                                               : tb->buf[pos + tb->gap_end - tb->gap_start]);
}

size_t prime_textbuf_copy(const prime_textbuf_t *tb, size_t start, size_t end, char *out)
{
    size_t len = prime_textbuf_length(tb);
    if (end > len)
        end = len;
    if (start >= end)
        return 0;
    size_t n = 0;
    if (start < tb->gap_start) {
        size_t e = end < tb->gap_start ? end : tb->gap_start;
        memcpy(out, tb->buf + start, e - start);
        n = e - start;
        start = e;
    }
    if (start < end) {
        memcpy(out + n, tb->buf + start + (tb->gap_end - tb->gap_start), end - start);
        n += end - start;
    }
    return n;
}

char *prime_textbuf_dup(const prime_textbuf_t *tb, size_t start, size_t end, size_t *len)
{
    size_t total = prime_textbuf_length(tb);
    if (end > total)
        end = total;
    if (start > end)
        start = end;
    char *p = malloc(end - start + 1);
    if (!p)
        return NULL;
    size_t n = prime_textbuf_copy(tb, start, end, p);
    p[n] = '\0';
    if (len)
        *len = n;
    return p;
}

static void move_gap(prime_textbuf_t *tb, size_t pos)
{
    if (pos < tb->gap_start) {
        size_t n = tb->gap_start - pos;
        memmove(tb->buf + tb->gap_end - n, tb->buf + pos, n);
        tb->gap_start -= n;
        tb->gap_end -= n;
    } else if (pos > tb->gap_start) {
        size_t n = pos - tb->gap_start;
        memmove(tb->buf + tb->gap_start, tb->buf + tb->gap_end, n);
        tb->gap_start += n;
        tb->gap_end += n;
    }
}

static bool ensure_gap(prime_textbuf_t *tb, size_t need)
{
    if (tb->gap_end - tb->gap_start >= need)
        return true;
    size_t tail = tb->cap - tb->gap_end;
    size_t cap = tb->cap ? tb->cap * 2 : 4096;
    if (cap < tb->cap + need + 1024)
        cap = tb->cap + need + 1024;
    char *p = realloc(tb->buf, cap);
    if (!p)
        return false;
    memmove(p + cap - tail, p + tb->gap_end, tail);
    tb->buf = p;
    tb->gap_end = cap - tail;
    tb->cap = cap;
    return true;
}

const char *prime_textbuf_contiguous(prime_textbuf_t *tb)
{
    move_gap(tb, prime_textbuf_length(tb));
    return tb->buf ? tb->buf : "";
}

/* ---------------------------------------------------------------- lines */

size_t prime_textbuf_line_count(const prime_textbuf_t *tb)
{
    return tb->line_count ? tb->line_count : 1;
}

size_t prime_textbuf_line_start(const prime_textbuf_t *tb, size_t line)
{
    if (line >= tb->line_count)
        return line == 0 ? 0 : prime_textbuf_length(tb);
    return tb->lines[line];
}

size_t prime_textbuf_line_end(const prime_textbuf_t *tb, size_t line)
{
    if (line + 1 < tb->line_count)
        return tb->lines[line + 1] - 1;
    return prime_textbuf_length(tb);
}

size_t prime_textbuf_line_of(const prime_textbuf_t *tb, size_t pos)
{
    size_t lo = 0, hi = tb->line_count;
    if (hi == 0)
        return 0;
    /* Largest i with lines[i] <= pos. */
    while (hi - lo > 1) {
        size_t mid = lo + (hi - lo) / 2;
        if (tb->lines[mid] <= pos)
            lo = mid;
        else
            hi = mid;
    }
    return lo;
}

static bool ensure_lines(prime_textbuf_t *tb, size_t n)
{
    if (n <= tb->line_cap)
        return true;
    size_t cap = tb->line_cap ? tb->line_cap * 2 : 256;
    while (cap < n)
        cap *= 2;
    size_t *p = realloc(tb->lines, cap * sizeof(*p));
    if (!p)
        return false;
    tb->lines = p;
    tb->line_cap = cap;
    return true;
}

/* ------------------------------------------------------------ raw edits */

static bool raw_insert(prime_textbuf_t *tb, size_t pos, const char *text, size_t len)
{
    size_t nl = 0;
    for (size_t i = 0; i < len; i++)
        nl += text[i] == '\n';
    if (!ensure_gap(tb, len) || !ensure_lines(tb, prime_textbuf_line_count(tb) + nl))
        return false;
    if (tb->line_count == 0) {
        tb->lines[0] = 0;
        tb->line_count = 1;
    }
    move_gap(tb, pos);
    memcpy(tb->buf + pos, text, len);
    tb->gap_start += len;

    size_t l = prime_textbuf_line_of(tb, pos);
    for (size_t i = l + 1; i < tb->line_count; i++)
        tb->lines[i] += len;
    if (nl) {
        memmove(tb->lines + l + 1 + nl, tb->lines + l + 1,
                (tb->line_count - l - 1) * sizeof(size_t));
        size_t k = l + 1;
        for (size_t i = 0; i < len; i++) {
            if (text[i] == '\n')
                tb->lines[k++] = pos + i + 1;
        }
        tb->line_count += nl;
    }
    return true;
}

static void raw_delete(prime_textbuf_t *tb, size_t start, size_t end)
{
    size_t n = end - start;
    size_t l = prime_textbuf_line_of(tb, start);
    size_t j = l + 1;
    while (j < tb->line_count && tb->lines[j] <= end)
        j++;
    memmove(tb->lines + l + 1, tb->lines + j, (tb->line_count - j) * sizeof(size_t));
    tb->line_count -= j - l - 1;
    for (size_t i = l + 1; i < tb->line_count; i++)
        tb->lines[i] -= n;

    move_gap(tb, start);
    tb->gap_end += n;
}

bool prime_textbuf_set(prime_textbuf_t *tb, const char *text, size_t len)
{
    free_ops(tb, 0);
    tb->gap_start = 0;
    tb->gap_end = tb->cap;
    tb->line_count = 0;
    if (!ensure_lines(tb, 1))
        return false;
    tb->lines[0] = 0;
    tb->line_count = 1;
    bool ok = raw_insert(tb, 0, text, len);
    tb->saved = 0;
    prime_textbuf_break(tb);
    return ok;
}

/* ----------------------------------------------------------------- undo */

static bool op_reserve(prime_textbuf_op_t *op, size_t need)
{
    if (need <= op->cap)
        return true;
    size_t cap = op->cap ? op->cap * 2 : 32;
    while (cap < need)
        cap *= 2;
    char *p = realloc(op->text, cap);
    if (!p)
        return false;
    op->text = p;
    op->cap = cap;
    return true;
}

static prime_textbuf_op_t *mergeable_top(prime_textbuf_t *tb, bool insert)
{
    if (!tb->group_open || tb->op_pos == 0 || tb->op_pos != tb->op_count)
        return NULL;
    prime_textbuf_op_t *top = &tb->ops[tb->op_pos - 1];
    return (top->group == tb->group && top->insert == insert) ? top : NULL;
}

static bool record(prime_textbuf_t *tb, bool insert, size_t pos, const char *text, size_t len)
{
    prime_textbuf_op_t *top = mergeable_top(tb, insert);
    if (top) {
        if (insert && pos == top->pos + top->len) {
            if (!op_reserve(top, top->len + len))
                return false;
            memcpy(top->text + top->len, text, len);
            top->len += len;
            top->serial = ++tb->serial;
            return true;
        }
        if (!insert && pos + len == top->pos) { /* Backspace */
            if (!op_reserve(top, top->len + len))
                return false;
            memmove(top->text + len, top->text, top->len);
            memcpy(top->text, text, len);
            top->len += len;
            top->pos = pos;
            top->serial = ++tb->serial;
            return true;
        }
        if (!insert && pos == top->pos) { /* Delete */
            if (!op_reserve(top, top->len + len))
                return false;
            memcpy(top->text + top->len, text, len);
            top->len += len;
            top->serial = ++tb->serial;
            return true;
        }
    }
    free_ops(tb, tb->op_pos); /* drop the redo tail */
    if (tb->op_count == tb->op_cap) {
        size_t cap = tb->op_cap ? tb->op_cap * 2 : 64;
        prime_textbuf_op_t *p = realloc(tb->ops, cap * sizeof(*p));
        if (!p)
            return false;
        tb->ops = p;
        tb->op_cap = cap;
    }
    prime_textbuf_op_t *op = &tb->ops[tb->op_count];
    memset(op, 0, sizeof(*op));
    if (!op_reserve(op, len ? len : 1))
        return false;
    memcpy(op->text, text, len);
    op->len = len;
    op->insert = insert;
    op->pos = pos;
    op->group = tb->group;
    op->serial = ++tb->serial;
    tb->op_count++;
    tb->op_pos = tb->op_count;
    tb->group_open = true;
    return true;
}

bool prime_textbuf_insert(prime_textbuf_t *tb, size_t pos, const char *text, size_t len)
{
    if (pos > prime_textbuf_length(tb))
        return false;
    if (len == 0)
        return true;
    if (!record(tb, true, pos, text, len))
        return false;
    if (!raw_insert(tb, pos, text, len)) {
        /* Keep the history consistent with the text. */
        prime_textbuf_op_t *top = &tb->ops[tb->op_pos - 1];
        top->len -= len;
        if (top->len == 0)
            free_ops(tb, tb->op_pos - 1);
        return false;
    }
    return true;
}

bool prime_textbuf_delete(prime_textbuf_t *tb, size_t start, size_t end)
{
    size_t total = prime_textbuf_length(tb);
    if (end > total)
        end = total;
    if (start >= end)
        return true;
    char *text = prime_textbuf_dup(tb, start, end, NULL);
    if (!text)
        return false;
    bool ok = record(tb, false, start, text, end - start);
    free(text);
    if (!ok)
        return false;
    raw_delete(tb, start, end);
    return true;
}

void prime_textbuf_break(prime_textbuf_t *tb)
{
    if (tb->group_open)
        tb->group++;
    tb->group_open = false;
}

bool prime_textbuf_undo(prime_textbuf_t *tb, size_t *cursor)
{
    if (tb->op_pos == 0)
        return false;
    uint32_t g = tb->ops[tb->op_pos - 1].group;
    while (tb->op_pos > 0 && tb->ops[tb->op_pos - 1].group == g) {
        prime_textbuf_op_t *op = &tb->ops[--tb->op_pos];
        if (op->insert) {
            raw_delete(tb, op->pos, op->pos + op->len);
            *cursor = op->pos;
        } else {
            raw_insert(tb, op->pos, op->text, op->len);
            *cursor = op->pos + op->len;
        }
    }
    tb->group_open = false;
    tb->group++;
    return true;
}

bool prime_textbuf_redo(prime_textbuf_t *tb, size_t *cursor)
{
    if (tb->op_pos == tb->op_count)
        return false;
    uint32_t g = tb->ops[tb->op_pos].group;
    while (tb->op_pos < tb->op_count && tb->ops[tb->op_pos].group == g) {
        prime_textbuf_op_t *op = &tb->ops[tb->op_pos++];
        if (op->insert) {
            raw_insert(tb, op->pos, op->text, op->len);
            *cursor = op->pos + op->len;
        } else {
            raw_delete(tb, op->pos, op->pos + op->len);
            *cursor = op->pos;
        }
    }
    tb->group_open = false;
    tb->group++;
    return true;
}

bool prime_textbuf_can_undo(const prime_textbuf_t *tb)
{
    return tb->op_pos > 0;
}

bool prime_textbuf_can_redo(const prime_textbuf_t *tb)
{
    return tb->op_pos < tb->op_count;
}

static uint32_t top_serial(const prime_textbuf_t *tb)
{
    return tb->op_pos ? tb->ops[tb->op_pos - 1].serial : 0;
}

bool prime_textbuf_modified(const prime_textbuf_t *tb)
{
    return top_serial(tb) != tb->saved;
}

void prime_textbuf_mark_saved(prime_textbuf_t *tb)
{
    tb->saved = top_serial(tb);
    prime_textbuf_break(tb);
}

/* ----------------------------------------------------------- characters */

uint32_t prime_textbuf_char(const prime_textbuf_t *tb, size_t pos)
{
    char u[4];
    size_t n = prime_textbuf_copy(tb, pos, pos + 4, u);
    uint32_t cp = 0;
    if (n)
        prime_utf8_decode(u, n, &cp);
    return cp;
}

size_t prime_textbuf_next(const prime_textbuf_t *tb, size_t pos)
{
    char u[4];
    size_t n = prime_textbuf_copy(tb, pos, pos + 4, u);
    uint32_t cp;
    return n ? pos + prime_utf8_decode(u, n, &cp) : pos;
}

size_t prime_textbuf_prev(const prime_textbuf_t *tb, size_t pos)
{
    if (pos == 0)
        return 0;
    size_t p = pos - 1;
    while (p > 0 && pos - p < 4 && (prime_textbuf_byte(tb, p) & 0xc0) == 0x80)
        p--;
    /* Accept the lead byte only if it decodes to exactly [p, pos). */
    return prime_textbuf_next(tb, p) == pos ? p : pos - 1;
}

enum { CLS_SPACE, CLS_WORD, CLS_PUNCT, CLS_NL };

static int char_class(uint32_t c)
{
    if (c == '\n')
        return CLS_NL;
    if (c == ' ' || c == '\t' || c == 0x3000)
        return CLS_SPACE;
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
        return CLS_WORD;
    if (c < 0x80 || (c >= 0x3000 && c <= 0x303f) || (c >= 0xff00 && c <= 0xff0f))
        return CLS_PUNCT;
    return CLS_WORD;
}

size_t prime_textbuf_word_right(const prime_textbuf_t *tb, size_t pos)
{
    size_t len = prime_textbuf_length(tb);
    if (pos >= len)
        return len;
    int cls = char_class(prime_textbuf_char(tb, pos));
    if (cls == CLS_NL)
        return pos + 1;
    if (cls != CLS_SPACE) {
        while (pos < len && char_class(prime_textbuf_char(tb, pos)) == cls)
            pos = prime_textbuf_next(tb, pos);
    }
    while (pos < len && char_class(prime_textbuf_char(tb, pos)) == CLS_SPACE)
        pos = prime_textbuf_next(tb, pos);
    return pos;
}

size_t prime_textbuf_word_left(const prime_textbuf_t *tb, size_t pos)
{
    while (pos > 0) {
        size_t p = prime_textbuf_prev(tb, pos);
        if (char_class(prime_textbuf_char(tb, p)) != CLS_SPACE)
            break;
        pos = p;
    }
    if (pos == 0)
        return 0;
    size_t p = prime_textbuf_prev(tb, pos);
    int cls = char_class(prime_textbuf_char(tb, p));
    if (cls == CLS_NL)
        return p;
    while (pos > 0) {
        p = prime_textbuf_prev(tb, pos);
        if (char_class(prime_textbuf_char(tb, p)) != cls)
            break;
        pos = p;
    }
    return pos;
}

/* ----------------------------------------------------------------- find */

static unsigned char fold_ascii(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
}

static bool match_at(const char *t, size_t pos, const char *n, size_t len, bool fold)
{
    for (size_t i = 0; i < len; i++) {
        unsigned char a = (unsigned char)t[pos + i], b = (unsigned char)n[i];
        if (fold ? fold_ascii(a) != fold_ascii(b) : a != b)
            return false;
    }
    return true;
}

size_t prime_textbuf_find(prime_textbuf_t *tb, size_t from, const char *needle, size_t len,
                          bool forward, bool fold)
{
    size_t total = prime_textbuf_length(tb);
    if (len == 0 || len > total)
        return SIZE_MAX;
    const char *t = prime_textbuf_contiguous(tb);
    size_t last = total - len; /* last possible match start */
    if (from > total)
        from = total;
    if (forward) {
        for (size_t i = from; i <= last; i++) {
            if (match_at(t, i, needle, len, fold))
                return i;
        }
        for (size_t i = 0; i < from && i <= last; i++) {
            if (match_at(t, i, needle, len, fold))
                return i;
        }
    } else {
        for (size_t i = from < last + 1 ? from : last + 1; i-- > 0;) {
            if (match_at(t, i, needle, len, fold))
                return i;
        }
        for (size_t i = last + 1; i-- > from;) {
            if (match_at(t, i, needle, len, fold))
                return i;
        }
    }
    return SIZE_MAX;
}
