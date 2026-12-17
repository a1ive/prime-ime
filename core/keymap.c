/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_keymap.h"
#include "prime_ini.h"
#include "prime_utf8.h"

/* ------------------------------------------------------------ name tables */

static const char *const action_names[PRIME_ACTION__COUNT] = {
    [PRIME_ACTION_NONE] = "none",
    [PRIME_ACTION_IME_TOGGLE] = "ime_toggle",
    [PRIME_ACTION_METHOD_NEXT] = "method_next",
    [PRIME_ACTION_TO_HIRAGANA] = "to_hiragana",
    [PRIME_ACTION_TO_KATAKANA] = "to_katakana",
    [PRIME_ACTION_TO_HALF_KATAKANA] = "to_half_katakana",
    [PRIME_ACTION_TO_FULL_ALNUM] = "to_full_alnum",
    [PRIME_ACTION_TO_HALF_ALNUM] = "to_half_alnum",
    [PRIME_ACTION_CONVERT] = "convert",
    [PRIME_ACTION_CANDIDATE_PREV] = "candidate_prev",
    [PRIME_ACTION_CANDIDATE_NEXT] = "candidate_next",
    [PRIME_ACTION_COMMIT] = "commit",
    [PRIME_ACTION_CANCEL] = "cancel",
    [PRIME_ACTION_SEGMENT_PREV] = "segment_prev",
    [PRIME_ACTION_SEGMENT_NEXT] = "segment_next",
    [PRIME_ACTION_SEGMENT_SHRINK] = "segment_shrink",
    [PRIME_ACTION_SEGMENT_EXPAND] = "segment_expand",
    [PRIME_ACTION_PAGE_PREV] = "page_prev",
    [PRIME_ACTION_PAGE_NEXT] = "page_next",
    [PRIME_ACTION_SELECT_1] = "select_1",
    [PRIME_ACTION_SELECT_2] = "select_2",
    [PRIME_ACTION_SELECT_3] = "select_3",
    [PRIME_ACTION_SELECT_4] = "select_4",
    [PRIME_ACTION_SELECT_5] = "select_5",
    [PRIME_ACTION_SELECT_6] = "select_6",
    [PRIME_ACTION_SELECT_7] = "select_7",
    [PRIME_ACTION_SELECT_8] = "select_8",
    [PRIME_ACTION_SELECT_9] = "select_9",
    [PRIME_ACTION_BACKSPACE] = "backspace",
    [PRIME_ACTION_DELETE] = "delete",
    [PRIME_ACTION_PUNCT_TOGGLE] = "punct_toggle",
};

