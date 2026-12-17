/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_md.h"

#include <stdlib.h>
#include <string.h>

#include "entity.h"
#include "md4c.h"
#include "prime_utf8.h"

#define MD_FLAGS (MD_DIALECT_GITHUB | MD_FLAG_NOHTML)
#define CODE_TAB 4

typedef struct {
    uint32_t node;
    uint32_t items;  /* LI children so far (ordered lists) */
    bool implicit;   /* paragraph opened for inline text in a container */
    bool flattened;  /* not represented by a node (THEAD, TBODY, too deep) */
} frame_t;

typedef struct {
    prime_md_doc_t *doc;
    const char *src;
    size_t src_len;
    frame_t *stack;
    uint32_t depth, stack_cap;
    uint32_t *last; /* last child of each node */
    uint32_t containers; /* real container frames on the stack */
    unsigned em, strong, code, link, del, image;
    bool head;
    bool softbr; /* soft break waiting for the next text of the block */
    uint32_t code_col;
    bool oom;
} builder_t;

/* ------------------------------------------------------------- storage --- */

static bool grow(void **p, uint32_t *cap, uint32_t need, size_t elem)
{
    if (need <= *cap)
        return true;
    uint64_t n = *cap ? (uint64_t)*cap * 2 : 64;
    while (n < need)
        n *= 2;
    if (n > UINT32_MAX / 2 || n * elem > SIZE_MAX / 2)
        return false;
    void *q = realloc(*p, (size_t)n * elem);
    if (!q)
        return false;
    *p = q;
    *cap = (uint32_t)n;
    return true;
}

static bool add_text(builder_t *b, const char *s, size_t n)
{
    prime_md_doc_t *d = b->doc;
    if (n > UINT32_MAX / 4 || (uint64_t)d->text_len + n + 1 > UINT32_MAX / 2) {
        b->oom = true;
        return false;
    }
    if (!grow((void **)&d->text, &d->text_cap, d->text_len + (uint32_t)n + 1, 1)) {
        b->oom = true;
        return false;
    }
    memcpy(d->text + d->text_len, s, n);
    d->text_len += (uint32_t)n;
    d->text[d->text_len] = '\0';
    return true;
}

static frame_t *top(builder_t *b)
{
    return &b->stack[b->depth - 1];
}

static prime_md_node_t *top_node(builder_t *b)
{
    return &b->doc->nodes[top(b)->node];
}

static bool is_text_block(unsigned kind)
{
    return kind == PRIME_MD_HEADING || kind == PRIME_MD_PARA || kind == PRIME_MD_CODE ||
           kind == PRIME_MD_CELL;
}

static bool is_container(unsigned kind)
{
    return kind == PRIME_MD_QUOTE || kind == PRIME_MD_ADMONITION || kind == PRIME_MD_UL ||
           kind == PRIME_MD_OL || kind == PRIME_MD_LI || kind == PRIME_MD_FOOTNOTES ||
           kind == PRIME_MD_FOOTNOTE;
}

static bool push(builder_t *b, uint32_t node, bool flattened)
{
    if (!grow((void **)&b->stack, &b->stack_cap, b->depth + 1, sizeof(frame_t))) {
        b->oom = true;
        return false;
    }
    frame_t *f = &b->stack[b->depth++];
    f->node = node;
    f->items = 0;
    f->implicit = false;
    f->flattened = flattened;
    if (!flattened && is_container(b->doc->nodes[node].kind))
        b->containers++;
    return true;
}

/* New node appended to the children of the top frame's node. */
static uint32_t new_node(builder_t *b, unsigned kind)
{
    prime_md_doc_t *d = b->doc;
    uint32_t cap = d->node_cap;
    if (!grow((void **)&d->nodes, &d->node_cap, d->nnode + 1, sizeof(prime_md_node_t))) {
        b->oom = true;
        return PRIME_MD_NONE;
    }
    if (d->node_cap != cap) {
        uint32_t *l = realloc(b->last, (size_t)d->node_cap * sizeof(uint32_t));
        if (!l) {
            b->oom = true;
            return PRIME_MD_NONE;
        }
        b->last = l;
    }
    uint32_t i = d->nnode++;
    prime_md_node_t *n = &d->nodes[i];
    memset(n, 0, sizeof(*n));
    n->kind = (uint8_t)kind;
    n->first_child = n->next = PRIME_MD_NONE;
    n->run = d->nrun;
    n->src = PRIME_MD_NONE;
    b->last[i] = PRIME_MD_NONE;
    if (b->depth) {
        uint32_t p = top(b)->node;
        if (b->last[p] == PRIME_MD_NONE)
            d->nodes[p].first_child = i;
        else
            d->nodes[b->last[p]].next = i;
        b->last[p] = i;
    }
    return i;
}

