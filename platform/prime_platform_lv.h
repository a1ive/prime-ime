/* SPDX-License-Identifier: MPL-2.0 */
/* LVGL-specific part of the platform layer. */
#ifndef PRIME_PLATFORM_LV_H
#define PRIME_PLATFORM_LV_H

#include "lvgl.h"
#include "prime_platform.h"
#include "prime_keymap.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Create the display. width/height are a preferred resolution: the SDL
 * window size, or a GOP mode to switch to on UEFI (0 = keep the current
 * mode). Returns NULL if no display is available.
 */
lv_display_t *prime_platform_display_create(int32_t width, int32_t height);

/* Sorted, distinct resolutions. The list stays valid for the life of the app.
 * The current index may be -1 if the firmware mode cannot be rendered.
 * Platforms without switchable modes return 0. Switch outside indev callbacks. */
typedef struct {
    int32_t width, height;
    uint32_t id;
} prime_display_mode_t;

int prime_platform_display_modes(const prime_display_mode_t **modes, int *current);
bool prime_platform_display_switch(int index);

/* Create pointer input devices (mouse / tablet), if any. cursor may be NULL. */
void prime_platform_pointer_create(lv_obj_t *cursor);

/* ------------------------------------------------------------------------
 * PRIME keyboard indev (platform/common/prime_indev.c).
 *
 * LVGL's own UEFI keyboard driver drops modifiers, F keys and PageUp/Down
 * (plan.md §7.1), so PRIME uses its own keypad indev. Each key is first
 * normalized by the platform, then given a logical action by the keymap,
 * then offered to the hook (the IME). Keys the hook does not consume are
 * translated to LV_KEY_* / UTF-8 characters and passed to the focused
 * widget.
 * ---------------------------------------------------------------------- */

/* Return true if the key was consumed and must not reach LVGL. */
typedef bool (*prime_indev_hook_t)(void *user, const prime_key_event_t *ev);

lv_indev_t *prime_indev_create(const prime_keymap_t *keymap);
void prime_indev_set_hook(lv_indev_t *indev, prime_indev_hook_t hook, void *user);
void prime_indev_set_keymap(lv_indev_t *indev, const prime_keymap_t *keymap);

/* LV_KEY_* or packed UTF-8 for an event; 0 if LVGL has no equivalent. */
uint32_t prime_indev_to_lv_key(const prime_key_event_t *ev);

#ifdef __cplusplus
}
#endif

#endif
