/* SPDX-License-Identifier: MPL-2.0 */
#include "win32_utf16.h"
#include "prime_utf8.h"

size_t prime_utf8_to_utf16(const char *s, size_t len, uint16_t *out, size_t cap)
{
    size_t pos = 0, n = 0;
    bool full = false;
    while (pos < len) {
        uint32_t cp;
        pos += prime_utf8_decode(s + pos, len - pos, &cp);
        size_t units = cp >= 0x10000 ? 2 : 1;
        if (!full && n + units <= cap) {
            if (units == 2) {
                cp -= 0x10000;
                out[n] = (uint16_t)(0xd800 + (cp >> 10));
                out[n + 1] = (uint16_t)(0xdc00 + (cp & 0x3ff));
            } else {
                out[n] = (uint16_t)cp;
            }
        } else {
            full = true;
        }
        n += units;
    }
    return n;
}

size_t prime_utf16_offset(const char *s, size_t len, size_t byte_off)
{
    size_t pos = 0, n = 0;
    if (byte_off > len)
        byte_off = len;
    while (pos < byte_off) {
        uint32_t cp;
        pos += prime_utf8_decode(s + pos, len - pos, &cp);
        n += cp >= 0x10000 ? 2 : 1;
    }
    return n;
}
