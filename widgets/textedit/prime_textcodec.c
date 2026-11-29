/* SPDX-License-Identifier: MPL-2.0 */
/* File encoding conversion: see prime_textcodec.h. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "prime_textcodec.h"
#include "prime_utf8.h"

const char *prime_text_encoding_name(prime_text_encoding_t enc)
{
    switch (enc) {
    case PRIME_ENC_UTF8_BOM: return "UTF-8 BOM";
    case PRIME_ENC_UTF16LE: return "UTF-16LE";
    case PRIME_ENC_UTF16BE: return "UTF-16BE";
    default: return "UTF-8";
    }
}

/* UTF-16 -> UTF-8; at most 3 output bytes per input unit. */
static char *utf16_to_utf8(const uint8_t *p, size_t size, bool be, size_t *out_len)
{
    size_t units = size / 2;
    char *out = malloc(units * 3 + 4);
    size_t n = 0;
    if (!out)
        return NULL;
    for (size_t i = 0; i < units; i++) {
        uint32_t u = be ? (uint32_t)(p[2 * i] << 8 | p[2 * i + 1])
                        : (uint32_t)(p[2 * i + 1] << 8 | p[2 * i]);
        if (u >= 0xd800 && u <= 0xdbff && i + 1 < units) {
            uint32_t v = be ? (uint32_t)(p[2 * i + 2] << 8 | p[2 * i + 3])
                            : (uint32_t)(p[2 * i + 3] << 8 | p[2 * i + 2]);
            if (v >= 0xdc00 && v <= 0xdfff) {
                u = 0x10000 + ((u - 0xd800) << 10) + (v - 0xdc00);
                i++;
            } else {
                u = PRIME_UTF8_REPLACEMENT;
            }
        } else if (u >= 0xd800 && u <= 0xdfff) {
            u = PRIME_UTF8_REPLACEMENT;
        }
        n += prime_utf8_encode(u, out + n);
    }
    if (size & 1)
        n += prime_utf8_encode(PRIME_UTF8_REPLACEMENT, out + n);
    out[n] = '\0';
    *out_len = n;
    return out;
}

char *prime_text_decode(const void *data, size_t size, prime_text_format_t *fmt,
                        size_t *out_len)
{
    const uint8_t *p = data;
    char *text;
    size_t len;

    fmt->encoding = PRIME_ENC_UTF8;
    fmt->crlf = false;
    if (size >= 2 && p[0] == 0xff && p[1] == 0xfe) {
        fmt->encoding = PRIME_ENC_UTF16LE;
        text = utf16_to_utf8(p + 2, size - 2, false, &len);
    } else if (size >= 2 && p[0] == 0xfe && p[1] == 0xff) {
        fmt->encoding = PRIME_ENC_UTF16BE;
        text = utf16_to_utf8(p + 2, size - 2, true, &len);
    } else {
        size_t skip = 0;
        if (size >= 3 && p[0] == 0xef && p[1] == 0xbb && p[2] == 0xbf) {
            fmt->encoding = PRIME_ENC_UTF8_BOM;
            skip = 3;
        }
        len = size - skip;
        text = malloc(len + 1);
        if (text) {
            memcpy(text, p + skip, len);
            text[len] = '\0';
        }
    }
    if (!text)
        return NULL;

    /* Line ends: the first one decides. */
    char *nl = memchr(text, '\n', len);
    if (nl && nl > text && nl[-1] == '\r') {
        fmt->crlf = true;
        size_t w = 0;
        for (size_t r = 0; r < len; r++) {
            if (text[r] == '\r' && r + 1 < len && text[r + 1] == '\n')
                continue;
            text[w++] = text[r];
        }
        len = w;
        text[len] = '\0';
    }
    *out_len = len;
    return text;
}

void *prime_text_encode(const char *text, size_t len, const prime_text_format_t *fmt,
                        size_t *out_size)
{
    size_t lines = 0;
    for (size_t i = 0; i < len; i++)
        lines += text[i] == '\n';
    size_t utf8_len = len + (fmt->crlf ? lines : 0);
    bool utf16 = fmt->encoding == PRIME_ENC_UTF16LE || fmt->encoding == PRIME_ENC_UTF16BE;
    /* UTF-16 needs at most 2 bytes per UTF-8 byte (+ BOM). */
    uint8_t *out = malloc((utf16 ? utf8_len * 2 : utf8_len) + 4);
    size_t n = 0;
    if (!out)
        return NULL;

    if (!utf16) {
        if (fmt->encoding == PRIME_ENC_UTF8_BOM) {
            out[n++] = 0xef;
            out[n++] = 0xbb;
            out[n++] = 0xbf;
        }
        for (size_t i = 0; i < len; i++) {
            if (text[i] == '\n' && fmt->crlf)
                out[n++] = '\r';
            out[n++] = (uint8_t)text[i];
        }
        *out_size = n;
        return out;
    }

    bool be = fmt->encoding == PRIME_ENC_UTF16BE;
#define PUT16(u)                                                                       \
    do {                                                                               \
        uint32_t u_ = (u);                                                             \
        out[n++] = (uint8_t)(be ? u_ >> 8 : u_ & 0xff);                                \
        out[n++] = (uint8_t)(be ? u_ & 0xff : u_ >> 8);                                \
    } while (0)
    PUT16(0xfeff);
    size_t pos = 0;
    while (pos < len) {
        uint32_t cp;
        pos += prime_utf8_decode(text + pos, len - pos, &cp);
        if (cp == '\n' && fmt->crlf)
            PUT16('\r');
        if (cp >= 0x10000) {
            cp -= 0x10000;
            PUT16(0xd800 + (cp >> 10));
            PUT16(0xdc00 + (cp & 0x3ff));
        } else {
            PUT16(cp);
        }
    }
#undef PUT16
    *out_size = n;
    return out;
}