/* Close the text block on top of the stack (if any). */
static void finish_text(builder_t *b)
{
    prime_md_node_t *n = top_node(b);
    prime_md_doc_t *d = b->doc;

    b->softbr = false;
    if (!is_text_block(n->kind))
        return;
    n->nrun = d->nrun - n->run;
    if (n->kind == PRIME_MD_CODE) {
        /* Code text ends with '\n'; the block itself is the line break. */
        while (n->nrun) {
            prime_md_run_t *r = &d->runs[n->run + n->nrun - 1];
            while (r->len && d->text[r->text + r->len - 1] == '\n')
                r->len--;
            if (r->len)
                break;
            n->nrun--;
            d->nrun--;
        }
    }
}

static void pop(builder_t *b)
{
    frame_t *f = top(b);
    finish_text(b);
    if (!f->flattened && is_container(b->doc->nodes[f->node].kind))
        b->containers--;
    b->depth--;
}

static void pop_implicit(builder_t *b)
{
    if (b->depth > 1 && top(b)->implicit)
        pop(b);
}

static void set_src(builder_t *b, const char *p)
{
    if (!p || p < b->src || p >= b->src + b->src_len)
        return;
    uint32_t off = (uint32_t)(p - b->src);
    for (uint32_t i = b->depth; i-- > 0;) {
        prime_md_node_t *n = &b->doc->nodes[b->stack[i].node];
        if (n->src != PRIME_MD_NONE)
            break;
        n->src = off;
    }
}

/* ---------------------------------------------------------------- text --- */

static uint32_t style(const builder_t *b)
{
    return (b->em ? PRIME_MD_S_EM : 0) | (b->strong ? PRIME_MD_S_STRONG : 0) |
           (b->code ? PRIME_MD_S_CODE : 0) | (b->link ? PRIME_MD_S_LINK : 0) |
           (b->del ? PRIME_MD_S_DEL : 0) | (b->image ? PRIME_MD_S_IMAGE : 0);
}

/* The text block that receives inline text, opening a paragraph if the
 * text sits directly in a container (tight list items). */
static prime_md_node_t *text_block(builder_t *b)
{
    if (is_text_block(top_node(b)->kind))
        return top_node(b);
    uint32_t p = new_node(b, PRIME_MD_PARA);
    if (p == PRIME_MD_NONE || !push(b, p, false))
        return NULL;
    top(b)->implicit = true;
    return top_node(b);
}

/* Append s[0..n) as one run of the current block. */
static bool emit_raw(builder_t *b, prime_md_node_t *blk, const char *s, size_t n, uint32_t st)
{
    prime_md_doc_t *d = b->doc;
    if (!n)
        return true;
    uint32_t start = d->text_len;
    if (!add_text(b, s, n))
        return false;
    if (d->nrun > blk->run) {
        prime_md_run_t *r = &d->runs[d->nrun - 1];
        if (r->style == st && r->text + r->len == start) {
            r->len += (uint32_t)n;
            return true;
        }
    }
    if (!grow((void **)&d->runs, &d->run_cap, d->nrun + 1, sizeof(prime_md_run_t))) {
        b->oom = true;
        return false;
    }
    prime_md_run_t *r = &d->runs[d->nrun++];
    r->text = start;
    r->len = (uint32_t)n;
    r->style = st;
    return true;
}

static uint32_t first_cp(const char *s, size_t n)
{
    uint32_t cp = 0;
    prime_utf8_decode(s, n, &cp);
    return cp;
}

static uint32_t last_cp(const prime_md_doc_t *d, const prime_md_node_t *blk)
{
    if (d->nrun <= blk->run)
        return 0;
    const prime_md_run_t *r = &d->runs[d->nrun - 1];
    const char *t = d->text + r->text;
    size_t k = prime_utf8_prev_len(t, r->len);
    return k ? first_cp(t + r->len - k, k) : 0;
}

