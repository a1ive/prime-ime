/* SPDX-License-Identifier: MPL-2.0 */
#include "sdl_key_translate.h"

static bool printable(SDL_Keycode c)
{
    return c >= 0x20 && c != 0x7f && !(c & (SDLK_SCANCODE_MASK | SDLK_EXTENDED_MASK));
}

static prime_key_t special_key(SDL_Scancode sc, SDL_Keycode base)
{
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12)
        return (prime_key_t)(PRIME_KEY_F1 + (sc - SDL_SCANCODE_F1));
    if (sc >= SDL_SCANCODE_F13 && sc <= SDL_SCANCODE_F24)
        return (prime_key_t)(PRIME_KEY_F13 + (sc - SDL_SCANCODE_F13));

    switch (sc) {
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_RETURN2:
    case SDL_SCANCODE_KP_ENTER: return PRIME_KEY_ENTER;
    case SDL_SCANCODE_ESCAPE: return PRIME_KEY_ESCAPE;
    case SDL_SCANCODE_BACKSPACE: return PRIME_KEY_BACKSPACE;
    case SDL_SCANCODE_TAB: return PRIME_KEY_TAB;
    case SDL_SCANCODE_SPACE: return PRIME_KEY_SPACE;
    case SDL_SCANCODE_INSERT: return PRIME_KEY_INSERT;
    case SDL_SCANCODE_DELETE: return PRIME_KEY_DELETE;
    case SDL_SCANCODE_HOME: return PRIME_KEY_HOME;
    case SDL_SCANCODE_END: return PRIME_KEY_END;
    case SDL_SCANCODE_PAGEUP: return PRIME_KEY_PAGE_UP;
    case SDL_SCANCODE_PAGEDOWN: return PRIME_KEY_PAGE_DOWN;
    case SDL_SCANCODE_UP: return PRIME_KEY_UP;
    case SDL_SCANCODE_DOWN: return PRIME_KEY_DOWN;
    case SDL_SCANCODE_LEFT: return PRIME_KEY_LEFT;
    case SDL_SCANCODE_RIGHT: return PRIME_KEY_RIGHT;
    case SDL_SCANCODE_PRINTSCREEN: return PRIME_KEY_PRINT_SCREEN;
    case SDL_SCANCODE_SCROLLLOCK: return PRIME_KEY_SCROLL_LOCK;
    case SDL_SCANCODE_PAUSE: return PRIME_KEY_PAUSE;
    case SDL_SCANCODE_APPLICATION:
    case SDL_SCANCODE_MENU: return PRIME_KEY_MENU;
    /* International keys (USB HID usage names). */
    case SDL_SCANCODE_LANG5: return PRIME_KEY_ZENKAKU_HANKAKU;
    case SDL_SCANCODE_INTERNATIONAL2:
    case SDL_SCANCODE_LANG3:
    case SDL_SCANCODE_LANG4: return PRIME_KEY_KATAKANA_HIRAGANA;
    case SDL_SCANCODE_INTERNATIONAL4: return PRIME_KEY_HENKAN;
    case SDL_SCANCODE_INTERNATIONAL5: return PRIME_KEY_MUHENKAN;
    case SDL_SCANCODE_LANG1: return PRIME_KEY_HANGUL;
    case SDL_SCANCODE_LANG2: return PRIME_KEY_HANJA;
    case SDL_SCANCODE_GRAVE:
        /*
         * On a JIS keyboard the Hankaku/Zenkaku key sits where ANSI has
         * grave; the Japanese layout maps it to no character.
         */
        return printable(base) ? PRIME_KEY_NONE : PRIME_KEY_ZENKAKU_HANKAKU;
    default:
        return PRIME_KEY_NONE;
    }
}

