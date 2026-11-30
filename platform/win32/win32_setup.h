/* SPDX-License-Identifier: MPL-2.0 */
/*
 * The parts of PrimeSetup.exe (platform/tsf/setup.c) that need no Windows
 * API: package paths, the install manifest and the files each processor
 * architecture installs and registers (plan.md §7.4).
 *
 * The package and the install directory have the same layout: data files
 * at the top (prime.ini, dict\, ...), the x64 DLL and setup program next to
 * them, the x86 and ARM64 ones in x86\ and arm64\. Paths are relative,
 * ASCII, with '\' as the separator.
 */
#ifndef PRIME_WIN32_SETUP_H
#define PRIME_WIN32_SETUP_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The install manifest in the install directory: one path per line. */
#define PRIME_SETUP_MANIFEST ".prime-tsf-files"

typedef enum {
    PRIME_SETUP_INVALID = 0,
    PRIME_SETUP_DATA, /* prime.ini, dict\pinyin.dict, ... */
    PRIME_SETUP_DLL,  /* PrimeTsf.dll, x86\PrimeTsf.dll, arm64\PrimeTsf.dll */
    PRIME_SETUP_EXE,  /* PrimeSetup.exe, x86\PrimeSetup.exe, arm64\PrimeSetup.exe */
} prime_setup_kind_t;

/*
 * What a package path is; PRIME_SETUP_INVALID for anything else (other
 * names, other directories, "..", '/', a leading '\'). Letters are
 * compared without case. Only such paths are copied, recorded or deleted.
 */
prime_setup_kind_t prime_setup_classify(const char *path, size_t len);

/*
 * Next line of a manifest at *pos: sets *line / *line_len (without the
 * line break; empty lines and a UTF-8 BOM are skipped) and returns true,
 * or returns false at the end.
 */
bool prime_setup_next_line(const char *buf, size_t len, size_t *pos, const char **line,
                           size_t *line_len);

typedef enum {
    PRIME_SETUP_X86 = 0,
    PRIME_SETUP_X64,
    PRIME_SETUP_ARM64,
} prime_setup_arch_t;

/*
 * The files an install on a Windows of `arch` uses: the DLL registered
 * with the native regsvr32, the setup program, and the x86 DLL that the
 * 32-bit regsvr32 registers (for 32-bit programs; NULL on x86 Windows).
 */
typedef struct {
    const char *dll;
    const char *setup;
    const char *wow_dll;
} prime_setup_plan_t;

void prime_setup_plan(prime_setup_arch_t arch, prime_setup_plan_t *plan);

/*
 * Whether the DLL at `path` (a PRIME_SETUP_DLL path) is registered with
 * the 32-bit regsvr32 on a Windows of `arch` (false: the native one).
 */
bool prime_setup_dll_is_wow(prime_setup_arch_t arch, const char *path, size_t len);

#ifdef __cplusplus
}
#endif

#endif
