/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_fontfile.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------- block cache --- */

#define WAYS 4u

struct prime_fontfile {
    prime_font_source_t src;
    uint32_t sets;       /* blocks = sets * WAYS */
    uint64_t *tags;      /* block number + 1; 0 = empty */
    uint32_t *stamps;    /* LRU within a set */
    uint8_t *data;       /* blocks * PRIME_FONTFILE_BLOCK */
    uint32_t clock;
    uint64_t source_reads;
};

static void source_close(prime_font_source_t *src)
{
    if (src->close)
        src->close(src->user);
    src->close = NULL;
}

prime_status_t prime_fontfile_open(const prime_font_source_t *src, size_t cache_bytes,
                                   prime_fontfile_t **out)
{
    prime_font_source_t s = *src;
    *out = NULL;
    if (!s.read) {
        source_close(&s);
        return PRIME_E_INVALID;
    }
    size_t blocks = cache_bytes / PRIME_FONTFILE_BLOCK;
    if (blocks < WAYS)
        blocks = WAYS;
    blocks -= blocks % WAYS;

    prime_fontfile_t *f = calloc(1, sizeof(*f));
    if (f) {
        f->tags = calloc(blocks, sizeof(*f->tags));
        f->stamps = calloc(blocks, sizeof(*f->stamps));
        f->data = malloc(blocks * PRIME_FONTFILE_BLOCK);
    }
    if (!f || !f->tags || !f->stamps || !f->data) {
        if (f) {
            free(f->tags);
            free(f->stamps);
            free(f->data);
            free(f);
        }
        source_close(&s);
        return PRIME_E_NOMEM;
    }
    f->src = s;
    f->sets = (uint32_t)(blocks / WAYS);
    *out = f;
    return PRIME_OK;
}

void prime_fontfile_close(prime_fontfile_t *f)
{
    if (!f)
        return;
    source_close(&f->src);
    free(f->tags);
    free(f->stamps);
    free(f->data);
    free(f);
}

uint64_t prime_fontfile_size(const prime_fontfile_t *f)
{
    return f->src.size;
}

uint64_t prime_fontfile_source_reads(const prime_fontfile_t *f)
{
    return f->source_reads;
}

static bool source_read(prime_fontfile_t *f, uint64_t offset, void *buf, size_t len)
{
    f->source_reads++;
    return f->src.read(f->src.user, offset, buf, len);
}

/* The cached copy of block b (NULL on read errors). */
static const uint8_t *get_block(prime_fontfile_t *f, uint64_t b)
{
    uint32_t set = (uint32_t)(b % f->sets), victim = set * WAYS;
    for (uint32_t i = set * WAYS; i < set * WAYS + WAYS; i++) {
        if (f->tags[i] == b + 1) {
            f->stamps[i] = ++f->clock;
            return f->data + (size_t)i * PRIME_FONTFILE_BLOCK;
        }
        if (f->stamps[i] < f->stamps[victim])
            victim = i;
    }
    uint64_t start = b * PRIME_FONTFILE_BLOCK;
    size_t n = f->src.size - start < PRIME_FONTFILE_BLOCK ? (size_t)(f->src.size - start)
                                                          : PRIME_FONTFILE_BLOCK;
    uint8_t *p = f->data + (size_t)victim * PRIME_FONTFILE_BLOCK;
    f->tags[victim] = 0;
    if (!source_read(f, start, p, n))
        return NULL;
    f->tags[victim] = b + 1;
    f->stamps[victim] = ++f->clock;
    return p;
}

prime_status_t prime_fontfile_read(prime_fontfile_t *f, uint64_t offset, void *buf, size_t len)
{
    if (offset > f->src.size || len > f->src.size - offset)
        return PRIME_E_INVALID;
    if (len == 0)
        return PRIME_OK;
    /* Large reads (table directories, CFF indexes) bypass the cache. */
    if (len >= (size_t)WAYS * PRIME_FONTFILE_BLOCK)
        return source_read(f, offset, buf, len) ? PRIME_OK : PRIME_E_IO;

    uint8_t *out = buf;
    while (len) {
        uint64_t b = offset / PRIME_FONTFILE_BLOCK;
        size_t in = (size_t)(offset % PRIME_FONTFILE_BLOCK);
        size_t n = PRIME_FONTFILE_BLOCK - in < len ? PRIME_FONTFILE_BLOCK - in : len;
        const uint8_t *p = get_block(f, b);
        if (!p)
            return PRIME_E_IO;
        memcpy(out, p + in, n);
        out += n;
        offset += n;
        len -= n;
    }
    return PRIME_OK;
}

/* ---------------------------------------------------------- face list --- */

#define TAG(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))

