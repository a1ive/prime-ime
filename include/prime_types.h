/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * PRIME basic types: status codes, normalized key events, logical actions.
 *
 * Platform layers (UEFI, SDL, ...) translate their native keyboard input
 * into prime_key_event_t. A keymap (layouts/NAME.ini) then attaches a logical
 * action to the event. The IME core only interprets logical actions plus
 * the character a key produces; it never sees physical scan codes.
 */
#ifndef PRIME_TYPES_H
#define PRIME_TYPES_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PRIME_VERSION_MAJOR 0
#define PRIME_VERSION_MINOR 1
#define PRIME_VERSION_PATCH 0
#define PRIME_VERSION_STRING "0.1.0"

typedef enum prime_status {
    PRIME_OK = 0,
    PRIME_E_INVALID = -1,
    PRIME_E_NOMEM = -2,
    PRIME_E_NOT_FOUND = -3,
    PRIME_E_FORMAT = -4,
    PRIME_E_BUFFER_TOO_SMALL = -5,
    PRIME_E_IO = -6,
    PRIME_E_UNSUPPORTED = -7,
    PRIME_E_BUSY = -8,
} prime_status_t;

/* ------------------------------------------------------------------ keys */

/*
 * Normalized keys. Keys that type a character use PRIME_KEY_CHAR and carry
 * the character in prime_key_event_t.code.
 */
typedef enum prime_key {
    PRIME_KEY_NONE = 0,
    PRIME_KEY_CHAR,
    PRIME_KEY_SPACE,
    PRIME_KEY_ENTER,
    PRIME_KEY_TAB,
    PRIME_KEY_BACKSPACE,
    PRIME_KEY_ESCAPE,
    PRIME_KEY_INSERT,
    PRIME_KEY_DELETE,
    PRIME_KEY_HOME,
    PRIME_KEY_END,
    PRIME_KEY_PAGE_UP,
    PRIME_KEY_PAGE_DOWN,
    PRIME_KEY_UP,
    PRIME_KEY_DOWN,
    PRIME_KEY_LEFT,
    PRIME_KEY_RIGHT,
    PRIME_KEY_F1,
    PRIME_KEY_F2,
    PRIME_KEY_F3,
    PRIME_KEY_F4,
    PRIME_KEY_F5,
    PRIME_KEY_F6,
    PRIME_KEY_F7,
    PRIME_KEY_F8,
    PRIME_KEY_F9,
    PRIME_KEY_F10,
    PRIME_KEY_F11,
    PRIME_KEY_F12,
    PRIME_KEY_F13,
    PRIME_KEY_F14,
    PRIME_KEY_F15,
    PRIME_KEY_F16,
    PRIME_KEY_F17,
    PRIME_KEY_F18,
    PRIME_KEY_F19,
    PRIME_KEY_F20,
    PRIME_KEY_F21,
    PRIME_KEY_F22,
    PRIME_KEY_F23,
    PRIME_KEY_F24,
    PRIME_KEY_PRINT_SCREEN,
    PRIME_KEY_SCROLL_LOCK,
    PRIME_KEY_PAUSE,
    PRIME_KEY_MENU,
    /* International / IME keys (usually unavailable through UEFI). */
    PRIME_KEY_ZENKAKU_HANKAKU,
    PRIME_KEY_HENKAN,
    PRIME_KEY_MUHENKAN,
    PRIME_KEY_KATAKANA_HIRAGANA,
    PRIME_KEY_EISU,
    PRIME_KEY_HANGUL,
    PRIME_KEY_HANJA,
    /* A modifier key alone (partial keystroke / key-up of a modifier). */
    PRIME_KEY_MODIFIER,
    PRIME_KEY__COUNT
} prime_key_t;

/* Modifier and lock state, prime_key_event_t.mods. */
#define PRIME_MOD_SHIFT       0x0001u
#define PRIME_MOD_CTRL        0x0002u
#define PRIME_MOD_ALT         0x0004u
#define PRIME_MOD_SUPER       0x0008u
#define PRIME_MOD_ALTGR       0x0010u /* right Alt; also sets PRIME_MOD_ALT */
#define PRIME_MOD_CAPS_LOCK   0x0100u
#define PRIME_MOD_NUM_LOCK    0x0200u
#define PRIME_MOD_SCROLL_LOCK 0x0400u
/*
 * The platform could not report modifier state (UEFI firmware without
 * EFI_SHIFT_STATE_VALID). Only modifiers that can be inferred (Ctrl from an
 * ASCII control code) are set. Bindings that need Shift/Alt cannot match.
 */
