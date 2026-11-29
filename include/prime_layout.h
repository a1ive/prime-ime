/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Keyboard layout: the characters each physical key types, keyed by USB HID
 * usage (Keyboard/Keypad page 0x07), and layout compensation.
 *
 * UEFI firmware turns keys into characters with its own layout (usually the
 * US layout of EDK2's UsbKbDxe) and reports only the character. Given that
 * firmware layout and the layout of the user's keyboard, prime_layout_remap()
 * works out which key and level (Shift / AltGr) produced the character and
 * replaces it with what the keyboard's layout types there (plan.md §7.1).
 *
 * Tables live in the [keys] and [compose] sections of layouts/NAME.ini:
 *
 *   [layout]
 *   name = German
 *
 *   [keys]
 *   ; usage = base [shift [altgr [shift+altgr]]]
 *   0x14 = q Q @
 *   0x1f = 2 " ²
 *   0x2e = dead:´ dead:`
 *   0x35 = Zenkaku
 *
 *   [compose]
 *   ; accent = <base><result> pairs
 *   ´ = aá eé AÁ EÉ
 *
 * A token is one character, U+XXXX, "none" (the level types nothing) or
 * dead:X (a dead key with the accent X, X being a character or U+XXXX). A
 * key name as the only token (Zenkaku, Henkan, Muhenkan, Kana, Hangul,
 * Hanja, ...) makes the key a non-character key. The INI parser treats ';'
 * and '#' after a space as a comment: write them as U+003B and U+0023.
 *
 * Caps Lock acts as Shift on keys whose base and shift characters are the
 * lower and upper case of one letter, and never on the AltGr levels.
 * Keypad usages (0x54-0x63) are not part of a layout: the firmware reports
 * keypad and main-block digits alike, so they cannot be told apart.
 */
#ifndef PRIME_LAYOUT_H
#define PRIME_LAYOUT_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PRIME_LAYOUT_KEYS        256 /* HID usages 0x00-0xFF */
#define PRIME_LAYOUT_LEVELS      4   /* base, Shift, AltGr, Shift+AltGr */
#define PRIME_LAYOUT_MAX_COMPOSE 384

/* In prime_layout_key_t.ch: a dead key; the low bits are its accent. */
#define PRIME_LAYOUT_DEAD 0x80000000u

/* prime_layout_key_t.flags */
#define PRIME_LAYOUT_KEY_DEFINED 0x0001u /* the key exists in this layout */
#define PRIME_LAYOUT_KEY_CAPS    0x0002u /* Caps Lock acts as Shift */

typedef struct prime_layout_key {
    uint32_t ch[PRIME_LAYOUT_LEVELS]; /* 0: the level types nothing */
    uint16_t key;   /* PRIME_KEY_CHAR, or a key that types nothing (Zenkaku) */
    uint16_t flags; /* PRIME_LAYOUT_KEY_* */
} prime_layout_key_t;

typedef struct prime_layout_compose {
    uint32_t accent;
    uint32_t base;
    uint32_t result;
} prime_layout_compose_t;

typedef struct prime_layout {
    prime_layout_key_t keys[PRIME_LAYOUT_KEYS];
    uint32_t compose_count;
    prime_layout_compose_t compose[PRIME_LAYOUT_MAX_COMPOSE];
    char name[64];   /* [layout] name = ... */
    unsigned errors; /* malformed entries seen while loading */
    unsigned first_error_line;
} prime_layout_t;

/* Dead-key state of one keyboard, kept by the caller between keystrokes. */
typedef struct prime_layout_state {
    uint32_t dead; /* pending accent, 0 if none */
} prime_layout_state_t;

/* An empty layout (no keys). */
void prime_layout_init(prime_layout_t *layout);

/*
 * Load [layout] name, [keys] and [compose] from INI text. Returns PRIME_OK,
 * or PRIME_E_FORMAT if some entries were ignored (errors / first_error_line).
 */
prime_status_t prime_layout_load_ini(prime_layout_t *layout, const char *text, size_t len);

/*
 * The built-in US layout (the [keys] of prime_keymap_default_ini(), the
 * same keys and characters as EDK2's UsbKbDxe default layout). Used as the
 * firmware layout when the firmware does not report one.
 */
void prime_layout_load_default(prime_layout_t *layout);

/*
 * Define a character key. ch[level] = 0 leaves a level empty. The Caps Lock
 * flag is derived from ch[0] / ch[1] when caps < 0, else set to caps != 0.
 * Returns PRIME_E_INVALID for usage >= PRIME_LAYOUT_KEYS.
 */
prime_status_t prime_layout_set_key(prime_layout_t *layout, unsigned usage,
                                    const uint32_t ch[PRIME_LAYOUT_LEVELS], int caps);

/*
 * Find the key and level that type ch (dead keys and keypad usages are not
 * searched). When several keys type ch, the first one that prefer (may be
 * NULL) also defines wins.
 */
bool prime_layout_find(const prime_layout_t *layout, uint32_t ch, const prime_layout_t *prefer,
                       unsigned *usage, unsigned *level);

/* The character a dead key's accent and base compose to, 0 if none. */
uint32_t prime_layout_compose(const prime_layout_t *layout, uint32_t accent, uint32_t base);

/*
 * Rewrite an event reported through the firmware layout fw as the keyboard
 * layout kb would have produced it, and apply kb's dead keys. Returns the
 * number of events to deliver: 0 (consumed: a dead key, or a level that
 * types nothing on kb), 1 (*ev) or 2 (*ev, then *extra: an accent that did
 * not compose, then the character). Remapped events get PRIME_KEYF_REMAPPED;
 * raw_* keep the firmware's values.
 *
 * Ctrl / Alt / Super chords keep the firmware's character unless kb types an
 * ASCII letter on that key (Ctrl+Z stays on the key labelled Z). AltGr held
 * on a key the firmware gives no AltGr characters selects kb's AltGr level.
 */
unsigned prime_layout_remap(const prime_layout_t *fw, const prime_layout_t *kb,
                            prime_layout_state_t *state, prime_key_event_t *ev,
                            prime_key_event_t *extra);

/*
 * Characters kb types only on keys fw cannot report (e.g. the ISO key left
 * of Z, or the JIS Ro and Yen keys under EDK2's US layout; dead keys give
 * their accent). Writes up to max distinct characters to out and returns
 * how many it wrote.
 */
size_t prime_layout_unreachable(const prime_layout_t *fw, const prime_layout_t *kb, uint32_t *out,
                                size_t max);

#ifdef __cplusplus
}
#endif

#endif
