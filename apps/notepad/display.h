/* SPDX-License-Identifier: MPL-2.0 */
#ifndef NOTEPAD_DISPLAY_H
#define NOTEPAD_DISPLAY_H

#include "prime_platform_lv.h"

typedef struct {
    int32_t width, height;
    int scale; /* 0 = auto */
    bool list;
    const char *file;
} notepad_options_t;

bool notepad_parse_size(const char *s, int32_t *width, int32_t *height);
bool notepad_parse_args(notepad_options_t *opts, unsigned argc, const char *const *argv);
int notepad_list_modes(void);
int notepad_scale(int scale, int32_t width);
prime_status_t notepad_save_display(const char *path, const prime_display_mode_t *mode, int scale);

void notepad_display_open(int scale);
bool notepad_display_key(const prime_key_event_t *ev);

/* Editor callbacks. Keep the original font set alive until the trial ends. */
bool notepad_resize(int mode, int scale, bool revert);
void notepad_display_done(int scale, const char *message);

#endif
