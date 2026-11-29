/* SPDX-License-Identifier: MPL-2.0 */
/* Run the real Notepad in an SDL dummy window and inspect document state. */
#include <SDL3/SDL.h>
#include "test.h"

#define prime_app_main notepad_main
#include "../apps/notepad/notepad.c"
#undef prime_app_main

int g_checks, g_failures;
#define DOC PRIME_TEST_DIR "/document.txt"
#define OTHER PRIME_TEST_DIR "/other.txt"

static void key(prime_key_t key, uint32_t code, uint16_t mods)
{
    prime_key_event_t ev = { 0 };
    ev.key = key;
    ev.code = code;
    ev.text = key == PRIME_KEY_CHAR && !mods ? code : 0;
    ev.mods = mods;
    prime_keymap_apply(&app.keymap, &ev);
    key_hook(NULL, &ev);
}

static void check_saved(const char *expected)
{
    void *data;
    size_t n;
    if (prime_platform_read_file(DOC, &data, &n) != PRIME_OK) {
        CHECK(false);
        return;
    }
    CHECK(n == strlen(expected) && !memcmp(data, expected, n));
    prime_platform_free_file(data);
    CHECK(!prime_textedit_modified(app.editor));
}

static void save_as(const char *path)
{
    key(PRIME_KEY_CHAR, 's', PRIME_MOD_CTRL | PRIME_MOD_SHIFT);
    CHECK(app.dlg == DLG_SAVE_AS);
    CHECK(prime_textedit_set_text(app.dlg_input, path, strlen(path)));
    key(PRIME_KEY_ENTER, 0, 0);
}

static void drain_events(void)
{
    prime_key_event_t ev;
    /* SDL can report the end of the previous poll cycle before delivering
     * the quit event queued for this cycle. */
    for (int cycle = 0; cycle < 2; cycle++) {
        while (prime_platform_poll_key(&ev)) {
            prime_keymap_apply(&app.keymap, &ev);
            key_hook(NULL, &ev);
        }
    }
}

static void run_checks(lv_timer_t *timer)
{
    lv_timer_delete(timer);
    CHECK(prime_platform_write_file(DOC, "", 0) == PRIME_OK);
    CHECK(load_file(DOC));
    key(PRIME_KEY_F12, 0, 0);
    key(PRIME_KEY_CHAR, 'n', 0);
    key(PRIME_KEY_CHAR, 'i', 0);
    CHECK(prime_ime_ui_composing(app.ime));
    test_textbuf_fail_after(0);
    key(PRIME_KEY_CHAR, 's', PRIME_MOD_CTRL);
    CHECK(prime_ime_ui_composing(app.ime));
    check_saved("");
    key(PRIME_KEY_CHAR, 's', PRIME_MOD_CTRL);
    check_saved("ni");
    key(PRIME_KEY_F11, 0, 0);
    key(PRIME_KEY_CHAR, 'w', 0);
    key(PRIME_KEY_CHAR, 'q', 0);
    key(PRIME_KEY_CHAR, 's', PRIME_MOD_CTRL);
    check_saved("niwq");
    key(PRIME_KEY_F12, 0, 0);

    key(PRIME_KEY_CHAR, 'x', 0);
    char path[257];
    memset(path, 'a', sizeof(path));
    path[255] = 0;
    CHECK(valid_path(path));
    /* A multibyte character straddles the maximum byte length. */
    memcpy(path + 253, "字", 4);
    CHECK(!load_file(path));
    save_as(path);
    CHECK_STR(app.path, DOC);
    save_as(DOC "/child");
    CHECK_STR(app.path, DOC);
    CHECK(prime_textedit_modified(app.editor));

    CHECK(prime_platform_write_file(OTHER, "new", 3) == PRIME_OK);
    test_textbuf_fail_after(1);
    CHECK(!load_file(OTHER));
    CHECK_STR(app.path, DOC);
    CHECK(prime_textedit_modified(app.editor));
    char *text = prime_textedit_get_text(app.editor, NULL);
    CHECK(text && strcmp(text, "niwqx") == 0);
    free(text);
    key(PRIME_KEY_CHAR, 's', PRIME_MOD_CTRL);
    check_saved("niwqx");

    /* The last key before closing a clean window makes it dirty. Deliver
     * both through the SDL event queue, then cancel and repeat the close. */
    SDL_Event event = { 0 };
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.scancode = SDL_SCANCODE_Z;
    event.key.key = SDLK_Z;
    CHECK(SDL_PushEvent(&event));
    event.type = SDL_EVENT_QUIT;
    CHECK(SDL_PushEvent(&event));
    drain_events();
    CHECK(app.dlg == DLG_CONFIRM && !prime_platform_quit_requested());
    key(PRIME_KEY_ESCAPE, 0, 0);
    CHECK(app.dlg == DLG_NONE && prime_textedit_modified(app.editor));
    CHECK(load_file(DOC));
    key(PRIME_KEY_F12, 0, 0);
    key(PRIME_KEY_CHAR, 'w', 0);
    CHECK(!prime_textedit_modified(app.editor) && prime_ime_ui_composing(app.ime));
    CHECK(SDL_PushEvent(&event));
    drain_events();
    CHECK(app.dlg == DLG_CONFIRM && !prime_platform_quit_requested());
    key(PRIME_KEY_CHAR, 'y', 0);
    CHECK(prime_platform_quit_requested());
    prime_platform_quit();
}

int prime_app_main(void)
{
    lv_timer_create(run_checks, 20, NULL);
    int rc = notepad_main();
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return rc || g_failures || !g_checks;
}
