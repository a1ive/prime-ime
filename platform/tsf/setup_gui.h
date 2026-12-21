/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_SETUP_GUI_H
#define PRIME_SETUP_GUI_H

#define IDD_SETUP 100
#define IDC_TITLE 101
#define IDC_HINT 102
#define IDC_TARGET 103
#define IDC_METHODS 104
#define IDC_ALL 105
#define IDC_NONE 106
#define IDC_SUMMARY 107
#define IDC_DISK_SIZE 108
#define IDC_STATUS 109
#define IDC_REMOVE 110
#define IDC_PROGRESS 111
#define IDC_LOCATION 112
#define IDC_RESTORE 113
#define IDC_LEARNING 114
#define IDC_PRIVACY 115

#ifndef RC_INVOKED
#include "win32_setup.h"

/* Owned by setup.c. The UI uses the same preflight and installer as the CLI. */
typedef struct {
    const wchar_t *target;
    const wchar_t *arch;
    bool existing;
    bool in_place;
    bool tracked;
    bool learning;
    int learning_size_delta;
    prime_methods_t catalog;
    prime_methods_t installed;
    uint64_t current;
    char names[PRIME_SETUP_METHODS][PRIME_SETUP_NAME];
    uint64_t bytes[PRIME_SETUP_METHODS];
    bool available[PRIME_SETUP_METHODS];
    wchar_t error[2048];
    wchar_t warning[2048];
    bool restart;
} SetupView;

int SetupDialog(const SetupView *view);
bool SetupPreview(const prime_methods_t *selection, uint64_t *bytes);
int SetupApply(const prime_methods_t *selection, bool uninstall, bool learning, bool setting_only);
#endif
#endif
