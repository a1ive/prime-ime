/* SPDX-License-Identifier: MPL-2.0 */
#include <string.h>
#include "japanese.h"

#define DONE (PRIME_RESULT_CONSUMED | PRIME_RESULT_UPDATE)
#define NO_MEMORY (PRIME_RESULT_CONSUMED | PRIME_RESULT_NOMEM)

static jp_frame_t *current(prime_context_t *c)
{
    jp_context_t *j = c->estate;
    return j ? &j->frames[j->active] : NULL;
}

prime_status_t prime_context_get_reading_ranges(const prime_context_t *c,
                                                prime_reading_range_t *out, uint32_t *count)
{
    uint32_t cap = *count;
    *count = 0;
    if (!c->method || c->method->cls != &prime_japanese_engine_class || !c->estate)
        return PRIME_OK;
    *count = c->seg_count;
    if (cap < c->seg_count)
        return PRIME_E_BUFFER_TOO_SMALL;
    const jp_context_t *j = c->estate;
    const jp_frame_t *f = &j->frames[j->active];
    for (uint32_t i = 0; i < c->seg_count; ++i) {
        out[i].begin = f->count ? f->segments[i].begin : 0;
        out[i].end = f->count ? f->segments[i].end : f->length;
    }
    return PRIME_OK;
}

static bool copy_word(prime_context_t *c, jp_frame_t *f, const jp_frame_t *old, jp_word_t *w)
{
    size_t offset = f->text.len;
    if (!prime_buf_append(c->engine, &f->text, old->text.data + w->offset, w->size))
        return false;
    w->offset = offset;
    return true;
}

static jp_frame_t *edit(prime_context_t *c)
{
    jp_context_t *j = c->estate;
    if (!j) {
        j = prime_alloc(c->engine, sizeof(*j));
        if (!j)
            return NULL;
        memset(j, 0, sizeof(*j));
        c->estate = j;
    }
    const jp_frame_t *old = current(c);
    jp_frame_t *f = &j->frames[1 - j->active];
    memcpy(f, old, offsetof(jp_frame_t, text));
    f->text.len = 0;
    for (unsigned i = 0; i < f->count; ++i)
        if (!copy_word(c, f, old, &f->segments[i].word))
            return NULL;
    for (unsigned i = 0; i < f->noptions; ++i)
        if (!copy_word(c, f, old, &f->options[i]))
            return NULL;
    return f;
}

static void reset(prime_context_t *c)
{
    jp_frame_t *f = current(c);
    if (f) {
        f->raw_len = f->length = f->count = f->noptions = f->focus = 0;
        f->text.len = 0;
    }
}

static uint32_t publish(prime_context_t *c, jp_frame_t *f)
{
    jp_word_t input = {0};
    size_t bytes = 0;
    for (unsigned i = 0; i < f->count; ++i)
        bytes += f->segments[i].word.size;
    if (!f->count) {
        if (!jp_script(c, f, 0, f->length, PRIME_ACTION_TO_HIRAGANA, &input))
            return NO_MEMORY;
        bytes = input.size;
    }
    if (!prime_buf_reserve(c->engine, &c->preedit, bytes + 1))
        return NO_MEMORY;
    if (c->cand_cap < f->noptions) {
        prime_cand_t *v = prime_alloc(c->engine, JP_MAX_OPTIONS * sizeof(*v));
        if (!v)
            return NO_MEMORY;
        prime_free(c->engine, c->cands);
        c->cands = v;
        c->cand_cap = JP_MAX_OPTIONS;
    }
    prime_ctx_clear_candidates(c);
    c->preedit.len = 0;
    c->cursor = 0;
    c->seg_count = f->count ? f->count : (input.size != 0);
    for (unsigned i = 0; i < c->seg_count; ++i) {
        jp_word_t w = f->count ? f->segments[i].word : input;
        uint32_t status = !f->count
                              ? PRIME_SEGMENT_INPUT
                              : (i == f->focus ? PRIME_SEGMENT_FOCUSED : PRIME_SEGMENT_CONVERTED);
        c->seg[i] = (prime_segment_t){(uint32_t)c->preedit.len, (uint32_t)w.size, status};
        prime_buf_append(c->engine, &c->preedit, f->text.data + w.offset, w.size);
        if (i == f->focus)
            c->cursor = (uint32_t)c->preedit.len;
    }
    for (unsigned i = 0; i < f->noptions; ++i) {
        jp_word_t w = f->options[i];
        prime_ctx_add_candidate(c, f->text.data + w.offset, (uint32_t)w.size, 0,
                                PRIME_DICT_NODE_NONE);
    }
    c->highlight = f->selected;
    jp_context_t *j = c->estate;
    j->active = 1 - j->active;
    return DONE;
}

