/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Keymap: physical key (+ modifiers) -> logical action.
 *
 * Bindings come from the [keymap] section of layouts/NAME.ini, followed by a
 * platform section [keymap.<platform>] (e.g. [keymap.uefi]). An action named
 * in the platform section replaces all bindings it got from [keymap].
 *
 *   [keymap]
 *   ime_toggle      = Zenkaku
 *   segment_shrink  = Shift+Left, Ctrl+K
 *   [keymap.uefi]
 *   ime_toggle      = F12
 *
 * Key syntax: [Mod+]...Key where Mod is Ctrl, Shift, Alt, Super (or Win)
 * and Key is a key name (F1..F24, Space, Enter, Left, PageUp, Zenkaku, ...)
 * or a single character ("1", "k", "/"). Letters are case-insensitive.
 * Bindings are separated by commas; the comma and plus keys are written
 * "Comma" and "Plus". An empty value unbinds the action.
 */
#ifndef PRIME_KEYMAP_H
#define PRIME_KEYMAP_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PRIME_KEYMAP_MAX_BINDINGS 128

typedef struct prime_key_binding {
    uint16_t key;    /* prime_key_t */
    uint16_t mods;   /* PRIME_MOD_* within PRIME_MOD_MATCH_MASK */
    uint32_t code;   /* PRIME_KEY_CHAR only */
    uint16_t action; /* prime_action_t */
    uint16_t reserved;
} prime_key_binding_t;

typedef struct prime_keymap {
    uint32_t count;
    prime_key_binding_t bindings[PRIME_KEYMAP_MAX_BINDINGS];
    char name[64];       /* [layout] name = ... */
    unsigned errors;     /* malformed entries seen while loading */
    unsigned first_error_line;
} prime_keymap_t;

void prime_keymap_init(prime_keymap_t *km);

/*
 * Load bindings from INI text. platform selects the override section
 * ("uefi", "sdl"); may be NULL. Existing bindings are replaced.
 * Returns PRIME_OK, or PRIME_E_FORMAT if some entries were ignored
 * (km->errors / km->first_error_line tell which).
 */
prime_status_t prime_keymap_load_ini(prime_keymap_t *km, const char *text, size_t len,
                                     const char *platform);

/* Built-in defaults, identical to data/layouts/ansi.ini. */
void prime_keymap_load_default(prime_keymap_t *km, const char *platform);

/* The INI text used by prime_keymap_load_default(). */
const char *prime_keymap_default_ini(void);

/* Add one binding. Returns PRIME_E_NOMEM when the table is full. */
prime_status_t prime_keymap_bind(prime_keymap_t *km, prime_action_t action,
                                 const prime_key_binding_t *binding);
void prime_keymap_unbind_action(prime_keymap_t *km, prime_action_t action);

/* Find the action for an event (PRIME_ACTION_NONE if unbound). */
prime_action_t prime_keymap_lookup(const prime_keymap_t *km, const prime_key_event_t *ev);

/* ev->action = prime_keymap_lookup(km, ev). */
void prime_keymap_apply(const prime_keymap_t *km, prime_key_event_t *ev);

/*
 * Write the bindings of action as text ("F12", "Shift+Left, Ctrl+K").
 * Returns the length (snprintf semantics; buf is always terminated).
 */
size_t prime_keymap_describe(const prime_keymap_t *km, prime_action_t action, char *buf,
                             size_t size);

/* Parse "Ctrl+Shift+Left" into a binding (action left as NONE). */
prime_status_t prime_key_binding_parse(const char *s, size_t len, prime_key_binding_t *out);

/* Names. */
const char *prime_action_name(prime_action_t action);            /* "ime_toggle" */
prime_action_t prime_action_from_name(const char *s, size_t len); /* NONE if unknown */
const char *prime_key_name(prime_key_t key);                     /* "PageUp" */

/*
 * Format key + modifiers of an event or binding ("Ctrl+Shift+Left", "Ctrl+K").
 * Returns the length (snprintf semantics).
 */
size_t prime_key_format(prime_key_t key, uint32_t code, unsigned mods, char *buf, size_t size);

#ifdef __cplusplus
}
#endif

#endif
