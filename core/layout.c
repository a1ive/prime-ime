/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_layout.h"
#include "prime_ini.h"
#include "prime_keymap.h"
#include "prime_utf8.h"

#define KEYPAD_FIRST 0x54u
#define KEYPAD_LAST  0x63u

static bool is_keypad(unsigned usage)
{
    return usage >= KEYPAD_FIRST && usage <= KEYPAD_LAST;
}

/* --------------------------------------------------------------- letters */

/*
 * lower / upper of one letter, for the scripts European and Cyrillic layouts
 * type: ASCII, Latin-1, Latin Extended-A, Greek, Cyrillic.
 */
static bool case_pair(uint32_t lo, uint32_t up)
{
    if (lo >= 'a' && lo <= 'z')
        return up == lo - 32;
    if (lo >= 0xe0 && lo <= 0xfe && lo != 0xf7)
        return up == lo - 32;
    if (lo == 0xff)
        return up == 0x178;
    if (lo >= 0x100 && lo <= 0x17f)
        return up >= 0x100 && up + 1 == lo;
    if (lo >= 0x3b1 && lo <= 0x3c9 && lo != 0x3c2)
        return up == lo - 32;
    if (lo >= 0x430 && lo <= 0x44f)
        return up == lo - 32;
    if (lo >= 0x450 && lo <= 0x45f)
        return up == lo - 80;
    return false;
}