/* Inline text: tabs and stray newlines become spaces, a pending soft break
 * becomes a space unless both neighbors are wide characters. */
static bool emit(builder_t *b, const char *s, size_t n, uint32_t st, const char *src)
{
    prime_md_node_t *blk = text_block(b);
    if (!blk)
        return false;
    if (!n)
        return true;
    set_src(b, src);
    if (b->softbr) {
        b->softbr = false;
        if (!(prime_md_is_wide(last_cp(b->doc, blk)) && prime_md_is_wide(first_cp(s, n))) &&
            !emit_raw(b, blk, " ", 1, st))
            return false;
    }
    size_t i = 0;
    while (i < n) {
        size_t j = i;
        while (j < n && s[j] != '\t' && s[j] != '\n' && s[j] != '\r')
            j++;
        if (!emit_raw(b, blk, s + i, j - i, st))
            return false;
        if (j < n && !emit_raw(b, blk, " ", 1, st))
            return false;
        i = j + 1;
    }
    return true;
}

/* Code block text: verbatim, tabs expanded. */
static bool emit_code(builder_t *b, const char *s, size_t n)
{
    prime_md_node_t *blk = top_node(b);
    static const char spaces[CODE_TAB] = { ' ', ' ', ' ', ' ' };
    size_t i = 0;

    set_src(b, s);
    while (i < n) {
        size_t j = i;
        while (j < n && s[j] != '\t' && s[j] != '\n') {
            if (((unsigned char)s[j] & 0xc0) != 0x80)
                b->code_col++;
            j++;
        }
        if (!emit_raw(b, blk, s + i, j - i, 0))
            return false;
        if (j == n)
            break;
        if (s[j] == '\n') {
            b->code_col = 0;
            if (!emit_raw(b, blk, "\n", 1, 0))
                return false;
        } else {
            unsigned k = CODE_TAB - b->code_col % CODE_TAB;
            b->code_col += k;
            if (!emit_raw(b, blk, spaces, k, 0))
                return false;
        }
        i = j + 1;
    }
    return true;
}

static bool emit_cp(builder_t *b, uint32_t cp, const char *src)
{
    char u[4];
    size_t k = prime_utf8_encode(cp, u);
    if (!k)
        k = prime_utf8_encode(PRIME_UTF8_REPLACEMENT, u);
    return emit(b, u, k, style(b), src);
}