static const char *const key_names[PRIME_KEY__COUNT] = {
    [PRIME_KEY_NONE] = "None",
    [PRIME_KEY_CHAR] = "Char",
    [PRIME_KEY_SPACE] = "Space",
    [PRIME_KEY_ENTER] = "Enter",
    [PRIME_KEY_TAB] = "Tab",
    [PRIME_KEY_BACKSPACE] = "Backspace",
    [PRIME_KEY_ESCAPE] = "Esc",
    [PRIME_KEY_INSERT] = "Insert",
    [PRIME_KEY_DELETE] = "Delete",
    [PRIME_KEY_HOME] = "Home",
    [PRIME_KEY_END] = "End",
    [PRIME_KEY_PAGE_UP] = "PageUp",
    [PRIME_KEY_PAGE_DOWN] = "PageDown",
    [PRIME_KEY_UP] = "Up",
    [PRIME_KEY_DOWN] = "Down",
    [PRIME_KEY_LEFT] = "Left",
    [PRIME_KEY_RIGHT] = "Right",
    [PRIME_KEY_F1] = "F1",
    [PRIME_KEY_F2] = "F2",
    [PRIME_KEY_F3] = "F3",
    [PRIME_KEY_F4] = "F4",
    [PRIME_KEY_F5] = "F5",
    [PRIME_KEY_F6] = "F6",
    [PRIME_KEY_F7] = "F7",
    [PRIME_KEY_F8] = "F8",
    [PRIME_KEY_F9] = "F9",
    [PRIME_KEY_F10] = "F10",
    [PRIME_KEY_F11] = "F11",
    [PRIME_KEY_F12] = "F12",
    [PRIME_KEY_F13] = "F13",
    [PRIME_KEY_F14] = "F14",
    [PRIME_KEY_F15] = "F15",
    [PRIME_KEY_F16] = "F16",
    [PRIME_KEY_F17] = "F17",
    [PRIME_KEY_F18] = "F18",
    [PRIME_KEY_F19] = "F19",
    [PRIME_KEY_F20] = "F20",
    [PRIME_KEY_F21] = "F21",
    [PRIME_KEY_F22] = "F22",
    [PRIME_KEY_F23] = "F23",
    [PRIME_KEY_F24] = "F24",
    [PRIME_KEY_PRINT_SCREEN] = "PrintScreen",
    [PRIME_KEY_SCROLL_LOCK] = "ScrollLock",
    [PRIME_KEY_PAUSE] = "Pause",
    [PRIME_KEY_MENU] = "Menu",
    [PRIME_KEY_ZENKAKU_HANKAKU] = "Zenkaku",
    [PRIME_KEY_HENKAN] = "Henkan",
    [PRIME_KEY_MUHENKAN] = "Muhenkan",
    [PRIME_KEY_KATAKANA_HIRAGANA] = "Kana",
    [PRIME_KEY_EISU] = "Eisu",
    [PRIME_KEY_HANGUL] = "Hangul",
    [PRIME_KEY_HANJA] = "Hanja",
    [PRIME_KEY_MODIFIER] = "Modifier",
};

static const struct {
    const char *name;
    prime_key_t key;
} key_aliases[] = {
    { "Escape", PRIME_KEY_ESCAPE },
    { "Return", PRIME_KEY_ENTER },
    { "BS", PRIME_KEY_BACKSPACE },
    { "Del", PRIME_KEY_DELETE },
    { "Ins", PRIME_KEY_INSERT },
    { "PgUp", PRIME_KEY_PAGE_UP },
    { "PgDn", PRIME_KEY_PAGE_DOWN },
    { "PageDn", PRIME_KEY_PAGE_DOWN },
    { "Hankaku", PRIME_KEY_ZENKAKU_HANKAKU },
    { "Zenkaku_Hankaku", PRIME_KEY_ZENKAKU_HANKAKU },
    { "ZenkakuHankaku", PRIME_KEY_ZENKAKU_HANKAKU },
    { "KatakanaHiragana", PRIME_KEY_KATAKANA_HIRAGANA },
    { "Katakana_Hiragana", PRIME_KEY_KATAKANA_HIRAGANA },
    { "Hiragana", PRIME_KEY_KATAKANA_HIRAGANA },
    { "Katakana", PRIME_KEY_KATAKANA_HIRAGANA },
    { "Henkan_Mode", PRIME_KEY_HENKAN },
    { "Convert", PRIME_KEY_HENKAN },
    { "NonConvert", PRIME_KEY_MUHENKAN },
    { "CapsLock_Eisu", PRIME_KEY_EISU },
    { "PrtSc", PRIME_KEY_PRINT_SCREEN },
    { "Apps", PRIME_KEY_MENU },
};

static const struct {
    const char *name;
    unsigned mod;
} mod_names[] = {
    { "Ctrl", PRIME_MOD_CTRL },
    { "Control", PRIME_MOD_CTRL },
    { "Shift", PRIME_MOD_SHIFT },
    { "Alt", PRIME_MOD_ALT },
    { "Super", PRIME_MOD_SUPER },
    { "Win", PRIME_MOD_SUPER },
    { "Meta", PRIME_MOD_SUPER },
};

const char *prime_action_name(prime_action_t action)
{
    if ((unsigned)action >= PRIME_ACTION__COUNT)
        return "?";
    return action_names[action];
}

