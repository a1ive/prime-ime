/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Windows virtual-key events -> prime_key_event_t (PrimeTsf.dll).
 *
 * Kept free of <windows.h> and of any system call so that it can be unit
 * tested on any host: the caller passes the keyboard state and the
 * character the key types (ToUnicodeEx with Shift, Caps Lock and AltGr
 * only).
 */
#ifndef PRIME_WIN32_KEY_TRANSLATE_H
#define PRIME_WIN32_KEY_TRANSLATE_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_win32_key {
    uint32_t vk;              /* virtual-key code (WPARAM of WM_KEYDOWN) */
    uint32_t scan;            /* scan code, bits 16-23 of the LPARAM */
    bool extended;            /* bit 24 of the LPARAM */
    bool repeat;              /* bit 30 of the LPARAM (key was already down) */
    const uint8_t *key_state; /* 256 bytes, GetKeyboardState() */
    uint32_t text;            /* code point the key types, 0 if none */
    /* A Korean profile is active: VK 0x15 / 0x19 are 한/영 (VK_HANGUL, also
     * Right Alt on Korean layouts) and 한자 (VK_HANJA), not Kana / Kanji. */
    bool korean;
} prime_win32_key_t;

/* Returns false for keys PRIME has no use for (dead keys, unknown VKs). */
bool prime_win32_translate_key(const prime_win32_key_t *key, prime_key_event_t *ev);

/* True for Shift, Ctrl, Alt, Windows, Caps Lock and Num Lock. */
bool prime_win32_is_modifier(uint32_t vk);

#ifdef __cplusplus
}
#endif

#endif