#define PRIME_MOD_UNKNOWN     0x8000u
/* Modifiers that take part in keymap matching. */
#define PRIME_MOD_MATCH_MASK  (PRIME_MOD_SHIFT | PRIME_MOD_CTRL | PRIME_MOD_ALT | PRIME_MOD_SUPER)

/* prime_key_event_t.flags */
#define PRIME_KEYF_REPEAT     0x0001u /* auto-repeat (when the platform can tell) */
#define PRIME_KEYF_PARTIAL    0x0002u /* modifier-only report, no key */
#define PRIME_KEYF_CTRL_CODE  0x0004u /* derived from an ASCII control code */
#define PRIME_KEYF_KEYPAD     0x0008u /* key on the numeric keypad */
#define PRIME_KEYF_REMAPPED   0x0010u /* character replaced by layout compensation */

/* Which platform produced an event (for decoding the raw_* fields). */
typedef enum prime_key_source {
    PRIME_KEY_SOURCE_UNKNOWN = 0,
    PRIME_KEY_SOURCE_UEFI_TEXT_INPUT_EX,
    PRIME_KEY_SOURCE_UEFI_TEXT_INPUT,
    PRIME_KEY_SOURCE_SDL,
    PRIME_KEY_SOURCE_WIN32, /* raw_scan: scan code | 0x100 extended, raw_char: VK */
} prime_key_source_t;

/* ------------------------------------------------------- logical actions */

typedef enum prime_action {
    PRIME_ACTION_NONE = 0,
    PRIME_ACTION_IME_TOGGLE,         /* IME on/off */
    PRIME_ACTION_METHOD_NEXT,        /* next input method */
    PRIME_ACTION_TO_HIRAGANA,        /* F6 */
    PRIME_ACTION_TO_KATAKANA,        /* F7 / Muhenkan */
    PRIME_ACTION_TO_HALF_KATAKANA,   /* F8 */
    PRIME_ACTION_TO_FULL_ALNUM,      /* F9 */
    PRIME_ACTION_TO_HALF_ALNUM,      /* F10 */
    PRIME_ACTION_CONVERT,            /* convert / next candidate */
    PRIME_ACTION_CANDIDATE_PREV,
    PRIME_ACTION_CANDIDATE_NEXT,
    PRIME_ACTION_COMMIT,
    PRIME_ACTION_CANCEL,
    PRIME_ACTION_SEGMENT_PREV,
    PRIME_ACTION_SEGMENT_NEXT,
    PRIME_ACTION_SEGMENT_SHRINK,
    PRIME_ACTION_SEGMENT_EXPAND,
    PRIME_ACTION_PAGE_PREV,
    PRIME_ACTION_PAGE_NEXT,
    PRIME_ACTION_SELECT_1,
    PRIME_ACTION_SELECT_2,
    PRIME_ACTION_SELECT_3,
    PRIME_ACTION_SELECT_4,
    PRIME_ACTION_SELECT_5,
    PRIME_ACTION_SELECT_6,
    PRIME_ACTION_SELECT_7,
    PRIME_ACTION_SELECT_8,
    PRIME_ACTION_SELECT_9,
    PRIME_ACTION_BACKSPACE,
    PRIME_ACTION_DELETE,
    PRIME_ACTION_PUNCT_TOGGLE,       /* Chinese / ASCII punctuation */
    PRIME_ACTION__COUNT
} prime_action_t;

/* ------------------------------------------------------------ key event */

typedef struct prime_key_event {
    uint16_t key;    /* prime_key_t */
    uint16_t mods;   /* PRIME_MOD_* */
    /*
     * PRIME_KEY_CHAR: the key's character used for keymap matching.
     * ASCII letters are folded to lower case ('k' for Ctrl+K and for 'K').
     */
    uint32_t code;
    /* Unicode code point this key types, 0 if it types nothing. */
    uint32_t text;
    uint16_t action; /* prime_action_t, filled in by prime_keymap_apply() */
    uint16_t flags;  /* PRIME_KEYF_* */

    /* Raw platform data, for diagnostics only (Keyboard Inspector). */
    uint16_t source; /* prime_key_source_t */
    uint16_t reserved;
    uint32_t raw_scan;   /* UEFI ScanCode / SDL scancode */
    uint32_t raw_char;   /* UEFI UnicodeChar / SDL keycode */
    uint32_t raw_shift;  /* UEFI KeyShiftState / SDL modifier state */
    uint32_t raw_toggle; /* UEFI KeyToggleState / SDL platform scan code */
} prime_key_event_t;

#ifdef __cplusplus
}
#endif

#endif
