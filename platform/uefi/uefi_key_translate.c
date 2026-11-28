/* SPDX-License-Identifier: MPL-2.0 */
#include "uefi_key_translate.h"

/* EFI scan codes (UEFI spec, "EFI Scan Codes for EFI_SIMPLE_TEXT_INPUT_PROTOCOL"). */
static prime_key_t scan_to_key(uint16_t scan)
{
    switch (scan) {
    case 0x01: return PRIME_KEY_UP;
    case 0x02: return PRIME_KEY_DOWN;
    case 0x03: return PRIME_KEY_RIGHT;
    case 0x04: return PRIME_KEY_LEFT;
    case 0x05: return PRIME_KEY_HOME;
    case 0x06: return PRIME_KEY_END;
    case 0x07: return PRIME_KEY_INSERT;
    case 0x08: return PRIME_KEY_DELETE;
    case 0x09: return PRIME_KEY_PAGE_UP;
    case 0x0a: return PRIME_KEY_PAGE_DOWN;
    case 0x15: return PRIME_KEY_F11;
    case 0x16: return PRIME_KEY_F12;
    case 0x17: return PRIME_KEY_ESCAPE;
    case 0x48: return PRIME_KEY_PAUSE;
    default:
        break;
    }
    if (scan >= 0x0b && scan <= 0x14) /* SCAN_F1 .. SCAN_F10 */
        return (prime_key_t)(PRIME_KEY_F1 + (scan - 0x0b));
    if (scan >= 0x68 && scan <= 0x73) /* SCAN_F13 .. SCAN_F24 */
        return (prime_key_t)(PRIME_KEY_F13 + (scan - 0x68));
    return PRIME_KEY_NONE;
}

bool prime_uefi_translate_key(uint16_t scan, uint16_t unicode, uint32_t shift_state,
                              uint8_t toggle_state, prime_key_source_t source,
                              prime_key_event_t *ev)
{
    unsigned mods = 0;
    bool shift_valid = (shift_state & PRIME_EFI_SHIFT_STATE_VALID) != 0;

    *ev = (prime_key_event_t){ 0 };
    ev->source = (uint16_t)source;
    ev->raw_scan = scan;
    ev->raw_char = unicode;
    ev->raw_shift = shift_state;
    ev->raw_toggle = toggle_state;

    if (shift_valid) {
        if (shift_state & (PRIME_EFI_LEFT_SHIFT_PRESSED | PRIME_EFI_RIGHT_SHIFT_PRESSED))
            mods |= PRIME_MOD_SHIFT;
        if (shift_state & (PRIME_EFI_LEFT_CONTROL_PRESSED | PRIME_EFI_RIGHT_CONTROL_PRESSED))
            mods |= PRIME_MOD_CTRL;
        if (shift_state & PRIME_EFI_LEFT_ALT_PRESSED)
            mods |= PRIME_MOD_ALT;
        if (shift_state & PRIME_EFI_RIGHT_ALT_PRESSED)
            mods |= PRIME_MOD_ALT | PRIME_MOD_ALTGR;
        if (shift_state & (PRIME_EFI_LEFT_LOGO_PRESSED | PRIME_EFI_RIGHT_LOGO_PRESSED))
            mods |= PRIME_MOD_SUPER;
    } else {
        mods |= PRIME_MOD_UNKNOWN;
    }
    if (toggle_state & PRIME_EFI_TOGGLE_STATE_VALID) {
        if (toggle_state & PRIME_EFI_CAPS_LOCK_ACTIVE)
            mods |= PRIME_MOD_CAPS_LOCK;
        if (toggle_state & PRIME_EFI_NUM_LOCK_ACTIVE)
            mods |= PRIME_MOD_NUM_LOCK;
        if (toggle_state & PRIME_EFI_SCROLL_LOCK_ACTIVE)
            mods |= PRIME_MOD_SCROLL_LOCK;
    }

    if (scan != 0) {
        ev->key = (uint16_t)scan_to_key(scan);
        ev->mods = (uint16_t)mods;
        return ev->key != PRIME_KEY_NONE;
    }

    uint32_t c = unicode;
    switch (c) {
    case 0x0000:
        /* Partial keystroke: only reported with EFI_KEY_STATE_EXPOSED. */
        ev->mods = (uint16_t)mods;
        if (shift_valid) {
            ev->key = PRIME_KEY_MODIFIER;
            ev->flags = PRIME_KEYF_PARTIAL;
            return true;
        }
        return false;
    case 0x08:
    case 0x7f: /* DEL: Backspace on many serial terminals */
        ev->key = PRIME_KEY_BACKSPACE;
        break;
    case 0x09:
        ev->key = PRIME_KEY_TAB;
        break;
    case 0x0a:
    case 0x0d:
        ev->key = PRIME_KEY_ENTER;
        break;
    case 0x1b:
        ev->key = PRIME_KEY_ESCAPE;
        break;
    case 0x20:
        ev->key = PRIME_KEY_SPACE;
        ev->text = ' ';
        break;
    default:
        if (c < 0x20) {
            /* ASCII control code: Ctrl+A..Ctrl+Z, Ctrl+\ ] ^ _ (plan.md §7.2). */
            ev->key = PRIME_KEY_CHAR;
            ev->code = c <= 0x1a ? 'a' + (c - 1) : "\\]^_"[c - 0x1c];
            ev->flags = PRIME_KEYF_CTRL_CODE;
            mods |= PRIME_MOD_CTRL;
        } else {
            ev->key = PRIME_KEY_CHAR;
            ev->code = (c >= 'A' && c <= 'Z') ? c + 32 : c;
            ev->text = c;
        }
        break;
    }

    /* Ctrl / Alt / Super chords type nothing (AltGr still does). */
    if ((mods & (PRIME_MOD_CTRL | PRIME_MOD_SUPER)) ||
        ((mods & PRIME_MOD_ALT) && !(mods & PRIME_MOD_ALTGR)))
        ev->text = 0;
    ev->mods = (uint16_t)mods;
    return true;
}