/* Learn the segments of a converted frame the user picked. */
static void learn_segments(prime_context_t *c, const jp_frame_t *f)
{
    for (unsigned i = 0; i < f->count; ++i) {
        const jp_segment_t *s = &f->segments[i];
        char key[PRIME_USER_MAX_KEY];
        size_t klen;
        if (s->chosen && (klen = jp_reading_utf8(f, s->begin, s->end, key, sizeof(key))))
            prime_ctx_learn(c, key, klen, f->text.data + s->word.offset, s->word.size, NULL, 0);
    }
}

static uint32_t commit(prime_context_t *c)
{
    jp_frame_t *old = current(c);
    if (!old || !old->raw_len)
        return 0;
    learn_segments(c, old);
    const char *s = c->preedit.data;
    size_t size = c->preedit.len;
    if (!old->count) {
        jp_frame_t *f = edit(c);
        jp_word_t w;
        if (!f || !jp_compose(c, f, true) ||
            !jp_script(c, f, 0, f->length, PRIME_ACTION_TO_HIRAGANA, &w))
            return NO_MEMORY;
        s = f->text.data + w.offset;
        size = w.size;
    }
    if (!prime_ctx_commit_append(c, s, size))
        return NO_MEMORY;
    reset(c);
    prime_ctx_clear(c);
    return DONE | PRIME_RESULT_COMMIT;
}

static uint32_t select_candidate(prime_context_t *c, uint32_t index)
{
    if (index >= c->cand_count)
        return 0;
    jp_frame_t *f = edit(c);
    if (!f)
        return NO_MEMORY;
    f->selected = index;
    f->segments[f->focus].word = f->options[index];
    f->segments[f->focus].chosen = index != 0 || f->options_kept;
    return publish(c, f);
}

static uint32_t resize(prime_context_t *c, int delta)
{
    jp_frame_t *old = current(c);
    if (!old || !old->count || !delta)
        return 0;
    unsigned i = old->focus;
    jp_segment_t s = old->segments[i];
    int64_t end = (int64_t)s.end + delta;
    if (end <= s.begin || end > old->length)
        return PRIME_RESULT_CONSUMED;
    jp_frame_t *f = edit(c);
    if (!f)
        return NO_MEMORY;
    /* Rebuild only intervals touched by the moving boundary. */
    unsigned next = i + 1;
    while (next < f->count && f->segments[next].end <= end)
        ++next;
    unsigned remainder = next < f->count ? f->segments[next].end : f->length;
    if (delta < 0 && next == f->count)
        remainder = s.end;
    bool rebuild_next =
        (unsigned)end < remainder && (next == f->count || f->segments[next].begin != (unsigned)end);
    unsigned tail = next + (rebuild_next && next < f->count);
    unsigned dest = i + 1 + rebuild_next;
    memmove(f->segments + dest, f->segments + tail, (f->count - tail) * sizeof(s));
    f->count = dest + f->count - tail;
    f->segments[i].end = (unsigned)end;
    if (rebuild_next)
        f->segments[i + 1] = (jp_segment_t){.begin = (unsigned)end, .end = remainder};
    if (!jp_resegment(c, f, i, rebuild_next) || !jp_apply_learned(c, f) || !jp_options(c, f))
        return NO_MEMORY;
    return publish(c, f);
}