prime_action_t prime_action_from_name(const char *s, size_t len)
{
    prime_span_t sp = { s, len };

    for (unsigned i = 1; i < PRIME_ACTION__COUNT; i++) {
        if (prime_span_eq(sp, action_names[i]))
            return (prime_action_t)i;
    }
    return PRIME_ACTION_NONE;
}

const char *prime_key_name(prime_key_t key)
{
    if ((unsigned)key >= PRIME_KEY__COUNT)
        return "?";
    return key_names[key];
}

/* ------------------------------------------------------- string helpers */

struct buf {
    char *p;
    size_t size;
    size_t len;
};

static void buf_put(struct buf *b, const char *s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (b->len + 1 < b->size)
            b->p[b->len] = s[i];
        b->len++;
    }
}

static void buf_puts(struct buf *b, const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    buf_put(b, s, n);
}

static void buf_end(struct buf *b)
{
    if (b->size)
        b->p[b->len < b->size ? b->len : b->size - 1] = '\0';
}

static uint32_t fold_code(uint32_t c)
{
    return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

static bool is_letter(uint32_t c)
{
    return c >= 'a' && c <= 'z';
}

/* ------------------------------------------------------------- bindings */

size_t prime_key_format(prime_key_t key, uint32_t code, unsigned mods, char *out, size_t size)
{
    struct buf b = { out, size, 0 };

    if (mods & PRIME_MOD_CTRL)
        buf_puts(&b, "Ctrl+");
    if (mods & PRIME_MOD_SHIFT)
        buf_puts(&b, "Shift+");
    if (mods & PRIME_MOD_ALTGR)
        buf_puts(&b, "AltGr+");
    else if (mods & PRIME_MOD_ALT)
        buf_puts(&b, "Alt+");
    if (mods & PRIME_MOD_SUPER)
        buf_puts(&b, "Super+");

    if (key == PRIME_KEY_CHAR) {
        char u[4];
        uint32_t c = is_letter(code) ? code - 32 : code;
        size_t n = prime_utf8_encode(c, u);
        if (n == 0 || c < 0x20)
            buf_puts(&b, "?");
        else
            buf_put(&b, u, n);
    } else {
        buf_puts(&b, prime_key_name(key));
    }
    buf_end(&b);
    return b.len;
}

static bool lookup_key_name(prime_span_t s, prime_key_t *key)
{
    for (unsigned i = PRIME_KEY_SPACE; i < PRIME_KEY_MODIFIER; i++) {
        if (prime_span_eq(s, key_names[i])) {
            *key = (prime_key_t)i;
            return true;
        }
    }
    for (size_t i = 0; i < sizeof(key_aliases) / sizeof(key_aliases[0]); i++) {
        if (prime_span_eq(s, key_aliases[i].name)) {
            *key = key_aliases[i].key;
            return true;
        }
    }
    return false;
}

prime_status_t prime_key_binding_parse(const char *s, size_t len, prime_key_binding_t *out)
{
    unsigned mods = 0;
    size_t pos = 0;

    out->key = PRIME_KEY_NONE;
    out->mods = 0;
    out->code = 0;
    out->action = PRIME_ACTION_NONE;
    out->reserved = 0;

    /* Consume "Mod+" prefixes. A trailing '+' is the key itself ("Ctrl++"). */
    for (;;) {
        size_t plus = pos;
        while (plus < len && s[plus] != '+')
            plus++;
        if (plus >= len - 1 || plus == pos)
            break;
        prime_span_t tok = { s + pos, plus - pos };
        unsigned m = 0;
        for (size_t i = 0; i < sizeof(mod_names) / sizeof(mod_names[0]); i++) {
            if (prime_span_eq(tok, mod_names[i].name))
                m = mod_names[i].mod;
        }
        if (!m)
            return PRIME_E_FORMAT;
        mods |= m;
        pos = plus + 1;
    }

    prime_span_t k = { s + pos, len - pos };
    if (k.len == 0)
        return PRIME_E_FORMAT;

    prime_key_t key;
    uint32_t cp;
    if (prime_span_eq(k, "Comma") || prime_span_eq(k, "Plus")) {
        key = PRIME_KEY_CHAR;
        out->code = prime_span_eq(k, "Comma") ? ',' : '+';
    } else if (prime_utf8_decode(k.ptr, k.len, &cp) == k.len && cp != PRIME_UTF8_REPLACEMENT) {
        if (cp == ' ') {
            key = PRIME_KEY_SPACE;
        } else if (cp < 0x20 || cp == 0x7f) {
            return PRIME_E_FORMAT;
        } else {
            key = PRIME_KEY_CHAR;
            out->code = fold_code(cp);
        }
    } else if (!lookup_key_name(k, &key)) {
        return PRIME_E_FORMAT;
    }
    out->key = (uint16_t)key;
    out->mods = (uint16_t)mods;
    return PRIME_OK;
}

void prime_keymap_init(prime_keymap_t *km)
{
    km->count = 0;
    km->name[0] = '\0';
    km->errors = 0;
    km->first_error_line = 0;
}

prime_status_t prime_keymap_bind(prime_keymap_t *km, prime_action_t action,
                                 const prime_key_binding_t *binding)
{
    if (km->count >= PRIME_KEYMAP_MAX_BINDINGS)
        return PRIME_E_NOMEM;
    km->bindings[km->count] = *binding;
    km->bindings[km->count].action = (uint16_t)action;
    km->count++;
    return PRIME_OK;
}

void prime_keymap_unbind_action(prime_keymap_t *km, prime_action_t action)
{
    uint32_t w = 0;

    for (uint32_t r = 0; r < km->count; r++) {
        if (km->bindings[r].action != action)
            km->bindings[w++] = km->bindings[r];
    }
    km->count = w;
}

static bool binding_matches(const prime_key_binding_t *b, const prime_key_event_t *ev)
{
    unsigned mods = ev->mods & PRIME_MOD_MATCH_MASK;

    if (b->key != ev->key)
        return false;
    if (ev->key == PRIME_KEY_CHAR) {
        if (b->code != ev->code)
            return false;
        /* Shift is part of the character for non-letters ('!' vs '1'). */
        if (!is_letter(b->code))
            mods &= ~PRIME_MOD_SHIFT;
    }
    return b->mods == mods;
}

prime_action_t prime_keymap_lookup(const prime_keymap_t *km, const prime_key_event_t *ev)
{
    if (ev->key == PRIME_KEY_NONE || ev->key == PRIME_KEY_MODIFIER)
        return PRIME_ACTION_NONE;
    for (uint32_t i = 0; i < km->count; i++) {
        if (binding_matches(&km->bindings[i], ev))
            return (prime_action_t)km->bindings[i].action;
    }
    return PRIME_ACTION_NONE;
}

void prime_keymap_apply(const prime_keymap_t *km, prime_key_event_t *ev)
{
    ev->action = (uint16_t)prime_keymap_lookup(km, ev);
}

size_t prime_keymap_describe(const prime_keymap_t *km, prime_action_t action, char *out,
                             size_t size)
{
    struct buf b = { out, size, 0 };
    char tmp[48];
    bool first = true;

    for (uint32_t i = 0; i < km->count; i++) {
        const prime_key_binding_t *kb = &km->bindings[i];
        if (kb->action != action)
            continue;
        if (!first)
            buf_puts(&b, ", ");
        first = false;
        prime_key_format((prime_key_t)kb->key, kb->code, kb->mods, tmp, sizeof(tmp));
        buf_puts(&b, tmp);
    }
    buf_end(&b);
    return b.len;
}

/* ----------------------------------------------------------- INI loading */

struct load_ctx {
    prime_keymap_t *km;
    const char *section; /* "keymap" or "keymap.<platform>" */
    size_t section_len;
    bool override;       /* platform pass: first mention clears the action */
    bool cleared[PRIME_ACTION__COUNT];
    bool read_layout;
};

static void load_error(struct load_ctx *c, unsigned line)
{
    if (c->km->errors++ == 0)
        c->km->first_error_line = line;
}

static bool section_is(prime_span_t s, const char *name, size_t len)
{
    if (s.len != len)
        return false;
    for (size_t i = 0; i < len; i++) {
        char a = s.ptr[i], b = name[i];
        if (a >= 'A' && a <= 'Z')
            a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z')
            b = (char)(b + 32);
        if (a != b)
            return false;
    }
    return true;
}

static bool load_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                    unsigned line)
{
    struct load_ctx *c = user;

    if (c->read_layout && prime_span_eq(section, "layout") && prime_span_eq(key, "name")) {
        size_t n = value.len < sizeof(c->km->name) - 1 ? value.len : sizeof(c->km->name) - 1;
        for (size_t i = 0; i < n; i++)
            c->km->name[i] = value.ptr[i];
        c->km->name[n] = '\0';
        return true;
    }
    if (!section_is(section, c->section, c->section_len))
        return true;

    prime_action_t action = prime_action_from_name(key.ptr, key.len);
    if (action == PRIME_ACTION_NONE) {
        load_error(c, line);
        return true;
    }
    if (c->override && !c->cleared[action]) {
        prime_keymap_unbind_action(c->km, action);
        c->cleared[action] = true;
    }

    /* Comma-separated list of bindings; the comma key itself is "Comma". */
    size_t pos = 0;
    while (pos < value.len) {
        size_t end = pos;
        while (end < value.len && value.ptr[end] != ',')
            end++;
        size_t a = pos, z = end;
        while (a < z && (value.ptr[a] == ' ' || value.ptr[a] == '\t'))
            a++;
        while (z > a && (value.ptr[z - 1] == ' ' || value.ptr[z - 1] == '\t'))
            z--;
        if (z > a) {
            prime_key_binding_t b;
            if (prime_key_binding_parse(value.ptr + a, z - a, &b) != PRIME_OK ||
                prime_keymap_bind(c->km, action, &b) != PRIME_OK)
                load_error(c, line);
        }
        pos = end + 1;
    }
    return true;
}

