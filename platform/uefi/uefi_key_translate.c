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

/* ------------------------------------------------------------ HII layout */

/*
 * USB HID usage of each EFI_KEY (UEFI spec, "EFI_KEY"; the physical key
 * positions of EDK2's UsbKbDxe). Index = EFI_KEY value.
 */
static const uint8_t efi_key_usage[] = {
    0xe0, 0xe3, 0xe2, 0x2c, 0xe6, 0xe7, 0x65, 0xe4, 0x50, 0x51, /* LCtrl .. Down */
    0x4f, 0x62, 0x63, 0x28, 0xe1, 0x64, 0x1d, 0x1b, 0x06, 0x19, /* Right .. B4 */
    0x05, 0x11, 0x10, 0x36, 0x37, 0x38, 0xe5, 0x52, 0x59, 0x5a, /* B5 .. Two */
    0x5b, 0x39, 0x04, 0x16, 0x07, 0x09, 0x0a, 0x0b, 0x0d, 0x0e, /* Three .. C8 */
    0x0f, 0x33, 0x34, 0x32, 0x5c, 0x5d, 0x5e, 0x57, 0x2b, 0x14, /* C9 .. D1 */
    0x1a, 0x08, 0x15, 0x17, 0x1c, 0x18, 0x0c, 0x12, 0x13, 0x2f, /* D2 .. D11 */
    0x30, 0x31, 0x4c, 0x4d, 0x4e, 0x5f, 0x60, 0x61, 0x35, 0x1e, /* D12 .. E1 */
    0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x2d, /* E2 .. E11 */
    0x2e, 0x2a, 0x49, 0x4a, 0x4b, 0x53, 0x54, 0x55, 0x56, 0x29, /* E12 .. Esc */
    0x3a, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x41, 0x42, 0x43, /* F1 .. F10 */
    0x44, 0x45, 0x46, 0x47, 0x48,                               /* F11 .. Pause */
};

#define HII_LAYOUT_HEADER     23 /* UINT16 length, GUID, UINT32 offset, UINT8 count */
#define HII_KEY_DESCRIPTOR    16
#define EFI_NULL_MODIFIER_    0x0000u
#define EFI_NS_KEY_MODIFIER_  0x0014u
#define EFI_AFFECTED_BY_CAPS_ 0x0002u

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

prime_status_t prime_uefi_layout_from_hii(const void *data, size_t len, prime_layout_t *out)
{
    const uint8_t *p = data;
    bool any = false;

    prime_layout_init(out);
    if (len < HII_LAYOUT_HEADER)
        return PRIME_E_FORMAT;
    size_t total = rd16(p);
    unsigned count = p[22];
    if (total < HII_LAYOUT_HEADER || total > len ||
        HII_LAYOUT_HEADER + (size_t)count * HII_KEY_DESCRIPTOR > total)
        return PRIME_E_FORMAT;

    for (unsigned i = 0; i < count; i++) {
        const uint8_t *d = p + HII_LAYOUT_HEADER + (size_t)i * HII_KEY_DESCRIPTOR;
        uint32_t key = rd32(d);
        uint16_t modifier = rd16(d + 12), affected = rd16(d + 14);
        if (modifier != EFI_NULL_MODIFIER_ && modifier != EFI_NS_KEY_MODIFIER_)
            continue;
        if (key >= sizeof(efi_key_usage))
            continue;
        unsigned usage = efi_key_usage[key];
        if (usage >= 0x54 && usage <= 0x63) /* keypad */
            continue;
        uint32_t ch[PRIME_LAYOUT_LEVELS];
        bool printable = false;
        for (unsigned j = 0; j < PRIME_LAYOUT_LEVELS; j++) {
            uint32_t c = rd16(d + 4 + 2 * j);
            /* Space, Enter, Tab, Backspace, Esc are keys, not characters. */
            if (c <= 0x20 || c == 0x7f || (c >= 0xd800 && c <= 0xdfff))
                c = 0;
            ch[j] = c;
            printable |= c != 0;
        }
        if (!printable)
            continue;
        prime_layout_set_key(out, usage, ch, (affected & EFI_AFFECTED_BY_CAPS_) != 0);
        any = true;
    }
    if (!any)
        return PRIME_E_NOT_FOUND;
    static const char name[] = "firmware (HII)";
    for (size_t i = 0; i < sizeof(name); i++)
        out->name[i] = name[i];
    return PRIME_OK;
}
