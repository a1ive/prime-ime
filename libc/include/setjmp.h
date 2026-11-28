/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_LIBC_SETJMP_H
#define PRIME_LIBC_SETJMP_H

#include "_prime_libc.h"

_PRIME_LIBC_BEGIN

/*
 * x64 (MS ABI): rbx rbp rdi rsi r12-r15 rsp rip + xmm6-xmm15 = 240 bytes.
 * AArch64: x19-x30 sp + d8-d15 = 168 bytes.
 */
typedef __attribute__((aligned(16))) unsigned long long jmp_buf[32];

/*
 * The symbols are not called setjmp/longjmp so that clang never applies its
 * MSVC-specific setjmp lowering (_setjmp3 / _setjmpex), which needs the
 * MSVC CRT.
 */
__attribute__((returns_twice)) int prime_setjmp(jmp_buf env);
_PRIME_NORETURN void prime_longjmp(jmp_buf env, int val);

#define setjmp(env) prime_setjmp(env)
#define longjmp(env, val) prime_longjmp((env), (val))

_PRIME_LIBC_END

#endif
