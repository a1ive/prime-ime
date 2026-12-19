/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_WIN32_INPUT_MODE_H
#define PRIME_WIN32_INPUT_MODE_H

#include "prime_ime.h"

/* TF_CONVERSIONMODE_* (checked against the SDK by the TSF front end). */
#define PRIME_MODE_NATIVE    0x0001u
#define PRIME_MODE_KATAKANA  0x0002u
#define PRIME_MODE_FULLSHAPE 0x0008u
#define PRIME_MODE_ROMAN     0x0010u
#define PRIME_MODE_SYMBOL    0x0400u

/* Preserve unrelated compartment bits across updates. */
uint32_t prime_win32_conversion(const prime_state_t *state, bool japanese, uint32_t previous);

/* A direct-input request must not reset the user's punctuation preference. */
bool prime_win32_ascii_punct(const prime_state_t *state, uint32_t conversion);

/* Resolve only within the configured profile, falling back in profile order. */
uint32_t prime_win32_preferred_method(prime_engine_t *engine, const char *id);

/* Password, private and PIN InputScope values. */
bool prime_win32_private_scope(int scope);

#endif
