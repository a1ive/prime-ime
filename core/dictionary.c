/* SPDX-License-Identifier: MPL-2.0 */
/* *.dict loading and validation (format: include/prime_dict_format.h). */
#include <string.h>

#include "prime_internal.h"

/* Reflected CRC-32 (polynomial 0xedb88320), one lookup per byte. */
static const uint32_t crc_byte[256] = {
    0x00000000u, 0x77073096u, 0xee0e612cu, 0x990951bau, 0x076dc419u, 0x706af48fu,
    0xe963a535u, 0x9e6495a3u, 0x0edb8832u, 0x79dcb8a4u, 0xe0d5e91eu, 0x97d2d988u,
    0x09b64c2bu, 0x7eb17cbdu, 0xe7b82d07u, 0x90bf1d91u, 0x1db71064u, 0x6ab020f2u,
    0xf3b97148u, 0x84be41deu, 0x1adad47du, 0x6ddde4ebu, 0xf4d4b551u, 0x83d385c7u,
    0x136c9856u, 0x646ba8c0u, 0xfd62f97au, 0x8a65c9ecu, 0x14015c4fu, 0x63066cd9u,
    0xfa0f3d63u, 0x8d080df5u, 0x3b6e20c8u, 0x4c69105eu, 0xd56041e4u, 0xa2677172u,
    0x3c03e4d1u, 0x4b04d447u, 0xd20d85fdu, 0xa50ab56bu, 0x35b5a8fau, 0x42b2986cu,
    0xdbbbc9d6u, 0xacbcf940u, 0x32d86ce3u, 0x45df5c75u, 0xdcd60dcfu, 0xabd13d59u,
    0x26d930acu, 0x51de003au, 0xc8d75180u, 0xbfd06116u, 0x21b4f4b5u, 0x56b3c423u,
    0xcfba9599u, 0xb8bda50fu, 0x2802b89eu, 0x5f058808u, 0xc60cd9b2u, 0xb10be924u,
    0x2f6f7c87u, 0x58684c11u, 0xc1611dabu, 0xb6662d3du, 0x76dc4190u, 0x01db7106u,
    0x98d220bcu, 0xefd5102au, 0x71b18589u, 0x06b6b51fu, 0x9fbfe4a5u, 0xe8b8d433u,
    0x7807c9a2u, 0x0f00f934u, 0x9609a88eu, 0xe10e9818u, 0x7f6a0dbbu, 0x086d3d2du,
    0x91646c97u, 0xe6635c01u, 0x6b6b51f4u, 0x1c6c6162u, 0x856530d8u, 0xf262004eu,
    0x6c0695edu, 0x1b01a57bu, 0x8208f4c1u, 0xf50fc457u, 0x65b0d9c6u, 0x12b7e950u,
    0x8bbeb8eau, 0xfcb9887cu, 0x62dd1ddfu, 0x15da2d49u, 0x8cd37cf3u, 0xfbd44c65u,
    0x4db26158u, 0x3ab551ceu, 0xa3bc0074u, 0xd4bb30e2u, 0x4adfa541u, 0x3dd895d7u,
    0xa4d1c46du, 0xd3d6f4fbu, 0x4369e96au, 0x346ed9fcu, 0xad678846u, 0xda60b8d0u,
    0x44042d73u, 0x33031de5u, 0xaa0a4c5fu, 0xdd0d7cc9u, 0x5005713cu, 0x270241aau,
    0xbe0b1010u, 0xc90c2086u, 0x5768b525u, 0x206f85b3u, 0xb966d409u, 0xce61e49fu,
    0x5edef90eu, 0x29d9c998u, 0xb0d09822u, 0xc7d7a8b4u, 0x59b33d17u, 0x2eb40d81u,
    0xb7bd5c3bu, 0xc0ba6cadu, 0xedb88320u, 0x9abfb3b6u, 0x03b6e20cu, 0x74b1d29au,
    0xead54739u, 0x9dd277afu, 0x04db2615u, 0x73dc1683u, 0xe3630b12u, 0x94643b84u,
    0x0d6d6a3eu, 0x7a6a5aa8u, 0xe40ecf0bu, 0x9309ff9du, 0x0a00ae27u, 0x7d079eb1u,
    0xf00f9344u, 0x8708a3d2u, 0x1e01f268u, 0x6906c2feu, 0xf762575du, 0x806567cbu,
    0x196c3671u, 0x6e6b06e7u, 0xfed41b76u, 0x89d32be0u, 0x10da7a5au, 0x67dd4accu,
    0xf9b9df6fu, 0x8ebeeff9u, 0x17b7be43u, 0x60b08ed5u, 0xd6d6a3e8u, 0xa1d1937eu,
    0x38d8c2c4u, 0x4fdff252u, 0xd1bb67f1u, 0xa6bc5767u, 0x3fb506ddu, 0x48b2364bu,
    0xd80d2bdau, 0xaf0a1b4cu, 0x36034af6u, 0x41047a60u, 0xdf60efc3u, 0xa867df55u,
    0x316e8eefu, 0x4669be79u, 0xcb61b38cu, 0xbc66831au, 0x256fd2a0u, 0x5268e236u,
    0xcc0c7795u, 0xbb0b4703u, 0x220216b9u, 0x5505262fu, 0xc5ba3bbeu, 0xb2bd0b28u,
    0x2bb45a92u, 0x5cb36a04u, 0xc2d7ffa7u, 0xb5d0cf31u, 0x2cd99e8bu, 0x5bdeae1du,
    0x9b64c2b0u, 0xec63f226u, 0x756aa39cu, 0x026d930au, 0x9c0906a9u, 0xeb0e363fu,
    0x72076785u, 0x05005713u, 0x95bf4a82u, 0xe2b87a14u, 0x7bb12baeu, 0x0cb61b38u,
    0x92d28e9bu, 0xe5d5be0du, 0x7cdcefb7u, 0x0bdbdf21u, 0x86d3d2d4u, 0xf1d4e242u,
    0x68ddb3f8u, 0x1fda836eu, 0x81be16cdu, 0xf6b9265bu, 0x6fb077e1u, 0x18b74777u,
    0x88085ae6u, 0xff0f6a70u, 0x66063bcau, 0x11010b5cu, 0x8f659effu, 0xf862ae69u,
    0x616bffd3u, 0x166ccf45u, 0xa00ae278u, 0xd70dd2eeu, 0x4e048354u, 0x3903b3c2u,
    0xa7672661u, 0xd06016f7u, 0x4969474du, 0x3e6e77dbu, 0xaed16a4au, 0xd9d65adcu,
    0x40df0b66u, 0x37d83bf0u, 0xa9bcae53u, 0xdebb9ec5u, 0x47b2cf7fu, 0x30b5ffe9u,
    0xbdbdf21cu, 0xcabac28au, 0x53b39330u, 0x24b4a3a6u, 0xbad03605u, 0xcdd70693u,
    0x54de5729u, 0x23d967bfu, 0xb3667a2eu, 0xc4614ab8u, 0x5d681b02u, 0x2a6f2b94u,
    0xb40bbe37u, 0xc30c8ea1u, 0x5a05df1bu, 0x2d02ef8du,
};

uint32_t prime_crc32(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = data;

    crc = ~crc;
    while (len--)
        crc = (crc >> 8) ^ crc_byte[(crc ^ *p++) & 255];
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
