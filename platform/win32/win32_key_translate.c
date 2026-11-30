/* SPDX-License-Identifier: MPL-2.0 */
#include "win32_key_translate.h"

/* Virtual-key codes (winuser.h), spelled out to stay header-independent. */
enum {
    VK_BACK = 0x08, VK_TAB = 0x09, VK_RETURN = 0x0d,
    VK_SHIFT = 0x10, VK_CONTROL = 0x11, VK_MENU = 0x12, VK_PAUSE = 0x13, VK_CAPITAL = 0x14,
    VK_KANA = 0x15 /* VK_HANGUL */, VK_KANJI = 0x19 /* VK_HANJA */, VK_ESCAPE = 0x1b, VK_CONVERT = 0x1c, VK_NONCONVERT = 0x1d,
    VK_SPACE = 0x20, VK_PRIOR = 0x21, VK_NEXT = 0x22, VK_END = 0x23, VK_HOME = 0x24,
    VK_LEFT = 0x25, VK_UP = 0x26, VK_RIGHT = 0x27, VK_DOWN = 0x28,
    VK_SNAPSHOT = 0x2c, VK_INSERT = 0x2d, VK_DELETE = 0x2e,
    VK_LWIN = 0x5b, VK_RWIN = 0x5c, VK_APPS = 0x5d,
    VK_NUMPAD0 = 0x60, VK_NUMPAD9 = 0x69, VK_MULTIPLY = 0x6a, VK_ADD = 0x6b,
    VK_SUBTRACT = 0x6d, VK_DECIMAL = 0x6e, VK_DIVIDE = 0x6f,
    VK_F1 = 0x70, VK_F24 = 0x87, VK_NUMLOCK = 0x90, VK_SCROLL = 0x91,
    VK_LSHIFT = 0xa0, VK_RSHIFT = 0xa1, VK_LCONTROL = 0xa2, VK_RCONTROL = 0xa3,
    VK_LMENU = 0xa4, VK_RMENU = 0xa5,
    /* Japanese keyboard (kbd106): Eisu, Katakana, Hiragana, Hankaku, Zenkaku. */
    VK_DBE_ALPHANUMERIC = 0xf0, VK_DBE_KATAKANA = 0xf1, VK_DBE_HIRAGANA = 0xf2,
    VK_DBE_SBCSCHAR = 0xf3, VK_DBE_DBCSCHAR = 0xf4,
};

static bool down(const uint8_t *ks, uint32_t vk)
{
    return (ks[vk] & 0x80) != 0;
}

bool prime_win32_is_modifier(uint32_t vk)
{
    switch (vk) {
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
    case VK_MENU: case VK_LMENU: case VK_RMENU:
    case VK_LWIN: case VK_RWIN:
    case VK_CAPITAL: case VK_NUMLOCK:
        return true;
    default:
        return false;
    }
}

static unsigned modifiers(const uint8_t *ks)
{
    unsigned mods = 0;
    if (down(ks, VK_SHIFT))
        mods |= PRIME_MOD_SHIFT;
    if (down(ks, VK_CONTROL))
        mods |= PRIME_MOD_CTRL;
    if (down(ks, VK_MENU))
        mods |= PRIME_MOD_ALT;
    if (down(ks, VK_LWIN) || down(ks, VK_RWIN))
        mods |= PRIME_MOD_SUPER;
    /* Windows reports AltGr as LCtrl + RAlt. */
    if (down(ks, VK_RMENU) && down(ks, VK_LCONTROL) && !down(ks, VK_RCONTROL)) {
        mods |= PRIME_MOD_ALT | PRIME_MOD_ALTGR;
        if (!down(ks, VK_LMENU))
            mods &= ~PRIME_MOD_CTRL;
    }
    if (ks[VK_CAPITAL] & 1)
        mods |= PRIME_MOD_CAPS_LOCK;
    if (ks[VK_NUMLOCK] & 1)
        mods |= PRIME_MOD_NUM_LOCK;
    if (ks[VK_SCROLL] & 1)
        mods |= PRIME_MOD_SCROLL_LOCK;
    return mods;
}