/* Keypad keys: digits/operators when they type, navigation otherwise. */
static bool keypad_key(SDL_Scancode sc, bool numlock, prime_key_t *key, uint32_t *ch)
{
    static const struct {
        SDL_Scancode sc;
        char ch;
        prime_key_t nav;
    } kp[] = {
        { SDL_SCANCODE_KP_0, '0', PRIME_KEY_INSERT },
        { SDL_SCANCODE_KP_1, '1', PRIME_KEY_END },
        { SDL_SCANCODE_KP_2, '2', PRIME_KEY_DOWN },
        { SDL_SCANCODE_KP_3, '3', PRIME_KEY_PAGE_DOWN },
        { SDL_SCANCODE_KP_4, '4', PRIME_KEY_LEFT },
        { SDL_SCANCODE_KP_5, '5', PRIME_KEY_NONE },
        { SDL_SCANCODE_KP_6, '6', PRIME_KEY_RIGHT },
        { SDL_SCANCODE_KP_7, '7', PRIME_KEY_HOME },
        { SDL_SCANCODE_KP_8, '8', PRIME_KEY_UP },
        { SDL_SCANCODE_KP_9, '9', PRIME_KEY_PAGE_UP },
        { SDL_SCANCODE_KP_PERIOD, '.', PRIME_KEY_DELETE },
        { SDL_SCANCODE_KP_DIVIDE, '/', PRIME_KEY_CHAR },
        { SDL_SCANCODE_KP_MULTIPLY, '*', PRIME_KEY_CHAR },
        { SDL_SCANCODE_KP_MINUS, '-', PRIME_KEY_CHAR },
        { SDL_SCANCODE_KP_PLUS, '+', PRIME_KEY_CHAR },
    };

    for (size_t i = 0; i < sizeof(kp) / sizeof(kp[0]); i++) {
        if (kp[i].sc != sc)
            continue;
        if (numlock || kp[i].nav == PRIME_KEY_CHAR) {
            *key = PRIME_KEY_CHAR;
            *ch = (uint32_t)kp[i].ch;
        } else {
            *key = kp[i].nav;
            *ch = 0;
        }
        return true;
    }
    return false;
}

bool prime_sdl_translate_key(SDL_Scancode sc, SDL_Keycode keycode, SDL_Keymod mod,
                             uint16_t raw, bool repeat, prime_key_event_t *ev)
{
    unsigned mods = 0;

    *ev = (prime_key_event_t){ 0 };
    ev->source = PRIME_KEY_SOURCE_SDL;
    ev->raw_scan = (uint32_t)sc;
    ev->raw_char = (uint32_t)keycode;
    ev->raw_shift = (uint32_t)mod;
    ev->raw_toggle = raw;
    if (repeat)
        ev->flags |= PRIME_KEYF_REPEAT;

    if (mod & SDL_KMOD_SHIFT)
        mods |= PRIME_MOD_SHIFT;
    if (mod & SDL_KMOD_CTRL)
        mods |= PRIME_MOD_CTRL;
    if (mod & SDL_KMOD_LALT)
        mods |= PRIME_MOD_ALT;
    if (mod & (SDL_KMOD_RALT | SDL_KMOD_MODE))
        mods |= PRIME_MOD_ALT | PRIME_MOD_ALTGR;
    if (mod & SDL_KMOD_GUI)
        mods |= PRIME_MOD_SUPER;
    if (mod & SDL_KMOD_CAPS)
        mods |= PRIME_MOD_CAPS_LOCK;
    if (mod & SDL_KMOD_NUM)
        mods |= PRIME_MOD_NUM_LOCK;
    if (mod & SDL_KMOD_SCROLL)
        mods |= PRIME_MOD_SCROLL_LOCK;
#ifdef _WIN32
    /* Windows reports AltGr as LCtrl + RAlt. */
    if ((mod & SDL_KMOD_RALT) && (mod & SDL_KMOD_LCTRL) && !(mod & SDL_KMOD_RCTRL))
        mods &= ~PRIME_MOD_CTRL;
#endif
    ev->mods = (uint16_t)mods;

    switch (sc) {
    case SDL_SCANCODE_LSHIFT: case SDL_SCANCODE_RSHIFT:
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL:
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT:
    case SDL_SCANCODE_LGUI: case SDL_SCANCODE_RGUI:
    case SDL_SCANCODE_CAPSLOCK: case SDL_SCANCODE_NUMLOCKCLEAR:
        ev->key = PRIME_KEY_MODIFIER;
        ev->flags |= PRIME_KEYF_PARTIAL;
        return true;
    default:
        break;
    }

    SDL_Keycode base = SDL_GetKeyFromScancode(sc, SDL_KMOD_NONE, false);
    prime_key_t key = special_key(sc, base);
    uint32_t ch = 0;

    if (key == PRIME_KEY_SPACE) {
        ch = ' ';
    } else if (key == PRIME_KEY_NONE) {
        if (keypad_key(sc, (mod & SDL_KMOD_NUM) != 0, &key, &ch)) {
            ev->flags |= PRIME_KEYF_KEYPAD;
        } else {
            /* Character produced by the current layout, with Shift/Caps/AltGr. */
            SDL_Keycode c = SDL_GetKeyFromScancode(
                sc, (SDL_Keymod)(mod & (SDL_KMOD_SHIFT | SDL_KMOD_CAPS | SDL_KMOD_MODE)), false);
            if (!printable(c))
                return false;
            key = PRIME_KEY_CHAR;
            ch = (uint32_t)c;
        }
    }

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
