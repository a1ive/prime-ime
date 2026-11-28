/* SPDX-License-Identifier: MPL-2.0 */
/* No include guard, as required by the C standard. */
#include "_prime_libc.h"

#undef assert

#ifndef PRIME_LIBC_ASSERT_DECLARED
#define PRIME_LIBC_ASSERT_DECLARED
_PRIME_LIBC_BEGIN
_PRIME_NORETURN void prime_libc_assert_fail(const char *expr, const char *file, int line);
_PRIME_LIBC_END
#endif

#ifdef NDEBUG
#define assert(e) ((void)0)
#else
#define assert(e) ((e) ? (void)0 : prime_libc_assert_fail(#e, __FILE__, __LINE__))
#endif

#if !defined(__cplusplus) && !defined(static_assert)
#define static_assert _Static_assert
#endif