static prime_key_t special_key(uint32_t vk)
{
    if (vk >= VK_F1 && vk <= VK_F24)
        return (prime_key_t)(PRIME_KEY_F1 + (vk - VK_F1));
    switch (vk) {
    case VK_RETURN: return PRIME_KEY_ENTER;
    case VK_ESCAPE: return PRIME_KEY_ESCAPE;
    case VK_BACK: return PRIME_KEY_BACKSPACE;
    case VK_TAB: return PRIME_KEY_TAB;
    case VK_SPACE: return PRIME_KEY_SPACE;
    case VK_INSERT: return PRIME_KEY_INSERT;
    case VK_DELETE: return PRIME_KEY_DELETE;
    case VK_HOME: return PRIME_KEY_HOME;
    case VK_END: return PRIME_KEY_END;
    case VK_PRIOR: return PRIME_KEY_PAGE_UP;
    case VK_NEXT: return PRIME_KEY_PAGE_DOWN;
    case VK_UP: return PRIME_KEY_UP;
    case VK_DOWN: return PRIME_KEY_DOWN;
    case VK_LEFT: return PRIME_KEY_LEFT;
    case VK_RIGHT: return PRIME_KEY_RIGHT;
    case VK_SNAPSHOT: return PRIME_KEY_PRINT_SCREEN;
    case VK_SCROLL: return PRIME_KEY_SCROLL_LOCK;
    case VK_PAUSE: return PRIME_KEY_PAUSE;
    case VK_APPS: return PRIME_KEY_MENU;
    /* VK_KANJI is also Alt+` on a US keyboard with a Japanese profile. */
    case VK_KANJI:
    case VK_DBE_SBCSCHAR:
    case VK_DBE_DBCSCHAR: return PRIME_KEY_ZENKAKU_HANKAKU;
    case VK_KANA:
    case VK_DBE_KATAKANA:
    case VK_DBE_HIRAGANA: return PRIME_KEY_KATAKANA_HIRAGANA;
    case VK_DBE_ALPHANUMERIC: return PRIME_KEY_EISU;
    case VK_CONVERT: return PRIME_KEY_HENKAN;
    case VK_NONCONVERT: return PRIME_KEY_MUHENKAN;
    default: return PRIME_KEY_NONE;
    }
}

/* Character of a keypad key with Num Lock on (the layout's text if any:
 * the decimal key types ',' in some locales). */
static uint32_t keypad_char(uint32_t vk)
{
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return '0' + (vk - VK_NUMPAD0);
    switch (vk) {
    case VK_MULTIPLY: return '*';
    case VK_ADD: return '+';
    case VK_SUBTRACT: return '-';
    case VK_DECIMAL: return '.';
    case VK_DIVIDE: return '/';
    default: return 0;
    }
}

static bool printable(uint32_t c)
{
    return c >= 0x20 && c != 0x7f && !(c >= 0x80 && c < 0xa0) && c <= 0x10ffff &&
           !(c >= 0xd800 && c <= 0xdfff);
}

bool prime_win32_translate_key(const prime_win32_key_t *k, prime_key_event_t *ev)
{
    const uint8_t *ks = k->key_state;
    unsigned mods = modifiers(ks);

    *ev = (prime_key_event_t){ 0 };
    ev->source = PRIME_KEY_SOURCE_WIN32;
    ev->raw_scan = (k->scan & 0xff) | (k->extended ? 0x100u : 0);
    ev->raw_char = k->vk;
    ev->raw_shift = mods;
    ev->raw_toggle = k->text;
    if (k->repeat)
        ev->flags |= PRIME_KEYF_REPEAT;

    if (prime_win32_is_modifier(k->vk)) {
        ev->mods = (uint16_t)mods;
        ev->key = PRIME_KEY_MODIFIER;
        ev->flags |= PRIME_KEYF_PARTIAL;
        return true;
    }

    prime_key_t key = special_key(k->vk);
    uint32_t ch = 0;
    if (k->korean && k->vk == VK_KANA)
        key = PRIME_KEY_HANGUL;
    else if (k->korean && k->vk == VK_KANJI)
        key = PRIME_KEY_HANJA;
    if (key == PRIME_KEY_ZENKAKU_HANKAKU || key == PRIME_KEY_KATAKANA_HIRAGANA ||
        key == PRIME_KEY_EISU || key == PRIME_KEY_HANGUL || key == PRIME_KEY_HANJA) {
        /* Toggle keys: whatever modifier produced them (Alt+`). */
        mods &= PRIME_MOD_CAPS_LOCK | PRIME_MOD_NUM_LOCK | PRIME_MOD_SCROLL_LOCK;
    } else if (key == PRIME_KEY_SPACE) {
        ch = ' ';
    } else if (key != PRIME_KEY_NONE) {
        /* Navigation keys of the keypad (Num Lock off) are not extended. */
        if (k->vk >= VK_PRIOR && k->vk <= VK_DELETE && !k->extended)
            ev->flags |= PRIME_KEYF_KEYPAD;
        if (k->vk == VK_RETURN && k->extended)
            ev->flags |= PRIME_KEYF_KEYPAD;
    } else if ((ch = keypad_char(k->vk)) != 0) {
        key = PRIME_KEY_CHAR;
        if (printable(k->text))
            ch = k->text;
        ev->flags |= PRIME_KEYF_KEYPAD;
    } else {
        if (!printable(k->text))
            return false;
        key = PRIME_KEY_CHAR;
        ch = k->text;
    }

    ev->mods = (uint16_t)mods;
    ev->key = (uint16_t)key;
    if (key == PRIME_KEY_CHAR) {
        ev->code = (ch >= 'A' && ch <= 'Z') ? ch + 32 : ch;
        ev->text = ch;
    } else if (key == PRIME_KEY_SPACE) {
        ev->text = ' ';
    }
    if ((mods & (PRIME_MOD_CTRL | PRIME_MOD_SUPER)) ||
        ((mods & PRIME_MOD_ALT) && !(mods & PRIME_MOD_ALTGR)))
        ev->text = 0;
    return true;
}
