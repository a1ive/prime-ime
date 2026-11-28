/* SPDX-License-Identifier: MPL-2.0 */
/* PRIME keypad indev: platform key events -> keymap -> IME hook -> LVGL. */
#include "prime_platform_lv.h"
#include "prime_utf8.h"

typedef struct {
    const prime_keymap_t *keymap;
    prime_indev_hook_t hook;
    void *hook_user;
    uint32_t last_key;
    bool release_pending;
} prime_indev_ctx_t;

uint32_t prime_indev_to_lv_key(const prime_key_event_t *ev)
{
    unsigned m = ev->mods;
    bool alt_blocks = (m & PRIME_MOD_ALT) && !(m & PRIME_MOD_ALTGR);

    if (ev->text >= 0x20 && !(m & PRIME_MOD_CTRL) && !alt_blocks && !(m & PRIME_MOD_SUPER)) {
        uint32_t packed = 0;
        char u[4];
        size_t n = prime_utf8_encode(ev->text, u);
        for (size_t i = 0; i < n; i++)
            packed |= (uint32_t)(unsigned char)u[i] << (8 * i);
        return packed;
    }
    switch (ev->key) {
    case PRIME_KEY_ENTER: return LV_KEY_ENTER;
    case PRIME_KEY_ESCAPE: return LV_KEY_ESC;
    case PRIME_KEY_BACKSPACE: return LV_KEY_BACKSPACE;
    case PRIME_KEY_DELETE: return LV_KEY_DEL;
    case PRIME_KEY_UP: return LV_KEY_UP;
    case PRIME_KEY_DOWN: return LV_KEY_DOWN;
    case PRIME_KEY_LEFT: return LV_KEY_LEFT;
    case PRIME_KEY_RIGHT: return LV_KEY_RIGHT;
    case PRIME_KEY_HOME: return LV_KEY_HOME;
    case PRIME_KEY_END: return LV_KEY_END;
    case PRIME_KEY_TAB: return (m & PRIME_MOD_SHIFT) ? LV_KEY_PREV : LV_KEY_NEXT;
    default: return 0;
    }
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    prime_indev_ctx_t *c = lv_indev_get_driver_data(indev);
    prime_key_event_t ev;

    /* Every press is followed by a release so LVGL sees discrete keys. */
    if (c->release_pending) {
        c->release_pending = false;
        data->key = c->last_key;
        data->state = LV_INDEV_STATE_RELEASED;
        data->continue_reading = true;
        return;
    }

    while (prime_platform_poll_key(&ev)) {
        if (c->keymap)
            prime_keymap_apply(c->keymap, &ev);
        if (c->hook && c->hook(c->hook_user, &ev))
            continue;
        uint32_t k = prime_indev_to_lv_key(&ev);
        if (!k)
            continue;
        c->last_key = k;
        c->release_pending = true;
        data->key = k;
        data->state = LV_INDEV_STATE_PRESSED;
        data->continue_reading = true;
        return;
    }
    data->key = c->last_key;
    data->state = LV_INDEV_STATE_RELEASED;
}

static void delete_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_event_get_user_data(e);
    lv_free(lv_indev_get_driver_data(indev));
    lv_indev_set_driver_data(indev, NULL);
}

lv_indev_t *prime_indev_create(const prime_keymap_t *keymap)
{
    prime_indev_ctx_t *c = lv_malloc_zeroed(sizeof(*c));
    if (!c)
        return NULL;
    lv_indev_t *indev = lv_indev_create();
    if (!indev) {
        lv_free(c);
        return NULL;
    }
    c->keymap = keymap;
    lv_indev_set_type(indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(indev, read_cb);
    lv_indev_set_driver_data(indev, c);
    lv_indev_add_event_cb(indev, delete_cb, LV_EVENT_DELETE, indev);
    lv_timer_set_period(lv_indev_get_read_timer(indev), 10);
    return indev;
}

void prime_indev_set_hook(lv_indev_t *indev, prime_indev_hook_t hook, void *user)
{
    prime_indev_ctx_t *c = lv_indev_get_driver_data(indev);
    c->hook = hook;
    c->hook_user = user;
}

void prime_indev_set_keymap(lv_indev_t *indev, const prime_keymap_t *keymap)
{
    prime_indev_ctx_t *c = lv_indev_get_driver_data(indev);
    c->keymap = keymap;
}
