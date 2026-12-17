/* SPDX-License-Identifier: MPL-2.0 */
/* *.dict loading and validation (format: include/prime_dict_format.h). */
#include <string.h>

#include "prime_internal.h"

/* Nibble-wise CRC-32: a 16-entry constant table, no mutable state. */
static const uint32_t crc_nibble[16] = {
    0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu, 0x76dc4190u, 0x6b6b51f4u,
    0x4db26158u, 0x5005713cu, 0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
    0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu,
};

uint32_t prime_crc32(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;

    crc = ~crc;
    while (len--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ crc_nibble[crc & 15];
        crc = (crc >> 4) ^ crc_nibble[crc & 15];
    }
    return ~crc;
}

static const prime_dict_section_t *find_section(const prime_dict_header_t *h, const uint8_t *data,
                                                uint32_t id)
{
    const prime_dict_section_t *s = (const prime_dict_section_t *)(data + h->section_offset);
    for (uint32_t i = 0; i < h->section_count; i++) {
        if (s[i].id == id)
            return &s[i];
    }
    return NULL;
}

bool prime_dict_index_sizes_valid(uint32_t keys, uint32_t alphabet_count,
                                  const prime_dict_section_t *trie,
                                  const prime_dict_section_t *link,
                                  const prime_dict_section_t *kidx)
{
    /* Widen before multiplying: all on-disk counts and sizes are uint32. */
    if (!trie->count || trie->size != (uint64_t)trie->count * sizeof(prime_dict_da_unit_t))
        return false;
    if (link->count != trie->count)
        return false;
    if (link->size == (uint64_t)link->count * 2) {
        if (alphabet_count > PRIME_DICT_LINK8_MAX_ALPHABET)
            return false;
    } else if (link->size != (uint64_t)link->count * 4) {
        return false;
    }
    return keys && kidx->count == (uint64_t)keys + 1 &&
           kidx->size == (uint64_t)kidx->count * sizeof(uint32_t);
}

static bool spelling_char(char c)
{
    return c > ' ' && c < 0x7f && c != '\'';
}

/* Compare two spellings (byte order, then length). */
static int spelling_cmp(const char *a, size_t an, const char *b, size_t bn)
{
    size_t n = an < bn ? an : bn;
    int c = memcmp(a, b, n);
    if (c)
        return c;
    return (an > bn) - (an < bn);
}

static bool check_syllables(const char *s, size_t size, uint32_t count)
{
    size_t pos = 0;
    const char *prev = NULL;
    size_t prev_len = 0;

    for (uint32_t i = 0; i < count; i++) {
        bool first_word = true;
        for (;;) {
            size_t start = pos;
            while (pos < size && spelling_char(s[pos]))
                pos++;
            size_t n = pos - start;
            if (n == 0 || n > PRIME_DICT_MAX_SPELLING || pos >= size)
                return false;
            if (first_word) {
                if (prev && spelling_cmp(prev, prev_len, s + start, n) >= 0)
                    return false;
                prev = s + start;
                prev_len = n;
                first_word = false;
            }
            if (s[pos] == '\n') {
                pos++;
                break;
            }
            if (s[pos] != ' ')
                return false;
            pos++;
        }
    }
    return pos == size;
}

prime_status_t prime_dict_open(prime_dict_t *d, const void *data, size_t size, unsigned flags)
{
    return prime_dict_open_profiled(d, data, size, flags, NULL);
}