prime_status_t prime_keymap_load_ini(prime_keymap_t *km, const char *text, size_t len,
                                     const char *platform)
{
    struct load_ctx c = { 0 };
    char sect[48] = "keymap";
    unsigned err_line = 0;

    prime_keymap_init(km);
    c.km = km;
    c.section = sect;
    c.section_len = 6;
    c.read_layout = true;
    if (prime_ini_parse(text, len, load_cb, &c, &err_line) != PRIME_OK) {
        if (km->errors++ == 0)
            km->first_error_line = err_line;
    }

    if (platform && platform[0]) {
        size_t n = 7, i = 0;
        sect[6] = '.';
        while (platform[i] && n < sizeof(sect) - 1)
            sect[n++] = platform[i++];
        sect[n] = '\0';
        c.section_len = n;
        c.override = true;
        c.read_layout = false;
        prime_ini_parse(text, len, load_cb, &c, NULL);
    }
    return km->errors ? PRIME_E_FORMAT : PRIME_OK;
}

static const char default_ini[] =
    "; PRIME keyboard layout and logical-action keymap: US ANSI.\n"
    "; Syntax: include/prime_layout.h ([keys]) and include/prime_keymap.h.\n"
    "; Conventions: plan.md section 7.2.\n"
    "; F6-F10 follow the MS-IME / Mozc / ATOK conventions and must not be\n"
    "; reassigned. F1-F5 are reserved for applications.\n"
    "\n"
    "[layout]\n"
    "name = US ANSI\n"
    "\n"
    "; HID usage = base shift [altgr [shift+altgr]]. The same keys and characters\n"
    "; as EDK2's UsbKbDxe default layout (0x31 and 0x32 both type \\ |), which is\n"
    "; also the firmware layout assumed when the firmware reports none.\n"
    "[keys]\n"
    "0x04 = a A\n"
    "0x05 = b B\n"
    "0x06 = c C\n"
    "0x07 = d D\n"
    "0x08 = e E\n"
    "0x09 = f F\n"
    "0x0a = g G\n"
    "0x0b = h H\n"
    "0x0c = i I\n"
    "0x0d = j J\n"
    "0x0e = k K\n"
    "0x0f = l L\n"
    "0x10 = m M\n"
    "0x11 = n N\n"
    "0x12 = o O\n"
    "0x13 = p P\n"
    "0x14 = q Q\n"
    "0x15 = r R\n"
    "0x16 = s S\n"
    "0x17 = t T\n"
    "0x18 = u U\n"
    "0x19 = v V\n"
    "0x1a = w W\n"
    "0x1b = x X\n"
    "0x1c = y Y\n"
    "0x1d = z Z\n"
    "0x1e = 1 !\n"
    "0x1f = 2 @\n"
    "0x20 = 3 U+0023\n"
    "0x21 = 4 $\n"
    "0x22 = 5 %\n"
    "0x23 = 6 ^\n"
    "0x24 = 7 &\n"
    "0x25 = 8 *\n"
    "0x26 = 9 (\n"
    "0x27 = 0 )\n"
    "0x2d = - _\n"
    "0x2e = = +\n"
    "0x2f = [ {\n"
    "0x30 = ] }\n"
    "0x31 = \\ |\n"
    "0x32 = \\ |\n"
    "0x33 = U+003B :\n"
    "0x34 = ' U+0022\n"
    "0x35 = ` ~\n"
    "0x36 = , <\n"
    "0x37 = . >\n"
    "0x38 = / ?\n"
    "\n"
    "[keymap]\n"
    "ime_toggle       = Zenkaku, Hangul, F12\n"
    "method_next      = F11\n"
    "punct_toggle     = Ctrl+.\n"
    "to_hiragana      = F6\n"
    "to_katakana      = F7, Muhenkan\n"
    "to_half_katakana = F8\n"
    "to_full_alnum    = F9\n"
    "to_half_alnum    = F10\n"
    "convert          = Space, Henkan\n"
    "candidate_prev   = Up\n"
    "candidate_next   = Down\n"
    "commit           = Enter\n"
    "cancel           = Esc\n"
    "segment_prev     = Left\n"
    "segment_next     = Right\n"
    "segment_shrink   = Shift+Left, Ctrl+K\n"
    "segment_expand   = Shift+Right, Ctrl+L\n"
    "page_prev        = PageUp\n"
    "page_next        = PageDown\n"
    "select_1         = 1\n"
    "select_2         = 2\n"
    "select_3         = 3\n"
    "select_4         = 4\n"
    "select_5         = 5\n"
    "select_6         = 6\n"
    "select_7         = 7\n"
    "select_8         = 8\n"
    "select_9         = 9\n"
    "backspace        = Backspace\n"
    "delete           = Delete\n"
    "\n"
    "; Firmware reports neither Zenkaku/Henkan/Muhenkan nor (reliably) Shift\n"
    "; state, so UEFI uses single F keys; Ctrl+K / Ctrl+L arrive as ASCII\n"
    "; control codes 0x0B / 0x0C even when the shift state is invalid.\n"
    "[keymap.uefi]\n"
    "punct_toggle     = Ctrl+., Ctrl+B\n"
    "ime_toggle       = F12\n"
    "convert          = Space\n"
    "to_katakana      = F7\n"
    "\n"
    "; Windows (PrimeTsf.dll): F11 / F12 belong to applications (full screen,\n"
    "; developer tools). A tap on Shift also toggles the IME there.\n"
    "[keymap.windows]\n"
    "ime_toggle       = Zenkaku, Hangul, Ctrl+Space\n"
    "method_next      = Ctrl+Shift+Space\n";

const char *prime_keymap_default_ini(void)
{
    return default_ini;
}

void prime_keymap_load_default(prime_keymap_t *km, const char *platform)
{
    prime_keymap_load_ini(km, default_ini, sizeof(default_ini) - 1, platform);
}