static bool emit_entity(builder_t *b, const char *s, size_t n)
{
    if (n >= 4 && s[1] == '#') {
        uint32_t cp = 0;
        bool hex = s[2] == 'x' || s[2] == 'X';
        for (size_t i = hex ? 3 : 2; i + 1 < n; i++) {
            unsigned c = (unsigned char)s[i], v;
            if (c >= '0' && c <= '9')
                v = c - '0';
            else if (hex && (c | 0x20) >= 'a' && (c | 0x20) <= 'f')
                v = (c | 0x20) - 'a' + 10;
            else
                return emit(b, s, n, style(b), s);
            cp = cp * (hex ? 16 : 10) + v;
            if (cp > 0x10ffff)
                cp = 0x110000; /* stays invalid */
        }
        if (cp == 0 || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
            cp = PRIME_UTF8_REPLACEMENT;
        return emit_cp(b, cp, s);
    }
    const ENTITY *e = entity_lookup(s, n);
    if (!e)
        return emit(b, s, n, style(b), s);
    if (!emit_cp(b, e->codepoints[0], s))
        return false;
    return !e->codepoints[1] || emit_cp(b, e->codepoints[1], s);
}

/* Copy an attribute's raw text (code language, admonition type). */
static void set_info(builder_t *b, uint32_t node, const MD_ATTRIBUTE *a)
{
    if (!a->size)
        return;
    uint32_t off = b->doc->text_len;
    if (!add_text(b, a->text, a->size))
        return;
    b->doc->nodes[node].info = off;
    b->doc->nodes[node].info_len = a->size;
}

/* ----------------------------------------------------------- callbacks --- */

static int enter_block_at(MD_BLOCKTYPE type, void *detail, builder_t *b, uint32_t source)
{
    unsigned kind;

    if (type == MD_BLOCK_DOC)
        return 0; /* the root frame is pushed by prime_md_parse() */
    pop_implicit(b);
    switch (type) {
    case MD_BLOCK_QUOTE: kind = PRIME_MD_QUOTE; break;
    case MD_BLOCK_ADMONITION: kind = PRIME_MD_ADMONITION; break;
    case MD_BLOCK_UL: kind = PRIME_MD_UL; break;
    case MD_BLOCK_OL: kind = PRIME_MD_OL; break;
    case MD_BLOCK_LI: kind = PRIME_MD_LI; break;
    case MD_BLOCK_HR: kind = PRIME_MD_HR; break;
    case MD_BLOCK_H: kind = PRIME_MD_HEADING; break;
    case MD_BLOCK_CODE: kind = PRIME_MD_CODE; break;
    case MD_BLOCK_TABLE: kind = PRIME_MD_TABLE; break;
    case MD_BLOCK_TR: kind = PRIME_MD_ROW; break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD: kind = PRIME_MD_CELL; break;
    case MD_BLOCK_FOOTNOTE_DEF_SECTION: kind = PRIME_MD_FOOTNOTES; break;
    case MD_BLOCK_FOOTNOTE_DEF: kind = PRIME_MD_FOOTNOTE; break;
    case MD_BLOCK_THEAD:
    case MD_BLOCK_TBODY:
        b->head = type == MD_BLOCK_THEAD;
        return push(b, top(b)->node, true) ? 0 : -1;
    default: /* P, HTML (disabled), BLANK (disabled) */
        kind = PRIME_MD_PARA;
        break;
    }
    if (is_container(kind) && b->containers >= PRIME_MD_MAX_DEPTH)
        return push(b, top(b)->node, true) ? 0 : -1;

    frame_t *parent = top(b);
    uint32_t pnode = parent->node;
    uint32_t i = new_node(b, kind);
    if (i == PRIME_MD_NONE)
        return -1;
    prime_md_node_t *n = &b->doc->nodes[i];
    n->src = source;
    switch (type) {
    case MD_BLOCK_UL:
    case MD_BLOCK_OL: {
        unsigned lv = 0;
        for (uint32_t k = 0; k < b->depth; k++) {
            unsigned pk = b->doc->nodes[b->stack[k].node].kind;
            if (!b->stack[k].flattened && (pk == PRIME_MD_UL || pk == PRIME_MD_OL))
                lv++;
        }
        n->level = (uint8_t)(lv > 255 ? 255 : lv);
        if (type == MD_BLOCK_UL) {
            if (((MD_BLOCK_UL_DETAIL *)detail)->is_tight)
                n->flags |= PRIME_MD_F_TIGHT;
        } else {
            const MD_BLOCK_OL_DETAIL *ol = detail;
            if (ol->is_tight)
                n->flags |= PRIME_MD_F_TIGHT;
            n->number = ol->start;
        }
        break;
    }
    case MD_BLOCK_LI: {
        const MD_BLOCK_LI_DETAIL *li = detail;
        if (b->doc->nodes[pnode].kind == PRIME_MD_OL)
            n->number = b->doc->nodes[pnode].number + parent->items;
        parent->items++;
        if (li->is_task) {
            n->flags |= PRIME_MD_F_TASK;
            if (li->task_mark == 'x' || li->task_mark == 'X')
                n->flags |= PRIME_MD_F_CHECKED;
        }
        break;
    }
    case MD_BLOCK_H:
        n->level = (uint8_t)((MD_BLOCK_H_DETAIL *)detail)->level;
        break;
    case MD_BLOCK_CODE:
        b->code_col = 0;
        set_info(b, i, &((MD_BLOCK_CODE_DETAIL *)detail)->lang);
        break;
    case MD_BLOCK_ADMONITION:
        set_info(b, i, &((MD_BLOCK_ADMONITION_DETAIL *)detail)->type);
        break;
    case MD_BLOCK_TABLE:
        n->number = ((MD_BLOCK_TABLE_DETAIL *)detail)->col_count;
        break;
    case MD_BLOCK_TR:
        if (b->head)
            n->flags |= PRIME_MD_F_HEADER;
        break;
    case MD_BLOCK_TH:
    case MD_BLOCK_TD:
        n->align = (uint8_t)((MD_BLOCK_TD_DETAIL *)detail)->align;
        if (type == MD_BLOCK_TH)
            n->flags |= PRIME_MD_F_HEADER;
        break;
    case MD_BLOCK_FOOTNOTE_DEF:
        n->number = ((MD_BLOCK_FOOTNOTE_DEF_DETAIL *)detail)->id;
        break;
    default:
        break;
    }
    if (b->oom)
        return -1;
    return push(b, i, false) ? 0 : -1;
}

static int enter_block(MD_BLOCKTYPE type, void *detail, void *user)
{
    return enter_block_at(type, detail, user, PRIME_MD_NONE);
}

/* Called by the MD4C source hook for leaf blocks and container openers. */
int prime_md4c_enter_block(MD_BLOCKTYPE type, void *detail, void *user, MD_OFFSET source)
{
    builder_t *b = user;
    if (source >= b->src_len)
        return enter_block(type, detail, user);
    while (source && b->src[source - 1] != '\n' && b->src[source - 1] != '\r')
        source--;
    return enter_block_at(type, detail, b, source);
}

static int leave_block(MD_BLOCKTYPE type, void *detail, void *user)
{
    builder_t *b = user;
    (void)detail;
    if (type == MD_BLOCK_DOC)
        return 0;
    pop_implicit(b);
    if (type == MD_BLOCK_THEAD)
        b->head = false;
    if (b->depth > 1)
        pop(b);
    return 0;
}

static int enter_span(MD_SPANTYPE type, void *detail, void *user)
{
    builder_t *b = user;
    switch (type) {
    case MD_SPAN_EM: b->em++; break;
    case MD_SPAN_STRONG: b->strong++; break;
    case MD_SPAN_CODE: b->code++; break;
    case MD_SPAN_A: b->link++; break;
    case MD_SPAN_DEL: b->del++; break;
    case MD_SPAN_IMG:
        b->image++;
        return emit(b, "[", 1, style(b), NULL) ? 0 : -1;
    case MD_SPAN_FOOTNOTE_REF: {
        char buf[16];
        unsigned id = ((MD_SPAN_FOOTNOTE_REF_DETAIL *)detail)->id, k = sizeof(buf);
        buf[--k] = ']';
        do {
            buf[--k] = (char)('0' + id % 10);
            id /= 10;
        } while (id && k > 1);
        buf[--k] = '[';
        return emit(b, buf + k, sizeof(buf) - k, style(b) | PRIME_MD_S_NOTE, NULL) ? 0 : -1;
    }
    default:
        break;
    }
    return 0;
}

static int leave_span(MD_SPANTYPE type, void *detail, void *user)
{
    builder_t *b = user;
    (void)detail;
    switch (type) {
    case MD_SPAN_EM: b->em--; break;
    case MD_SPAN_STRONG: b->strong--; break;
    case MD_SPAN_CODE: b->code--; break;
    case MD_SPAN_A: b->link--; break;
    case MD_SPAN_DEL: b->del--; break;
    case MD_SPAN_IMG: {
        bool ok = emit(b, "]", 1, style(b), NULL);
        b->image--;
        return ok ? 0 : -1;
    }
    default:
        break;
    }
    return 0;
}

static int text_cb(MD_TEXTTYPE type, const MD_CHAR *s, MD_SIZE n, void *user)
{
    builder_t *b = user;
    bool ok = true;

    switch (type) {
    case MD_TEXT_NULLCHAR:
        ok = emit_cp(b, PRIME_UTF8_REPLACEMENT, s);
        break;
    case MD_TEXT_BR:
        if (text_block(b)) {
            b->softbr = false;
            ok = emit_raw(b, top_node(b), "\n", 1, style(b));
        } else {
            ok = false;
        }
        break;
    case MD_TEXT_SOFTBR:
        if (text_block(b))
            b->softbr = b->doc->nrun > top_node(b)->run;
        else
            ok = false;
        break;
    case MD_TEXT_ENTITY:
        ok = emit_entity(b, s, n);
        break;
    case MD_TEXT_CODE:
        if (top_node(b)->kind == PRIME_MD_CODE)
            ok = emit_code(b, s, n);
        else
            ok = emit(b, s, n, style(b), s);
        break;
    default: /* NORMAL, HTML (shown as text), LATEXMATH (disabled) */
        ok = emit(b, s, n, style(b), s);
        break;
    }
    return ok && !b->oom ? 0 : -1;
}

/* ---------------------------------------------------------------- parse --- */

void prime_md_free(prime_md_doc_t *doc)
{
    free(doc->nodes);
    free(doc->runs);
    free(doc->text);
    memset(doc, 0, sizeof(*doc));
}

prime_status_t prime_md_parse(prime_md_doc_t *doc, const char *src, size_t len)
{
    builder_t b;
    MD_PARSER p;

    memset(doc, 0, sizeof(*doc));
    if (len > UINT32_MAX / 4)
        return PRIME_E_INVALID;
    memset(&b, 0, sizeof(b));
    b.doc = doc;
    b.src = src;
    b.src_len = len;
    uint32_t root = new_node(&b, PRIME_MD_DOC);
    if (root == PRIME_MD_NONE || !push(&b, root, false) || !add_text(&b, "", 0)) {
        free(b.stack);
        free(b.last);
        prime_md_free(doc);
        return PRIME_E_NOMEM;
    }

    memset(&p, 0, sizeof(p));
    p.flags = MD_FLAGS;
    p.enter_block = enter_block;
    p.leave_block = leave_block;
    p.enter_span = enter_span;
    p.leave_span = leave_span;
    p.text = text_cb;
    int rc = md_parse(src ? src : "", (MD_SIZE)len, &p, &b);
    while (b.depth > 1)
        pop(&b);
    free(b.stack);
    free(b.last);
    if (rc != 0 || b.oom) {
        prime_md_free(doc);
        return PRIME_E_NOMEM;
    }
    return PRIME_OK;
}

uint32_t prime_md_block_count(const prime_md_doc_t *doc)
{
    uint32_t n = 0;
    if (!doc->nnode)
        return 0;
    for (uint32_t i = doc->nodes[0].first_child; i != PRIME_MD_NONE; i = doc->nodes[i].next)
        n++;
    return n;
}

/* ------------------------------------------------------------- compare --- */

static bool runs_equal(const prime_md_doc_t *a, const prime_md_node_t *x, const prime_md_doc_t *b,
                       const prime_md_node_t *y)
{
    if (x->nrun != y->nrun)
        return false;
    for (uint32_t i = 0; i < x->nrun; i++) {
        const prime_md_run_t *r = &a->runs[x->run + i], *s = &b->runs[y->run + i];
        if (r->style != s->style || r->len != s->len ||
            memcmp(a->text + r->text, b->text + s->text, r->len) != 0)
            return false;
    }
    return true;
}

bool prime_md_equal(const prime_md_doc_t *a, uint32_t na, const prime_md_doc_t *b, uint32_t nb)
{
    const prime_md_node_t *x = &a->nodes[na], *y = &b->nodes[nb];
    if (x->kind != y->kind || x->level != y->level || x->align != y->align ||
        x->flags != y->flags || x->number != y->number || x->info_len != y->info_len ||
        memcmp(a->text + x->info, b->text + y->info, x->info_len) != 0 || !runs_equal(a, x, b, y))
        return false;
    uint32_t i = x->first_child, j = y->first_child;
    while (i != PRIME_MD_NONE && j != PRIME_MD_NONE) {
        if (!prime_md_equal(a, i, b, j))
            return false;
        i = a->nodes[i].next;
        j = b->nodes[j].next;
    }
    return i == PRIME_MD_NONE && j == PRIME_MD_NONE;
}

/* ---------------------------------------------------------------- dump --- */

typedef struct {
    char *buf;
    size_t size, pos;
} out_t;

static void put(out_t *o, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++, o->pos++) {
        if (o->pos + 1 < o->size)
            o->buf[o->pos] = s[i];
    }
}

