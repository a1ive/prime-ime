/* SPDX-License-Identifier: MPL-2.0 */
/*
 * LVGL configuration for PRIME. Only overrides are listed here; everything
 * else takes the defaults from lvgl/include/lvgl/config/lv_conf_internal.h.
 *
 * PRIME_PLATFORM_UEFI is defined by the build for the UEFI targets.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/* Colors: GOP and the SDL streaming texture both use XRGB8888. */
#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_XRGB8888

/*
 * Standard library: LVGL's own TLSF allocator, string functions and
 * snprintf, so the UEFI libc shim stays small (plan.md §9.3). The pool is
 * allocated once at start-up by the platform layer.
 */
#define LV_USE_STDLIB_MALLOC LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_STRING LV_STDLIB_BUILTIN
#define LV_USE_STDLIB_SPRINTF LV_STDLIB_BUILTIN
#define LV_MEM_SIZE (64u * 1024u * 1024u)
#define LV_MEM_POOL_INCLUDE "prime_lv_port.h"
#define LV_MEM_POOL_ALLOC prime_lv_pool_alloc

#define LV_USE_OS LV_OS_NONE
#define LV_DEF_REFR_PERIOD 16
#define LV_DPI_DEF 96

/* Logging goes to the platform log (prime_platform_log). */
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 0

#define LV_USE_ASSERT_NULL 1
#define LV_USE_ASSERT_MALLOC 1
#define LV_ASSERT_USE_CUSTOM_INCLUDE 1
#define LV_ASSERT_CUSTOM_INCLUDE "prime_lv_port.h"

/*
 * Fonts. The UI font is Unifont, loaded at run time from fonts/unifont.bin
 * (widgets/font). Montserrat is only the fallback for LV_SYMBOL_* icons and
 * for the case where the font file is missing.
 */
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_32 1
#define LV_FONT_DEFAULT LV_FONT_DEFAULT_MONTSERRAT_16
#define LV_USE_FONT_PLACEHOLDER 1
#define LV_TXT_ENC LV_TXT_ENC_UTF8

#define LV_USE_THEME_DEFAULT 1
#define LV_THEME_DEFAULT_DARK 1

#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS 0
#define LV_USE_SYSMON 0
#define LV_USE_IME_PINYIN 0

#ifdef PRIME_PLATFORM_UEFI
#define LV_USE_UEFI 1
#define LV_USE_UEFI_INCLUDE "prime_efi.h"
#define LV_UEFI_USE_MEMORY_SERVICES 0
#endif

#endif /* LV_CONF_H */
