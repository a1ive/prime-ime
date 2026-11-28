/* SPDX-License-Identifier: MPL-2.0 */
/*
 * EFI_KEY_DATA -> prime_key_event_t. Pure function without firmware
 * dependencies so it can be unit-tested on the host (tests/test_core.c).
 * Constant values follow the UEFI specification (SimpleTextIn(Ex).h).
 */
#ifndef PRIME_UEFI_KEY_TRANSLATE_H
#define PRIME_UEFI_KEY_TRANSLATE_H

#include "prime_types.h"

#define PRIME_EFI_SHIFT_STATE_VALID     0x80000000u
#define PRIME_EFI_RIGHT_SHIFT_PRESSED   0x00000001u
#define PRIME_EFI_LEFT_SHIFT_PRESSED    0x00000002u
#define PRIME_EFI_RIGHT_CONTROL_PRESSED 0x00000004u
#define PRIME_EFI_LEFT_CONTROL_PRESSED  0x00000008u
#define PRIME_EFI_RIGHT_ALT_PRESSED     0x00000010u
#define PRIME_EFI_LEFT_ALT_PRESSED      0x00000020u
#define PRIME_EFI_RIGHT_LOGO_PRESSED    0x00000040u
#define PRIME_EFI_LEFT_LOGO_PRESSED     0x00000080u
#define PRIME_EFI_MENU_KEY_PRESSED      0x00000100u
#define PRIME_EFI_SYS_REQ_PRESSED       0x00000200u

#define PRIME_EFI_TOGGLE_STATE_VALID    0x80u
#define PRIME_EFI_KEY_STATE_EXPOSED     0x40u
#define PRIME_EFI_SCROLL_LOCK_ACTIVE    0x01u
#define PRIME_EFI_NUM_LOCK_ACTIVE       0x02u
#define PRIME_EFI_CAPS_LOCK_ACTIVE      0x04u

/*
 * source: PRIME_KEY_SOURCE_UEFI_TEXT_INPUT_EX or _TEXT_INPUT (the latter has
 * no shift/toggle state; pass 0 for both).
 * Returns false if the keystroke carries nothing usable (ev is still filled
 * with the raw values for diagnostics, key = PRIME_KEY_NONE).
 */
bool prime_uefi_translate_key(uint16_t scan, uint16_t unicode, uint32_t shift_state,
                              uint8_t toggle_state, prime_key_source_t source,
                              prime_key_event_t *ev);

#endif
