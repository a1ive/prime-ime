/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Minimal <stdio.h>: formatted output into memory plus a console sink.
 * There is no FILE-based file I/O in the UEFI shim; file access goes
 * through the PRIME platform layer. stdout/stderr write to ConOut.
 */
#ifndef PRIME_LIBC_STDIO_H
#define PRIME_LIBC_STDIO_H

#include <stddef.h>
#include <stdarg.h>
#include "_prime_libc.h"

_PRIME_LIBC_BEGIN

#define EOF (-1)

typedef struct prime_libc_file FILE;
extern FILE *const stdout;
extern FILE *const stderr;

int vsnprintf(char *restrict buf, size_t size, const char *restrict fmt, va_list ap);
int snprintf(char *restrict buf, size_t size, const char *restrict fmt, ...) _PRIME_PRINTF(3, 4);
int vsprintf(char *restrict buf, const char *restrict fmt, va_list ap);
int sprintf(char *restrict buf, const char *restrict fmt, ...) _PRIME_PRINTF(2, 3);

int vprintf(const char *restrict fmt, va_list ap);
int printf(const char *restrict fmt, ...) _PRIME_PRINTF(1, 2);
int vfprintf(FILE *restrict f, const char *restrict fmt, va_list ap);
int fprintf(FILE *restrict f, const char *restrict fmt, ...) _PRIME_PRINTF(2, 3);
int puts(const char *s);
int putchar(int c);
int fputs(const char *restrict s, FILE *restrict f);
int fputc(int c, FILE *f);

_PRIME_LIBC_END

#endif