prime_status_t prime_dict_open_profiled(prime_dict_t *d, const void *data, size_t size,
                                        unsigned flags, prime_method_profile_t *profile)
{
    const uint8_t *p = data;
    const prime_dict_header_t *h = data;

    memset(d, 0, sizeof(*d));
    if (!data || ((uintptr_t)data & 3) || size < PRIME_DICT_HEADER_SIZE || size > 0xffffffffu)
        return PRIME_E_FORMAT;
    if (memcmp(h->magic, PRIME_DICT_MAGIC, PRIME_DICT_MAGIC_LEN) != 0)
        return PRIME_E_FORMAT;
    if (h->byte_order != PRIME_DICT_BYTE_ORDER)
        return PRIME_E_UNSUPPORTED; /* big-endian file or host */
    if ((h->version != PRIME_DICT_VERSION &&
         !(h->version == 3 && (h->kind == PRIME_DICT_KIND_TABLE ||
                               h->kind == PRIME_DICT_KIND_PHONETIC))) ||
        h->header_size != PRIME_DICT_HEADER_SIZE)
        return PRIME_E_UNSUPPORTED;
    if (h->file_size != size)
        return PRIME_E_FORMAT;
    if (h->section_count == 0 || h->section_count > 64 ||
        h->section_offset < PRIME_DICT_HEADER_SIZE || (h->section_offset & 3) ||
        h->section_offset > size ||
        (size - h->section_offset) / PRIME_DICT_SECTION_SIZE < h->section_count)
        return PRIME_E_FORMAT;
    if (h->max_key_len == 0 || h->max_key_len > PRIME_DICT_MAX_KEY_LEN)
        return PRIME_E_FORMAT;

    if (flags & PRIME_DICT_OPEN_VERIFY_CHECKSUM) {
        static const uint8_t zero[4];
        size_t off = offsetof(prime_dict_header_t, checksum);
        uint32_t start = profile ? profile->ticks_ms() : 0;
        uint32_t crc = prime_crc32(0, p, off);
        crc = prime_crc32(crc, zero, 4);
        crc = prime_crc32(crc, p + off + 4, size - off - 4);
        if (profile) {
            profile->crc_ms = profile->ticks_ms() - start;
            profile->crc_checked = true;
        }
        if (crc != h->checksum)
            return PRIME_E_FORMAT;
    }

    /* Every section must lie inside the file, after the section table. */
    const prime_dict_section_t *sec = (const prime_dict_section_t *)(p + h->section_offset);
    size_t data_start = h->section_offset + (size_t)h->section_count * PRIME_DICT_SECTION_SIZE;
    for (uint32_t i = 0; i < h->section_count; i++) {
        if ((sec[i].offset & (PRIME_DICT_ALIGN - 1)) || sec[i].offset < data_start ||
            sec[i].offset > size || sec[i].size > size - sec[i].offset)
            return PRIME_E_FORMAT;
    }

    const prime_dict_section_t *info = find_section(h, p, PRIME_DICT_SEC_INFO);
    const prime_dict_section_t *alph = find_section(h, p, PRIME_DICT_SEC_ALPH);
    const prime_dict_section_t *trie = find_section(h, p, PRIME_DICT_SEC_TRIE);
    const prime_dict_section_t *link = find_section(h, p, PRIME_DICT_SEC_LINK);
    const prime_dict_section_t *kidx = find_section(h, p, PRIME_DICT_SEC_KIDX);
    const prime_dict_section_t *entr = find_section(h, p, PRIME_DICT_SEC_ENTR);
    const prime_dict_section_t *strs = find_section(h, p, PRIME_DICT_SEC_STRS);
    const prime_dict_section_t *syll = find_section(h, p, PRIME_DICT_SEC_SYLL);
    if (!alph || !trie || !link || !kidx || !entr || !strs)
        return PRIME_E_FORMAT;
    if (h->kind == PRIME_DICT_KIND_PHONETIC && !syll)
        return PRIME_E_FORMAT;

    /* Alphabet: strictly ascending valid code points. */
    if (alph->count == 0 || alph->count > PRIME_DICT_MAX_ALPHABET ||
        alph->size != alph->count * 4u)
        return PRIME_E_FORMAT;
    const uint32_t *alphabet = (const uint32_t *)(p + alph->offset);
    for (uint32_t i = 0; i < alph->count; i++) {
        uint32_t c = alphabet[i];
        if (c == 0 || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff) ||
            (i && c <= alphabet[i - 1]))
            return PRIME_E_FORMAT;
    }

    if (!prime_dict_index_sizes_valid(h->key_count, alph->count, trie, link, kidx))
        return PRIME_E_FORMAT;

    /* Entries. */
    if (entr->count == 0 || entr->size % entr->count ||
        entr->size / entr->count < sizeof(prime_dict_entry_t) || entr->size / entr->count > 64 ||
        (entr->size / entr->count) % 4)
        return PRIME_E_FORMAT;
    uint32_t stride = entr->size / entr->count;
    if (h->kind == PRIME_DICT_KIND_JAPANESE) {
        const prime_dict_section_t *cost = find_section(h, p, PRIME_DICT_SEC_PCST);
        const prime_dict_section_t *conn = find_section(h, p, PRIME_DICT_SEC_CONN);
        const prime_dict_section_t *bits = find_section(h, p, PRIME_DICT_SEC_BNDY);
        const prime_dict_section_t *roma = find_section(h, p, PRIME_DICT_SEC_ROMA);
        const prime_dict_section_t *half = find_section(h, p, PRIME_DICT_SEC_HWID);
        if (!cost || !conn || !bits || !roma || !half || !roma->size || !half->size ||
            !cost->count || cost->count > 65535 || cost->size != cost->count * 4 ||
            stride != sizeof(prime_dict_entry_t) + sizeof(prime_dict_pos_t))
            return PRIME_E_FORMAT;
        uint64_t n = cost->count;
        if ((conn->size != n*n && conn->size != 2*n*n) ||
            bits->size != n*((n+7)/8))
            return PRIME_E_FORMAT;
        d->pos_count = cost->count;
        d->penalties = (const uint16_t *)(p + cost->offset);
        d->connections = p + conn->offset;
        d->connection_width = conn->size == n*n ? 1 : 2;
        d->boundaries = p + bits->offset;
        d->romaji = (const char *)(p + roma->offset);
        d->romaji_size = roma->size;
        d->halfwidth = (const char *)(p + half->offset);
        d->halfwidth_size = half->size;
    }
    const uint8_t *ent = p + entr->offset;
    for (uint32_t i = 0; i < entr->count; i++) {
        const prime_dict_entry_t *e = (const prime_dict_entry_t *)(ent + (size_t)i * stride);
        if (e->text_len == 0 || e->text > strs->size || e->text_len > strs->size - e->text)
            return PRIME_E_FORMAT;
        if (d->pos_count) {
            const prime_dict_pos_t *pos = (const prime_dict_pos_t *)(e + 1);
            if (pos->lid >= d->pos_count || pos->rid >= d->pos_count)
                return PRIME_E_FORMAT;
        }
    }

    /* Key index: monotonic offsets from 0 to the entry count. */
    const uint32_t *ki = (const uint32_t *)(p + kidx->offset);
    if (ki[0] != 0 || ki[h->key_count] != entr->count)
        return PRIME_E_FORMAT;
    for (uint32_t i = 0; i < h->key_count; i++) {
        if (ki[i + 1] <= ki[i])
            return PRIME_E_FORMAT;
    }

    /* Syllables: one line per symbol, first spellings ascending. */
    if (syll && !check_syllables((const char *)(p + syll->offset), syll->size, alph->count))
        return PRIME_E_FORMAT;

    d->data = p;
    d->size = size;
    d->kind = h->kind;
    d->key_count = h->key_count;
    d->max_key_len = h->max_key_len;
    d->alphabet = alphabet;
    d->alphabet_count = alph->count;
    d->units = (const prime_dict_da_unit_t *)(p + trie->offset);
    d->unit_count = trie->count;
    d->links = p + link->offset;
    d->link_size = link->size / link->count;
    d->key_index = ki;
    d->entries = ent;
    d->entry_count = entr->count;
    d->entry_stride = stride;
    d->strings = (const char *)(p + strs->offset);
    d->strings_size = strs->size;
    if (info) {
        d->info = (const char *)(p + info->offset);
        d->info_size = info->size;
    }
    if (syll) {
        d->syllables = (const char *)(p + syll->offset);
        d->syllables_size = syll->size;
    }
    for (uint32_t i = 0; i < alph->count && alphabet[i] < 128; i++)
        d->ascii_label[alphabet[i]] = (uint16_t)(i + 1);
    return PRIME_OK;
}

