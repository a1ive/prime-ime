/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Small vsnprintf: flags (-+ #0), width, precision, length modifiers
 * hh h l ll z j t, conversions d i u o x X c s p n %. No floating point.
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

struct out {
    char *buf;
    size_t size;
    size_t len;
};

static void put(struct out *o, char c)
{
    if (o->len + 1 < o->size)
        o->buf[o->len] = c;
    o->len++;
}

static void pad(struct out *o, char c, int n)
{
    while (n-- > 0)
        put(o, c);
}

enum { F_LEFT = 1, F_PLUS = 2, F_SPACE = 4, F_ALT = 8, F_ZERO = 16 };

static void put_number(struct out *o, unsigned long long v, int neg, unsigned base,
                       int upper, int flags, int width, int prec)
{
    char tmp[24];
    int n = 0;
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char sign = 0;
    const char *prefix = "";
    int plen = 0;

    if (neg)
        sign = '-';
    else if (flags & F_PLUS)
        sign = '+';
    else if (flags & F_SPACE)
        sign = ' ';

    while (v) {
        tmp[n++] = digits[v % base];
        v /= base;
    }
    if (prec < 0)
        prec = 1;
    else
        flags &= ~F_ZERO;
    if ((flags & F_ALT) && base == 16 && n > 0) {
        prefix = upper ? "0X" : "0x";
        plen = 2;
    } else if ((flags & F_ALT) && base == 8 && prec <= n) {
        prec = n + 1;
    }

    int zeros = prec > n ? prec - n : 0;
    int total = n + zeros + plen + (sign ? 1 : 0);

    if (!(flags & F_LEFT) && !(flags & F_ZERO))
        pad(o, ' ', width - total);
    if (sign)
        put(o, sign);
    for (int i = 0; i < plen; i++)
        put(o, prefix[i]);
    if (!(flags & F_LEFT) && (flags & F_ZERO))
        pad(o, '0', width - total);
    pad(o, '0', zeros);
    while (n)
        put(o, tmp[--n]);
    if (flags & F_LEFT)
        pad(o, ' ', width - total);
}

int vsnprintf(char *restrict buf, size_t size, const char *restrict fmt, va_list ap)
{
    struct out o = { buf, size, 0 };

    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        fmt++;

        int flags = 0;
        for (;; fmt++) {
            if (*fmt == '-') flags |= F_LEFT;
            else if (*fmt == '+') flags |= F_PLUS;
            else if (*fmt == ' ') flags |= F_SPACE;
            else if (*fmt == '#') flags |= F_ALT;
            else if (*fmt == '0') flags |= F_ZERO;
            else break;
        }

        int width = 0;
        if (*fmt == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                flags |= F_LEFT;
                width = -width;
            }
            fmt++;
        } else {
            while (*fmt >= '0' && *fmt <= '9')
                width = width * 10 + (*fmt++ - '0');
        }

        int prec = -1;
        if (*fmt == '.') {
            fmt++;
            prec = 0;
            if (*fmt == '*') {
                prec = va_arg(ap, int);
                fmt++;
            } else {
                while (*fmt >= '0' && *fmt <= '9')
                    prec = prec * 10 + (*fmt++ - '0');
            }
        }

        /* 0 = int, 1 = long, 2 = long long, -1 = short, -2 = char, 3 = size_t/ptrdiff/intmax */
        int lenmod = 0;
        switch (*fmt) {
        case 'h':
            lenmod = -1;
            if (*++fmt == 'h') {
                lenmod = -2;
                fmt++;
            }
            break;
        case 'l':
            lenmod = 1;
            if (*++fmt == 'l') {
                lenmod = 2;
                fmt++;
            }
            break;
        case 'z': case 't': case 'j':
            lenmod = 3;
            fmt++;
            break;
        default:
            break;
        }

        char c = *fmt;
        if (!c)
            break;

        switch (c) {
        case 'd':
        case 'i': {
            long long v;
            switch (lenmod) {
            case 1: v = va_arg(ap, long); break;
            case 2: v = va_arg(ap, long long); break;
            case 3: v = (long long)va_arg(ap, intptr_t); break;
            case -1: v = (short)va_arg(ap, int); break;
            case -2: v = (signed char)va_arg(ap, int); break;
            default: v = va_arg(ap, int); break;
            }
            unsigned long long u = v < 0 ? 0 - (unsigned long long)v : (unsigned long long)v;
            put_number(&o, u, v < 0, 10, 0, flags, width, prec);
            break;
        }
        case 'u':
        case 'x':
        case 'X':
        case 'o': {
            unsigned long long v;
            switch (lenmod) {
            case 1: v = va_arg(ap, unsigned long); break;
            case 2: v = va_arg(ap, unsigned long long); break;
            case 3: v = va_arg(ap, size_t); break;
            case -1: v = (unsigned short)va_arg(ap, unsigned); break;
            case -2: v = (unsigned char)va_arg(ap, unsigned); break;
            default: v = va_arg(ap, unsigned); break;
            }
            unsigned base = c == 'u' ? 10 : c == 'o' ? 8 : 16;
            put_number(&o, v, 0, base, c == 'X', flags & ~(F_PLUS | F_SPACE), width, prec);
            break;
        }
        case 'p': {
            uintptr_t v = (uintptr_t)va_arg(ap, void *);
            put_number(&o, v, 0, 16, 0, F_ALT, width, (int)(sizeof(void *) * 2));
            break;
        }
        case 'c': {
            if (!(flags & F_LEFT))
                pad(&o, ' ', width - 1);
            put(&o, (char)va_arg(ap, int));
            if (flags & F_LEFT)
                pad(&o, ' ', width - 1);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (!s)
                s = "(null)";
            int n = (int)(prec >= 0 ? strnlen(s, (size_t)prec) : strlen(s));
            if (!(flags & F_LEFT))
                pad(&o, ' ', width - n);
            for (int i = 0; i < n; i++)
                put(&o, s[i]);
            if (flags & F_LEFT)
                pad(&o, ' ', width - n);
            break;
        }
        case 'n': {
            int *p = va_arg(ap, int *);
            if (p)
                *p = (int)o.len;
            break;
        }
        case '%':
            put(&o, '%');
            break;
        default:
            /* Unsupported conversion (e.g. floating point): emit it verbatim. */
            put(&o, '%');
            put(&o, c);
            break;
        }
    }

    if (o.size)
        o.buf[o.len < o.size ? o.len : o.size - 1] = '\0';
    return (int)o.len;
}

int snprintf(char *restrict buf, size_t size, const char *restrict fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, size, fmt, ap);
    va_end(ap);
    return r;
}

int vsprintf(char *restrict buf, const char *restrict fmt, va_list ap)
{
    return vsnprintf(buf, (size_t)INT32_MAX, fmt, ap);
}

int sprintf(char *restrict buf, const char *restrict fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int r = vsprintf(buf, fmt, ap);
    va_end(ap);
    return r;
}
