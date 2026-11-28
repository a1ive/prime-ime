/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_ini.h"

static bool is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\r';
}

static prime_span_t trim(const char *p, size_t len)
{
    while (len && is_space(*p)) {
        p++;
        len--;
    }
    while (len && is_space(p[len - 1]))
        len--;
    return (prime_span_t){ p, len };
}

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

bool prime_span_eq(prime_span_t s, const char *str)
{
    size_t i = 0;

    for (; i < s.len; i++) {
        if (!str[i] || lower(s.ptr[i]) != lower(str[i]))
            return false;
    }
    return str[i] == '\0';
}

prime_status_t prime_ini_parse(const char *text, size_t len, prime_ini_cb cb, void *user,
                               unsigned *err_line)
{
    prime_span_t section = { "", 0 };
    prime_status_t status = PRIME_OK;
    size_t pos = 0;
    unsigned line = 0;

    if (err_line)
        *err_line = 0;
    if (len >= 3 && (unsigned char)text[0] == 0xef && (unsigned char)text[1] == 0xbb &&
        (unsigned char)text[2] == 0xbf)
        pos = 3;

    while (pos < len) {
        size_t start = pos;
        while (pos < len && text[pos] != '\n')
            pos++;
        prime_span_t l = trim(text + start, pos - start);
        pos++; /* skip '\n' */
        line++;

        if (l.len == 0 || l.ptr[0] == ';' || l.ptr[0] == '#')
            continue;

        if (l.ptr[0] == '[') {
            if (l.ptr[l.len - 1] != ']') {
                goto bad;
            }
            section = trim(l.ptr + 1, l.len - 2);
            continue;
        }

        size_t eq = 0;
        while (eq < l.len && l.ptr[eq] != '=')
            eq++;
        if (eq == l.len || eq == 0)
            goto bad;

        prime_span_t key = trim(l.ptr, eq);
        prime_span_t value = trim(l.ptr + eq + 1, l.len - eq - 1);
        if (key.len == 0)
            goto bad;
        if (value.len >= 2 && value.ptr[0] == '"' && value.ptr[value.len - 1] == '"') {
            value.ptr++;
            value.len -= 2;
        } else {
            /* Strip trailing " ; comment" / " # comment". */
            for (size_t i = 1; i < value.len; i++) {
                if ((value.ptr[i] == ';' || value.ptr[i] == '#') && is_space(value.ptr[i - 1])) {
                    value = trim(value.ptr, i);
                    break;
                }
            }
        }
        if (!cb(user, section, key, value, line))
            return status;
        continue;
bad:
        if (status == PRIME_OK && err_line)
            *err_line = line;
        status = PRIME_E_FORMAT;
    }
    return status;
}