uint32_t prime_dict_label(const prime_dict_t *d, uint32_t symbol)
{
    if (symbol < 128)
        return d->ascii_label[symbol];
    uint32_t lo = 0, hi = d->alphabet_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (d->alphabet[mid] < symbol)
            lo = mid + 1;
        else
            hi = mid;
    }
    return (lo < d->alphabet_count && d->alphabet[lo] == symbol) ? lo + 1 : 0;
}

uint32_t prime_dict_symbol(const prime_dict_t *d, uint32_t label)
{
    return (label >= 1 && label <= d->alphabet_count) ? d->alphabet[label - 1] : 0;
}

uint32_t prime_dict_key_entries(const prime_dict_t *d, uint32_t key_index, uint32_t *first)
{
    if (key_index >= d->key_count) {
        *first = 0;
        return 0;
    }
    *first = d->key_index[key_index];
    return d->key_index[key_index + 1] - d->key_index[key_index];
}

bool prime_dict_entry(const prime_dict_t *d, uint32_t index, prime_dict_entry_view_t *out)
{
    if (index >= d->entry_count)
        return false;
    const prime_dict_entry_t *e =
        (const prime_dict_entry_t *)(d->entries + (size_t)index * d->entry_stride);
    out->text = d->strings + e->text;
    out->text_len = e->text_len;
    out->cost = e->cost;
    out->flags = e->flags;
    out->pos = d->pos_count ? *(const prime_dict_pos_t *)(e + 1) : (prime_dict_pos_t){0};
    return true;
}

bool prime_dict_is_boundary(const prime_dict_t *d, unsigned left_rid, unsigned right_lid)
{
    if (left_rid >= d->pos_count || right_lid >= d->pos_count)
        return true;
    size_t row = (size_t)left_rid * ((d->pos_count + 7) / 8);
    return (d->boundaries[row + right_lid / 8] & (1u << (right_lid % 8))) != 0;
}

bool prime_dict_syllable(const prime_dict_t *d, uint32_t label, const char **line, size_t *len)
{
    /* Linear scan: callers build their own tables once. */
    size_t pos = 0;
    if (!d->syllables || label == 0 || label > d->alphabet_count)
        return false;
    for (uint32_t i = 1; pos < d->syllables_size; i++) {
        size_t start = pos;
        while (pos < d->syllables_size && d->syllables[pos] != '\n')
            pos++;
        if (i == label) {
            *line = d->syllables + start;
            *len = pos - start;
            return true;
        }
        pos++;
    }
    return false;
}

bool prime_dict_info(const prime_dict_t *d, const char *name, const char **value, size_t *len)
{
    size_t nlen = strlen(name);
    size_t pos = 0;

    while (pos < d->info_size) {
        size_t start = pos;
        while (pos < d->info_size && d->info[pos] != '\n')
            pos++;
        const char *line = d->info + start;
        size_t llen = pos - start;
        pos++;
        if (llen > nlen && line[nlen] == '=' && memcmp(line, name, nlen) == 0) {
            *value = line + nlen + 1;
            *len = llen - nlen - 1;
            return true;
        }
    }
    return false;
}