static uint32_t process(prime_context_t *c, const prime_key_event_t *ev, uint32_t ch)
{
    jp_frame_t *old = current(c);
    bool active = old && old->raw_len;
    unsigned act = ev->action;
    if (active && act == PRIME_ACTION_COMMIT)
        return commit(c);
    if (active && act == PRIME_ACTION_CANCEL && !old->count) {
        reset(c);
        prime_ctx_clear(c);
        return DONE;
    }
    if (active && old->count) {
        if (act >= PRIME_ACTION_SELECT_1 && act <= PRIME_ACTION_SELECT_9) {
            unsigned ps = c->method->page_size, digit = act - PRIME_ACTION_SELECT_1;
            unsigned index = c->highlight - c->highlight % ps + digit;
            if (digit < ps && index < c->cand_count)
                return select_candidate(c, index);
            if (c->cand_count)
                return PRIME_RESULT_CONSUMED;
        }
        if (act == PRIME_ACTION_SEGMENT_SHRINK || act == PRIME_ACTION_SEGMENT_EXPAND)
            return resize(c, act == PRIME_ACTION_SEGMENT_SHRINK ? -1 : 1);
        if (old->noptions) {
            unsigned n = old->noptions, h = c->highlight;
            if (act == PRIME_ACTION_CONVERT || act == PRIME_ACTION_CANDIDATE_NEXT)
                return select_candidate(c, (h + 1) % n);
            if (act == PRIME_ACTION_CANDIDATE_PREV)
                return select_candidate(c, (h + n - 1) % n);
            if (act == PRIME_ACTION_PAGE_NEXT || act == PRIME_ACTION_PAGE_PREV) {
                unsigned ps = c->method->page_size;
                int step = act == PRIME_ACTION_PAGE_NEXT ? (int)ps : -(int)ps;
                int target = (int)(h - h % ps) + step;
                return target >= 0 && (unsigned)target < n ? select_candidate(c, (unsigned)target)
                                                           : PRIME_RESULT_CONSUMED;
            }
        }
    }
    if (!active && (!ch || ch <= ' '))
        return 0;
    jp_frame_t *f = edit(c);
    if (!f)
        return NO_MEMORY;
    bool commit_previous = false;
    if (active && act == PRIME_ACTION_CONVERT) {
        if (!jp_compose(c, f, true))
            return PRIME_RESULT_CONSUMED;
        if (f->count <= 1) {
            if (!jp_sentence(c, f))
                return NO_MEMORY;
        } else if (!jp_resegment(c, f, f->focus, false)) {
            return NO_MEMORY;
        }
        if (!jp_apply_learned(c, f) || !jp_options(c, f))
            return NO_MEMORY;
    } else if (active && act >= PRIME_ACTION_TO_HIRAGANA && act <= PRIME_ACTION_TO_HALF_ALNUM) {
        if (!f->count) {
            if (!jp_compose(c, f, true))
                return PRIME_RESULT_CONSUMED;
            f->segments[0] = (jp_segment_t){.end = f->length};
            f->count = 1;
        }
        jp_segment_t *s = &f->segments[f->focus];
        if (!jp_script(c, f, s->begin, s->end, act, &s->word))
            return NO_MEMORY;
        s->chosen = true; /* F6-F10 are explicit choices too */
        f->noptions = f->selected = 0;
    } else if (active && f->count &&
               (act == PRIME_ACTION_SEGMENT_PREV || act == PRIME_ACTION_SEGMENT_NEXT)) {
        int to = (int)f->focus + (act == PRIME_ACTION_SEGMENT_NEXT ? 1 : -1);
        if (to < 0 || (unsigned)to >= f->count)
            return PRIME_RESULT_CONSUMED;
        f->focus = (unsigned)to;
        if (!jp_options(c, f))
            return NO_MEMORY;
    } else if (active && (act == PRIME_ACTION_CANCEL || act == PRIME_ACTION_BACKSPACE)) {
        if (!f->count)
            f->raw_len -= (unsigned)prime_utf8_prev_len(f->raw, f->raw_len);
        f->count = f->focus = f->selected = f->noptions = 0;
        if (!jp_compose(c, f, false))
            return PRIME_RESULT_CONSUMED;
    } else if (ch > ' ' && ch != 0x7f) {
        if (f->count) {
            commit_previous = true;
            learn_segments(c, old);
            f->raw_len = f->count = f->focus = f->selected = f->noptions = 0;
        }
        char bytes[4];
        size_t n = prime_utf8_encode(ch, bytes);
        if (!n || n > JP_MAX_RAW - f->raw_len)
            return PRIME_RESULT_CONSUMED;
        memcpy(f->raw + f->raw_len, bytes, n);
        f->raw_len += (unsigned)n;
        if (!jp_compose(c, f, false))
            return PRIME_RESULT_CONSUMED;
    } else {
        /* Like the other engines, keep editor keys away from the preedit. */
        return active ? PRIME_RESULT_CONSUMED : 0;
    }
    if (commit_previous && !prime_ctx_commit_append(c, c->preedit.data, c->preedit.len))
        return NO_MEMORY;
    uint32_t result = publish(c, f);
    if (result & PRIME_RESULT_NOMEM)
        c->commit.len = c->commit_mark; /* drop only what this call added */
    return result;
}

static void context_fini(prime_context_t *c)
{
    jp_context_t *j = c->estate;
    if (j) {
        prime_buf_free(c->engine, &j->frames[0].text);
        prime_buf_free(c->engine, &j->frames[1].text);
        prime_free(c->engine, j);
        c->estate = NULL;
    }
}

static void method_fini(prime_method_t *m)
{
    prime_free(m->engine, m->data);
}

const prime_engine_class_t prime_japanese_engine_class = {
    .name = "japanese",
    .needs_dict = true,
    .method_init = jp_method_init,
    .method_fini = method_fini,
    .context_fini = context_fini,
    .reset = reset,
    .process_key = process,
    .select = select_candidate,
    .commit = commit,
    .resize_segment = resize,
};