static uint16_t be16(const uint8_t *p)
{
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static bool sfnt_version_ok(uint32_t v)
{
    return v == 0x00010000u || v == TAG('O', 'T', 'T', 'O') || v == TAG('t', 'r', 'u', 'e');
}

/* Append a code point to a NUL-terminated UTF-8 buffer, whole or not at all. */
static void put_utf8(char *out, size_t size, size_t *n, uint32_t cp)
{
    char b[4];
    size_t k;
    if (cp < 0x20 || (cp >= 0xd800 && cp < 0xe000) || cp > 0x10ffff)
        cp = 0xfffd;
    if (cp < 0x80) {
        b[0] = (char)cp;
        k = 1;
    } else if (cp < 0x800) {
        b[0] = (char)(0xc0 | (cp >> 6));
        b[1] = (char)(0x80 | (cp & 0x3f));
        k = 2;
    } else if (cp < 0x10000) {
        b[0] = (char)(0xe0 | (cp >> 12));
        b[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
        b[2] = (char)(0x80 | (cp & 0x3f));
        k = 3;
    } else {
        b[0] = (char)(0xf0 | (cp >> 18));
        b[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
        b[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
        b[3] = (char)(0x80 | (cp & 0x3f));
        k = 4;
    }
    if (*n + k >= size)
        return;
    memcpy(out + *n, b, k);
    *n += k;
    out[*n] = '\0';
}

/* Name record preference: Windows English, other Windows / Unicode, Mac Roman. */
static int record_score(uint16_t platform, uint16_t encoding, uint16_t language)
{
    if (platform == 3 && (encoding == 1 || encoding == 10))
        return language == 0x409 ? 4 : 3;
    if (platform == 0)
        return 3;
    if (platform == 1 && encoding == 0)
        return 1;
    return 0;
}

typedef struct {
    int score;
    uint16_t platform, length, offset;
} name_pick_t;

static void decode_name(prime_fontfile_t *f, uint64_t strings, const name_pick_t *p, char *out,
                        size_t size)
{
    uint8_t buf[256];
    size_t len = p->length < sizeof(buf) ? p->length : sizeof(buf), n = 0;

    out[0] = '\0';
    if (prime_fontfile_read(f, strings + p->offset, buf, len) != PRIME_OK)
        return;
    if (p->platform == 1) { /* Mac Roman: ASCII only */
        for (size_t i = 0; i < len; i++)
            put_utf8(out, size, &n, buf[i] < 0x80 ? buf[i] : '?');
        return;
    }
    for (size_t i = 0; i + 1 < len; i += 2) {
        uint32_t cp = be16(buf + i);
        if (cp >= 0xd800 && cp < 0xdc00 && i + 3 < len) {
            uint32_t lo = be16(buf + i + 2);
            if (lo >= 0xdc00 && lo < 0xe000) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                i += 2;
            }
        }
        put_utf8(out, size, &n, cp);
    }
}

/* Family and style of the face whose offset table is at off. */
static void read_face_names(prime_fontfile_t *f, uint64_t off, prime_font_face_info_t *info)
{
    uint8_t hdr[12], rec[16];
    uint64_t size = prime_fontfile_size(f);

    if (prime_fontfile_read(f, off, hdr, sizeof(hdr)) != PRIME_OK || !sfnt_version_ok(be32(hdr)))
        return;
    uint16_t tables = be16(hdr + 4);
    uint64_t name_off = 0, name_len = 0;
    for (uint16_t i = 0; i < tables; i++) {
        if (prime_fontfile_read(f, off + 12 + (uint64_t)i * 16, rec, sizeof(rec)) != PRIME_OK)
            return;
        if (be32(rec) == TAG('n', 'a', 'm', 'e')) {
            name_off = be32(rec + 8);
            name_len = be32(rec + 12);
            break;
        }
    }
    if (name_len < 6 || name_off > size || name_len > size - name_off)
        return;

    uint8_t nh[6];
    if (prime_fontfile_read(f, name_off, nh, sizeof(nh)) != PRIME_OK)
        return;
    uint16_t count = be16(nh + 2);
    uint64_t strings = name_off + be16(nh + 4);
    if (6 + (uint64_t)count * 12 > name_len || be16(nh + 4) > name_len)
        return;

    /* Best record for name IDs 1, 2, 16, 17. */
    name_pick_t pick[4] = { { 0 } };
    static const uint16_t ids[4] = { 1, 2, 16, 17 };
    for (uint16_t i = 0; i < count; i++) {
        uint8_t r[12];
        if (prime_fontfile_read(f, name_off + 6 + (uint64_t)i * 12, r, sizeof(r)) != PRIME_OK)
            return;
        uint16_t id = be16(r + 6), length = be16(r + 8), offset = be16(r + 10);
        int score = record_score(be16(r), be16(r + 2), be16(r + 4));
        if (score == 0 || length == 0 || strings + offset + length > name_off + name_len)
            continue;
        for (int k = 0; k < 4; k++) {
            if (ids[k] == id && score > pick[k].score) {
                pick[k].score = score;
                pick[k].platform = be16(r);
                pick[k].length = length;
                pick[k].offset = offset;
            }
        }
    }
    const name_pick_t *fam = pick[2].score ? &pick[2] : pick[0].score ? &pick[0] : NULL;
    const name_pick_t *sty = pick[3].score ? &pick[3] : pick[1].score ? &pick[1] : NULL;
    if (fam)
        decode_name(f, strings, fam, info->family, sizeof(info->family));
    if (sty)
        decode_name(f, strings, sty, info->style, sizeof(info->style));
}

prime_status_t prime_fontfile_faces(prime_fontfile_t *f, prime_font_face_info_t *faces,
                                    uint32_t cap, uint32_t *count)
{
    uint8_t hdr[12];
    uint32_t n;
    uint64_t dir = 0; /* offset of the TTC offset array; 0 = single face */

    *count = 0;
    prime_status_t st = prime_fontfile_read(f, 0, hdr, sizeof(hdr));
    if (st != PRIME_OK)
        return st == PRIME_E_INVALID ? PRIME_E_FORMAT : st;
    if (be32(hdr) == TAG('t', 't', 'c', 'f')) {
        n = be32(hdr + 8);
        if (n == 0 || n > PRIME_FONT_MAX_FACES || 12 + (uint64_t)n * 4 > prime_fontfile_size(f))
            return PRIME_E_FORMAT;
        dir = 12;
    } else if (sfnt_version_ok(be32(hdr))) {
        n = 1;
    } else {
        return PRIME_E_FORMAT;
    }
    *count = n;
    if (n > cap)
        return PRIME_E_BUFFER_TOO_SMALL;

    for (uint32_t i = 0; i < n; i++) {
        uint64_t off = 0;
        memset(&faces[i], 0, sizeof(faces[i]));
        faces[i].index = i;
        if (dir) {
            uint8_t b[4];
            st = prime_fontfile_read(f, dir + (uint64_t)i * 4, b, sizeof(b));
            if (st != PRIME_OK)
                return st == PRIME_E_INVALID ? PRIME_E_FORMAT : st;
            off = be32(b);
        }
        read_face_names(f, off, &faces[i]);
    }
    return PRIME_OK;
}

/* ------------------------------------------------------------ regions --- */

static const char *const region_names[PRIME_FONT_REGION_COUNT] = { "SC", "TC", "HK", "JP", "KR" };

const char *prime_font_region_name(prime_font_region_t r)
{
    return (unsigned)r < PRIME_FONT_REGION_COUNT ? region_names[r] : "";
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool ieq(const char *a, size_t an, const char *b)
{
    size_t bn = strlen(b);
    if (an != bn)
        return false;
    for (size_t i = 0; i < an; i++) {
        if (lower(a[i]) != lower(b[i]))
            return false;
    }
    return true;
}

bool prime_font_region_parse(const char *s, prime_font_region_t *r)
{
    for (int i = 0; i < PRIME_FONT_REGION_COUNT; i++) {
        if (ieq(s, strlen(s), region_names[i])) {
            *r = (prime_font_region_t)i;
            return true;
        }
    }
    return false;
}

bool prime_font_region_for_language(const char *lang, prime_font_region_t *r)
{
    size_t n = strcspn(lang, "_-");
    const char *sub = lang[n] ? lang + n + 1 : "";
    size_t sn = strcspn(sub, "_-.@");

    if (ieq(lang, n, "ja"))
        *r = PRIME_FONT_REGION_JP;
    else if (ieq(lang, n, "ko"))
        *r = PRIME_FONT_REGION_KR;
    else if (ieq(lang, n, "yue"))
        *r = PRIME_FONT_REGION_HK;
    else if (!ieq(lang, n, "zh"))
        return false;
    else if (ieq(sub, sn, "TW") || ieq(sub, sn, "Hant"))
        *r = PRIME_FONT_REGION_TC;
    else if (ieq(sub, sn, "HK") || ieq(sub, sn, "MO"))
        *r = PRIME_FONT_REGION_HK;
    else
        *r = PRIME_FONT_REGION_SC; /* zh, zh_CN, zh_SG, zh_Hans */
    return true;
}

/* Is word one of the space-separated words of s? last: only the final one. */
static bool has_word(const char *s, const char *word, bool last)
{
    const char *p = s;
    while (*p) {
        while (*p == ' ')
            p++;
        size_t n = strcspn(p, " ");
        if (n && ieq(p, n, word) && (!last || p[n + strspn(p + n, " ")] == '\0'))
            return true;
        p += n;
    }
    return false;
}

uint32_t prime_font_select_face(const prime_font_face_info_t *faces, uint32_t n,
                                prime_font_region_t region, bool mono, bool bold, bool *exact)
{
    int best = -1;
    uint32_t pick = 0;
    for (uint32_t i = 0; i < n; i++) {
        int score = 0;
        if (has_word(faces[i].family, prime_font_region_name(region), true))
            score += 4;
        if (has_word(faces[i].family, "Mono", false) == mono)
            score += 2;
        if (ieq(faces[i].style, strlen(faces[i].style), bold ? "Bold" : "Regular"))
            score += 1;
        if (score > best) {
            best = score;
            pick = faces[i].index;
        }
    }
    if (exact)
        *exact = best == 7;
    return pick;
}
