/* SPDX-License-Identifier: MPL-2.0 */
/* Best short Wubi code per text. Keep dictionary entry references rather
 * than copying the text, and confirm every hash match against the entry. */
#include <string.h>

#include "mixed.h"

#define REVERSE_CODE_MAX 4

typedef struct {
    uint32_t entry; /* entry index + 1, zero for an empty slot */
    char code[REVERSE_CODE_MAX];   /* lowercase ASCII, zero padded */
} reverse_slot_t;

struct mixed_reverse {
    const prime_dict_t *dict;
    uint32_t slots, remaining, max_length;
    reverse_slot_t slot[];
};

/* Bound probing even for hostile input. A very long cluster can only
 * suppress a hint, never affect lookup, ranking or committed text. */
static reverse_slot_t *find_slot(mixed_reverse_t *r, const char *text, size_t len)
{
    uint32_t at = prime_text_hash(text, len) % r->slots;
    for (unsigned step = 0; step < 128; step++) {
        reverse_slot_t *slot = &r->slot[at];
        if (!slot->entry)
            return slot;
        prime_dict_entry_view_t e;
        if (prime_dict_entry(r->dict, slot->entry - 1, &e) &&
            e.text_len == len && !memcmp(text, e.text, len))
            return slot;
        if (++at == r->slots)
            at = 0;
    }
    return NULL;
}

static unsigned code_len(const reverse_slot_t *slot)
{
    unsigned n = 0;
    while (n < sizeof(slot->code) && slot->code[n])
        n++;
    return n;
}

static bool index_code(void *user, uint32_t key, uint32_t node, uint32_t depth)
{
    mixed_reverse_t *r = user;
    char code[REVERSE_CODE_MAX + 1] = { 0 };
    if (!depth || depth > r->max_length || depth > REVERSE_CODE_MAX ||
        prime_dict_node_path(r->dict, node, code, sizeof(code)) != depth)
        return true;
    for (uint32_t i = 0; i < depth; i++)
        if (code[i] < 'a' || code[i] > 'z')
            return true;
    uint32_t first, n = prime_dict_key_entries(r->dict, key, &first);
    /* A corrupt trie may reference a key repeatedly. */
    if (n > r->remaining)
        return false;
    r->remaining -= n;
    for (uint32_t i = 0; i < n; i++) {
        prime_dict_entry_view_t e;
        if (!prime_dict_entry(r->dict, first + i, &e))
            return false;
        reverse_slot_t *slot = find_slot(r, e.text, e.text_len);
        if (!slot)
            continue;
        /* Equal-length codes retain the first one in trie order. */
        if (!slot->entry || depth < code_len(slot)) {
            slot->entry = first + i + 1;
            memcpy(slot->code, code, sizeof(slot->code));
        }
    }
    return true;
}

void prime_mixed_prepare(prime_method_t *m, mixed_opts_t *o)
{
    if (!o->show_wubi || o->reverse)
        return;
    const prime_dict_t *d = &m->table_file->dict;
    /* Keep this optional index below 4 MiB, also on 32-bit hosts. */
    if (d->entry_count > 300000)
        return;
    uint32_t slots = d->entry_count + d->entry_count / 2 + 1;
    size_t bytes = sizeof(mixed_reverse_t) + slots * sizeof(reverse_slot_t);
    mixed_reverse_t *r = prime_alloc(m->engine, bytes);
    if (!r)
        return; /* Hints are optional on memory-constrained devices. */
    memset(r, 0, bytes);
    r->dict = d;
    r->slots = slots;
    r->remaining = d->entry_count;
    r->max_length = o->max_length;
    prime_dict_predict(d, PRIME_DICT_ROOT, index_code, r);
    o->reverse = r;
}

void prime_mixed_annotate(prime_context_t *c, const mixed_state_t *s, const mixed_opts_t *o)
{
    if (!o->reverse && !o->show_source)
        return;
    for (uint32_t i = 0; i < c->cand_count && !c->oom; i++) {
        uint8_t src = s->source[i];
        if (src == MIX_PREDICT || src == MIX_LITERAL)
            continue; /* preserve the completion suffix */
        const prime_cand_t *k = &c->cands[i];
        char hint[MIX_LABEL_MAX + 1 + REVERSE_CODE_MAX];
        size_t n = 0;
        if (o->show_source) {
            const mixed_label_t *label = src == MIX_EXACT ? &o->table_label :
                                         src == MIX_USER ? &o->user_label : &o->phonetic_label;
            n = label->len;
            memcpy(hint, label->text, n);
        }
        if (o->reverse && src != MIX_EXACT) {
            const reverse_slot_t *slot = find_slot(o->reverse, k->text, k->text_len);
            if (slot && slot->entry) {
                unsigned len = code_len(slot);
                if (n)
                    hint[n++] = ' ';
                memcpy(hint + n, slot->code, len);
                n += len;
            }
        }
        if (n)
            prime_ctx_set_comment(c, i, hint, n);
    }
}
