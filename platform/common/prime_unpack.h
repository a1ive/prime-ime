/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_UNPACK_H
#define PRIME_UNPACK_H

#include "prime_types.h"

/* Pull exactly len bytes from a sequential source. The output is a single
 * malloc allocation, NUL-terminated like prime_platform_read_file. */
typedef prime_status_t (*prime_unpack_read_t)(void *user, void *buf, size_t len);
prime_status_t prime_unpack(prime_unpack_read_t read, void *user, size_t packed,
                            void **data, size_t *size);

#endif
