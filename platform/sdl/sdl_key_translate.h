/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_SDL_KEY_TRANSLATE_H
#define PRIME_SDL_KEY_TRANSLATE_H

#include <SDL3/SDL_keyboard.h>
#include "prime_types.h"

/*
 * SDL key-down event -> prime_key_event_t. raw is SDL_KeyboardEvent.raw
 * (platform scan code), stored in ev->raw_toggle for diagnostics.
 * Returns false for keys PRIME has no use for.
 */
bool prime_sdl_translate_key(SDL_Scancode scancode, SDL_Keycode keycode, SDL_Keymod mod,
                             uint16_t raw, bool repeat, prime_key_event_t *ev);

#endif
