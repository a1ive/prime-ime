/* SPDX-License-Identifier: MPL-2.0 */
/* Hooks LVGL calls into the PRIME platform layer (see lv_conf.h). */
#ifndef PRIME_LV_PORT_H
#define PRIME_LV_PORT_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Backing store for LVGL's TLSF pool (LV_MEM_SIZE bytes). */
void *prime_lv_pool_alloc(size_t size);

/* Called when an LV_ASSERT* fails. Does not return. */
void prime_lv_assert_failed(const char *file, int line);

#ifdef __cplusplus
}
#endif

#define LV_ASSERT_HANDLER prime_lv_assert_failed(__FILE__, __LINE__);

#endif
