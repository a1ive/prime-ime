/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * PRIME (PRe-boot Input MEthod) public API.
 *
 * The core is freestanding C: it depends on neither UEFI nor LVGL, holds no
 * global state and never touches the platform directly.
 */
#ifndef PRIME_H
#define PRIME_H

#include "prime_types.h"
#include "prime_utf8.h"
#include "prime_ini.h"
#include "prime_method_config.h"
#include "prime_keymap.h"
#include "prime_layout.h"
#include "prime_dict.h"
#include "prime_ime.h"

#endif
