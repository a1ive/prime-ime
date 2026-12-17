/* SPDX-License-Identifier: MPL-2.0 */
/*
 * IME front end for LVGL applications: owns a PRIME client (PrimeDxe or
 * an in-process engine, prime_client.h), feeds keys to it, shows the
 * preedit inline in a prime_textedit target and the candidates in a
 * floating window on lv_layer_top().
 *
 * Methods are loaded from prime.ini ([ime] methods, see prime_ime.h)
 * through the platform layer, or by the driver.
 */
#ifndef PRIME_IME_UI_H
#define PRIME_IME_UI_H

#include "lvgl.h"
#include "prime_ime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_ime_ui prime_ime_ui_t;

/* Create and load prime.ini. Returns NULL only when out of memory; check
 * prime_ime_ui_method_count() for loaded methods. */
prime_ime_ui_t *prime_ime_ui_create(const lv_font_t *font);
void prime_ime_ui_destroy(prime_ime_ui_t *ui);

/* Font of the candidate window. */
void prime_ime_ui_set_font(prime_ime_ui_t *ui, const lv_font_t *font);

/*
 * The prime_textedit that receives commits and shows the preedit. A
 * composition in the previous target is committed there first.
 */
bool prime_ime_ui_set_target(prime_ime_ui_t *ui, lv_obj_t *textedit);

/* Offer a key to the IME. Returns true if it was consumed. */
bool prime_ime_ui_key(prime_ime_ui_t *ui, const prime_key_event_t *ev);

/* Commit the composition (as Enter would) into the target. */
bool prime_ime_ui_commit(prime_ime_ui_t *ui);

/* Called after the IME, method or punctuation mode changes. */
void prime_ime_ui_set_state_cb(prime_ime_ui_t *ui, void (*cb)(void *user), void *user);

void prime_ime_ui_get_state(const prime_ime_ui_t *ui, prime_state_t *state);
bool prime_ime_ui_composing(const prime_ime_ui_t *ui);
uint32_t prime_ime_ui_method_count(const prime_ime_ui_t *ui);
/* Current method (NULL fields when none). */
void prime_ime_ui_method_info(const prime_ime_ui_t *ui, prime_method_info_t *info);
/* Time spent loading methods and dictionaries. */
uint32_t prime_ime_ui_load_ms(const prime_ime_ui_t *ui);
/* "static", "PrimeDxe (resident)" or "PrimeDxe (loaded)". */
const char *prime_ime_ui_backend(const prime_ime_ui_t *ui);

#ifdef __cplusplus
}
#endif

#endif
