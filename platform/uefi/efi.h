/* SPDX-License-Identifier: MPL-2.0 */
/*
 * lvgl.h includes both drivers/uefi/lv_uefi_edk2.h and lv_uefi_gnu_efi.h
 * whenever LV_USE_UEFI is set; the latter wants gnu-efi's <efi.h>. PRIME
 * uses the EDK2 headers, so this stand-in forwards to them.
 */
#include "prime_efi.h"