static void puts_(out_t *o, const char *s)
{
    put(o, s, strlen(s));
}

static void put_uint(out_t *o, uint32_t v)
{
    char buf[12];
    int k = sizeof(buf);
    do {
        buf[--k] = (char)('0' + v % 10);
        v /= 10;
    } while (v);
    put(o, buf + k, sizeof(buf) - (size_t)k);
}

static void dump_runs(out_t *o, const prime_md_doc_t *d, const prime_md_node_t *n)
{
    static const char letters[] = "ibcasgn";
    for (uint32_t i = 0; i < n->nrun; i++) {
        const prime_md_run_t *r = &d->runs[n->run + i];
        put(o, i ? "|" : " ", 1);
        if (r->style) {
            put(o, "[", 1);
            for (unsigned k = 0; letters[k]; k++) {
                if (r->style & (1u << k))
                    put(o, &letters[k], 1);
            }
            put(o, "]", 1);
        }
        for (uint32_t k = 0; k < r->len; k++) {
            char c = d->text[r->text + k];
            if (c == '\n')
                put(o, "\\n", 2);
            else
                put(o, &c, 1);
        }
    }
}

static void dump_node(out_t *o, const prime_md_doc_t *d, uint32_t i, unsigned depth)
{
    static const char *const names[PRIME_MD_KIND_COUNT] = {
        "DOC", "QUOTE", "ADM", "UL", "OL", "LI", "HR", "H", "P", "CODE",
        "TABLE", "TR", "TD", "FOOTNOTES", "FN",
    };
    const prime_md_node_t *n = &d->nodes[i];

    for (unsigned k = 0; k < depth; k++)
        put(o, "  ", 2);
    if (n->kind == PRIME_MD_CELL && (n->flags & PRIME_MD_F_HEADER))
        puts_(o, "TH");
    else
        puts_(o, names[n->kind]);
    switch (n->kind) {
    case PRIME_MD_HEADING:
        put_uint(o, n->level);
        break;
    case PRIME_MD_OL:
    case PRIME_MD_TABLE:
    case PRIME_MD_FOOTNOTE:
        put(o, " ", 1);
        put_uint(o, n->number);
        break;
    case PRIME_MD_LI:
        if (n->number) {
            put(o, " ", 1);
            put_uint(o, n->number);
        }
        if (n->flags & PRIME_MD_F_TASK)
            puts_(o, n->flags & PRIME_MD_F_CHECKED ? " [x]" : " [ ]");
        break;
    case PRIME_MD_ROW:
        if (n->flags & PRIME_MD_F_HEADER)
            puts_(o, " head");
        break;
    case PRIME_MD_CELL:
        if (n->align)
            puts_(o, n->align == PRIME_MD_ALIGN_LEFT ? ":l" : n->align == PRIME_MD_ALIGN_CENTER ? ":c" : ":r");
        break;
    default:
        break;
    }
    if ((n->kind == PRIME_MD_UL || n->kind == PRIME_MD_OL) && (n->flags & PRIME_MD_F_TIGHT))
        puts_(o, " tight");
    if (n->info_len) {
        put(o, " (", 2);
        put(o, d->text + n->info, n->info_len);
        put(o, ")", 1);
    }
    dump_runs(o, d, n);
    put(o, "\n", 1);
    for (uint32_t c = n->first_child; c != PRIME_MD_NONE; c = d->nodes[c].next)
        dump_node(o, d, c, depth + 1);
}

size_t prime_md_dump(const prime_md_doc_t *doc, char *buf, size_t size)
{
    out_t o = { buf, size, 0 };
    if (doc->nnode) {
        for (uint32_t c = doc->nodes[0].first_child; c != PRIME_MD_NONE; c = doc->nodes[c].next)
            dump_node(&o, doc, c, 0);
    }
    if (size)
        buf[o.pos < size ? o.pos : size - 1] = '\0';
    return o.pos;
}

/* ------------------------------------------------------------ helpers --- */

bool prime_md_is_wide(uint32_t c)
{
    return (c >= 0x1100 && c <= 0x115f) || (c >= 0x2e80 && c <= 0x303e) ||
           (c >= 0x3041 && c <= 0x33ff) || (c >= 0x3400 && c <= 0x4dbf) ||
           (c >= 0x4e00 && c <= 0x9fff) || (c >= 0xa000 && c <= 0xa4cf) ||
           (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) ||
           (c >= 0xfe30 && c <= 0xfe4f) || (c >= 0xff00 && c <= 0xff60) ||
           (c >= 0xffe0 && c <= 0xffe6) || (c >= 0x20000 && c <= 0x3fffd);
}