static uint32_t fold_code(uint32_t c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

/* ------------------------------------------------------------ table API */

void prime_layout_init(prime_layout_t *l)
{
    for (unsigned i = 0; i < PRIME_LAYOUT_KEYS; i++) {
        for (unsigned j = 0; j < PRIME_LAYOUT_LEVELS; j++)
            l->keys[i].ch[j] = 0;
        l->keys[i].key = PRIME_KEY_NONE;
        l->keys[i].flags = 0;
    }
    l->compose_count = 0;
    l->name[0] = '\0';
    l->errors = 0;
    l->first_error_line = 0;
}

prime_status_t prime_layout_set_key(prime_layout_t *l, unsigned usage,
                                    const uint32_t ch[PRIME_LAYOUT_LEVELS], int caps)
{
    if (usage >= PRIME_LAYOUT_KEYS)
        return PRIME_E_INVALID;
    prime_layout_key_t *k = &l->keys[usage];
    for (unsigned j = 0; j < PRIME_LAYOUT_LEVELS; j++)
        k->ch[j] = ch[j];
    k->key = PRIME_KEY_CHAR;
    k->flags = PRIME_LAYOUT_KEY_DEFINED;
    if (caps < 0 ? case_pair(ch[0], ch[1]) : caps != 0)
        k->flags |= PRIME_LAYOUT_KEY_CAPS;
    return PRIME_OK;
}

static bool defines(const prime_layout_t *l, unsigned usage)
{
    return (l->keys[usage].flags & PRIME_LAYOUT_KEY_DEFINED) != 0;
}

bool prime_layout_find(const prime_layout_t *l, uint32_t ch, const prime_layout_t *prefer,
                       unsigned *usage, unsigned *level)
{
    if (ch == 0 || (ch & PRIME_LAYOUT_DEAD))
        return false;
    for (int pass = prefer ? 0 : 1; pass < 2; pass++) {
        for (unsigned u = 0; u < PRIME_LAYOUT_KEYS; u++) {
            const prime_layout_key_t *k = &l->keys[u];
            if (!(k->flags & PRIME_LAYOUT_KEY_DEFINED) || k->key != PRIME_KEY_CHAR || is_keypad(u))
                continue;
            if (pass == 0 && !defines(prefer, u))
                continue;
            for (unsigned j = 0; j < PRIME_LAYOUT_LEVELS; j++) {
                if (k->ch[j] == ch) {
                    *usage = u;
                    *level = j;
                    return true;
                }
            }
        }
    }
    return false;
}

uint32_t prime_layout_compose(const prime_layout_t *l, uint32_t accent, uint32_t base)
{
    for (uint32_t i = 0; i < l->compose_count; i++) {
        if (l->compose[i].accent == accent && l->compose[i].base == base)
            return l->compose[i].result;
    }
    return 0;
}

/* ----------------------------------------------------------- INI loading */

struct load_ctx {
    prime_layout_t *l;
};

static void load_error(prime_layout_t *l, unsigned line)
{
    if (l->errors++ == 0)
        l->first_error_line = line;
}

/* One code point, or U+XXXX. Returns 0 if the token is neither. */
static uint32_t parse_char(const char *s, size_t len)
{
    uint32_t cp;

    if (len >= 3 && (s[0] == 'U' || s[0] == 'u') && s[1] == '+') {
        cp = 0;
        for (size_t i = 2; i < len; i++) {
            char c = s[i];
            unsigned d;
            if (c >= '0' && c <= '9')
                d = (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f')
                d = (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                d = (unsigned)(c - 'A' + 10);
            else
                return 0;
            if (i - 2 >= 6)
                return 0;
            cp = cp * 16 + d;
        }
    } else if (prime_utf8_decode(s, len, &cp) != len || cp == PRIME_UTF8_REPLACEMENT) {
        return 0;
    }
    if (cp <= 0x20 || cp == 0x7f || (cp >= 0x80 && cp < 0xa0) || cp > 0x10ffff ||
        (cp >= 0xd800 && cp <= 0xdfff))
        return 0;
    return cp;
}

/* Split value into whitespace-separated tokens. Returns the count (max n). */
static unsigned split(prime_span_t v, prime_span_t *tok, unsigned n)
{
    unsigned count = 0;
    size_t i = 0;

    while (i < v.len) {
        while (i < v.len && (v.ptr[i] == ' ' || v.ptr[i] == '\t'))
            i++;
        if (i >= v.len)
            break;
        size_t start = i;
        while (i < v.len && v.ptr[i] != ' ' && v.ptr[i] != '\t')
            i++;
        if (count < n)
            tok[count] = (prime_span_t){ v.ptr + start, i - start };
        count++;
    }
    return count;
}

static bool parse_usage(prime_span_t s, unsigned *usage)
{
    unsigned v = 0;

    if (s.len < 3 || s.len > 4 || s.ptr[0] != '0' || (s.ptr[1] != 'x' && s.ptr[1] != 'X'))
        return false;
    for (size_t i = 2; i < s.len; i++) {
        char c = s.ptr[i];
        unsigned d;
        if (c >= '0' && c <= '9')
            d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f')
            d = (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F')
            d = (unsigned)(c - 'A' + 10);
        else
            return false;
        v = v * 16 + d;
    }
    *usage = v;
    return v < PRIME_LAYOUT_KEYS;
}

static void load_key(prime_layout_t *l, prime_span_t key, prime_span_t value, unsigned line)
{
    prime_span_t tok[PRIME_LAYOUT_LEVELS];
    uint32_t ch[PRIME_LAYOUT_LEVELS] = { 0 };
    unsigned usage;
    unsigned n = split(value, tok, PRIME_LAYOUT_LEVELS);

    if (!parse_usage(key, &usage) || is_keypad(usage) || n == 0 || n > PRIME_LAYOUT_LEVELS) {
        load_error(l, line);
        return;
    }

    /* A key name alone: a key that types no character. */
    if (n == 1 && parse_char(tok[0].ptr, tok[0].len) == 0 && !prime_span_eq(tok[0], "none") &&
        !(tok[0].len > 5 && prime_span_eq((prime_span_t){ tok[0].ptr, 5 }, "dead:"))) {
        prime_key_binding_t b;
        if (prime_key_binding_parse(tok[0].ptr, tok[0].len, &b) != PRIME_OK ||
            b.key == PRIME_KEY_CHAR || b.mods != 0) {
            load_error(l, line);
            return;
        }
        prime_layout_key_t *k = &l->keys[usage];
        for (unsigned j = 0; j < PRIME_LAYOUT_LEVELS; j++)
            k->ch[j] = 0;
        k->key = b.key;
        k->flags = PRIME_LAYOUT_KEY_DEFINED;
        return;
    }

    for (unsigned j = 0; j < n; j++) {
        prime_span_t t = tok[j];
        if (prime_span_eq(t, "none"))
            continue;
        uint32_t flag = 0;
        if (t.len > 5 && prime_span_eq((prime_span_t){ t.ptr, 5 }, "dead:")) {
            flag = PRIME_LAYOUT_DEAD;
            t.ptr += 5;
            t.len -= 5;
        }
        uint32_t c = parse_char(t.ptr, t.len);
        if (c == 0) {
            load_error(l, line);
            return;
        }
        ch[j] = c | flag;
    }
    prime_layout_set_key(l, usage, ch, -1);
}

static void load_compose(prime_layout_t *l, prime_span_t key, prime_span_t value, unsigned line)
{
    uint32_t accent = parse_char(key.ptr, key.len);
    size_t i = 0;

    if (accent == 0) {
        load_error(l, line);
        return;
    }
    while (i < value.len) {
        while (i < value.len && (value.ptr[i] == ' ' || value.ptr[i] == '\t'))
            i++;
        if (i >= value.len)
            break;
        uint32_t base, result;
        size_t a = prime_utf8_decode(value.ptr + i, value.len - i, &base);
        size_t b = a ? prime_utf8_decode(value.ptr + i + a, value.len - i - a, &result) : 0;
        size_t end = i + a + b;
        if (a == 0 || b == 0 || base == PRIME_UTF8_REPLACEMENT ||
            result == PRIME_UTF8_REPLACEMENT || (end < value.len && value.ptr[end] != ' ' &&
                                                 value.ptr[end] != '\t')) {
            load_error(l, line);
            return;
        }
        if (l->compose_count >= PRIME_LAYOUT_MAX_COMPOSE) {
            load_error(l, line);
            return;
        }
        /* A later pair for the same accent and base replaces the earlier one. */
        uint32_t k = 0;
        while (k < l->compose_count &&
               !(l->compose[k].accent == accent && l->compose[k].base == base))
            k++;
        l->compose[k] = (prime_layout_compose_t){ accent, base, result };
        if (k == l->compose_count)
            l->compose_count++;
        i = end;
    }
}

static bool load_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                    unsigned line)
{
    struct load_ctx *c = user;

    if (prime_span_eq(section, "layout") && prime_span_eq(key, "name")) {
        size_t n = value.len < sizeof(c->l->name) - 1 ? value.len : sizeof(c->l->name) - 1;
        for (size_t i = 0; i < n; i++)
            c->l->name[i] = value.ptr[i];
        c->l->name[n] = '\0';
    } else if (prime_span_eq(section, "keys")) {
        load_key(c->l, key, value, line);
    } else if (prime_span_eq(section, "compose")) {
        load_compose(c->l, key, value, line);
    }
    return true;
}

prime_status_t prime_layout_load_ini(prime_layout_t *l, const char *text, size_t len)
{
    struct load_ctx c = { l };
    unsigned err_line = 0;

    prime_layout_init(l);
    if (prime_ini_parse(text, len, load_cb, &c, &err_line) != PRIME_OK)
        load_error(l, err_line);
    return l->errors ? PRIME_E_FORMAT : PRIME_OK;
}

void prime_layout_load_default(prime_layout_t *l)
{
    const char *text = prime_keymap_default_ini();
    size_t len = 0;

    while (text[len])
        len++;
    prime_layout_load_ini(l, text, len);
}

/* ------------------------------------------------------------- remapping */

static void set_char(prime_key_event_t *ev, uint32_t c)
{
    ev->key = PRIME_KEY_CHAR;
    ev->code = fold_code(c);
    ev->text = c;
    ev->flags |= PRIME_KEYF_REMAPPED;
}

/* Deliver character t (already in ev), composing it with a pending accent. */
static unsigned finish(const prime_layout_t *kb, prime_layout_state_t *st, prime_key_event_t *ev,
                       prime_key_event_t *extra)
{
    uint32_t accent = st->dead;

    if (!accent)
        return 1;
    st->dead = 0;
    uint32_t r = prime_layout_compose(kb, accent, ev->text);
    if (r) {
        set_char(ev, r);
        return 1;
    }
    /* No composition: the accent, then the character. */
    *extra = *ev;
    set_char(ev, accent);
    return 2;
}

unsigned prime_layout_remap(const prime_layout_t *fw, const prime_layout_t *kb,
                            prime_layout_state_t *st, prime_key_event_t *ev,
                            prime_key_event_t *extra)
{
    if (!fw || !kb)
        return 1;

    if (ev->key != PRIME_KEY_CHAR) {
        if (ev->key == PRIME_KEY_MODIFIER || ev->key == PRIME_KEY_NONE || !st->dead)
            return 1;
        uint32_t accent = st->dead;
        st->dead = 0;
        /* Space types the accent itself; Backspace and Esc cancel it. */
        if (ev->key == PRIME_KEY_SPACE && ev->text == ' ') {
            set_char(ev, accent);
            return 1;
        }
        if (ev->key == PRIME_KEY_BACKSPACE || ev->key == PRIME_KEY_ESCAPE)
            return 0;
        return 1;
    }

    /* Ctrl / Alt / Super chords and ASCII control codes type nothing. */
    bool chord = ev->text == 0;
    uint32_t c = chord ? ev->code : ev->text;
    unsigned u, lvl;

    if (!prime_layout_find(fw, c, kb, &u, &lvl) || !defines(kb, u))
        /* Not from a firmware-layout key the keyboard has: keep it. */
        return chord ? 1 : finish(kb, st, ev, extra);

    const prime_layout_key_t *fk = &fw->keys[u], *kk = &kb->keys[u];
    if (kk->key != PRIME_KEY_CHAR) {
        ev->key = kk->key;
        ev->code = 0;
        ev->text = 0;
        ev->flags |= PRIME_KEYF_REMAPPED;
        st->dead = 0;
        return 1;
    }
    if (chord) {
        uint32_t b = kk->ch[0];
        if (b >= 'a' && b <= 'z' && b != ev->code) {
            ev->code = b;
            ev->flags |= PRIME_KEYF_REMAPPED;
        }
        return 1;
    }

    bool caps = (ev->mods & PRIME_MOD_CAPS_LOCK) != 0;
    unsigned shift = lvl & 1, altgr = lvl & 2;
    /* Undo the firmware's Caps Lock to get the physical Shift state. */
    if (caps && !altgr && (fk->flags & PRIME_LAYOUT_KEY_CAPS))
        shift ^= 1;
    /* AltGr the firmware ignored (its key has no character on that level). */
    if (!altgr && (ev->mods & PRIME_MOD_ALTGR) && !(ev->mods & PRIME_MOD_UNKNOWN) &&
        fk->ch[2 | shift] == 0)
        altgr = 2;

    uint32_t t = 0;
    if (altgr)
        t = kk->ch[2 | shift];
    if (!t) {
        /* No AltGr character: the plain level, as the firmware did. */
        unsigned s = shift;
        if (caps && (kk->flags & PRIME_LAYOUT_KEY_CAPS))
            s ^= 1;
        t = kk->ch[s];
    }
    if (!t)
        return 0; /* this level types nothing on the keyboard */

    if (t & PRIME_LAYOUT_DEAD) {
        uint32_t accent = t & ~PRIME_LAYOUT_DEAD;
        uint32_t prev = st->dead;
        st->dead = accent;
        if (!prev)
            return 0;
        /* Two dead keys: the same one twice types its accent once; a
         * different one types the first accent and stays pending. */
        if (prev == accent)
            st->dead = 0;
        set_char(ev, prev);
        return 1;
    }
    if (t != c)
        set_char(ev, t);
    return finish(kb, st, ev, extra);
}

/* ------------------------------------------------------------ diagnostics */

size_t prime_layout_unreachable(const prime_layout_t *fw, const prime_layout_t *kb, uint32_t *out,
                                size_t max)
{
    size_t count = 0;

    for (unsigned u = 0; u < PRIME_LAYOUT_KEYS; u++) {
        const prime_layout_key_t *k = &kb->keys[u];
        if (!(k->flags & PRIME_LAYOUT_KEY_DEFINED) || k->key != PRIME_KEY_CHAR || defines(fw, u))
            continue;
        for (unsigned j = 0; j < PRIME_LAYOUT_LEVELS; j++) {
            uint32_t c = k->ch[j];
            if (!c)
                continue;
            /* Typed by another key the firmware reports? */
            bool reachable = false;
            for (unsigned v = 0; v < PRIME_LAYOUT_KEYS && !reachable; v++) {
                if (!defines(fw, v) || !defines(kb, v))
                    continue;
                for (unsigned i = 0; i < PRIME_LAYOUT_LEVELS; i++) {
                    if (kb->keys[v].ch[i] == c)
                        reachable = true;
                }
            }
            if (reachable)
                continue;
            c &= ~PRIME_LAYOUT_DEAD;
            bool seen = false;
            for (size_t i = 0; i < count; i++) {
                if (out[i] == c)
                    seen = true;
            }
            if (seen)
                continue;
            if (count == max)
                return count;
            out[count++] = c;
        }
    }
    return count;
}
