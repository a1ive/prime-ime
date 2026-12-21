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

#include "prime_method_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The install manifest in the install directory: one path per line. */
#define PRIME_SETUP_MANIFEST ".prime-tsf-files"
#define PRIME_SETUP_STATE "installed.ini"

/* Read [windows] learning and optionally render a change. With out == NULL
 * return the required size. Otherwise out needs len + PRIME_LEARNING_EXTRA
 * bytes. The input and output do not overlap. */
#define PRIME_LEARNING_EXTRA 32
size_t prime_setup_learning(const char *ini, size_t len, bool *current, bool enable, char *out);

/* Method IDs in package order or in the order used by a language profile. */
#define PRIME_SETUP_METHODS 32
#define PRIME_SETUP_ID PRIME_ID_MAX
typedef struct {
    int count;
    char id[PRIME_SETUP_METHODS][PRIME_SETUP_ID];
} prime_methods_t;

bool prime_methods_add(prime_methods_t *set, const char *id, size_t len);
bool prime_methods_has(const prime_methods_t *set, const char *id);
bool prime_methods_parse(prime_methods_t *set, const char *csv, size_t len);
bool prime_methods_read(prime_methods_t *set, const char *ini, size_t len);
/* Serialize once for both the space estimate and installed.ini. */
#define PRIME_SETUP_STATE_CAP (64 + PRIME_SETUP_METHODS * PRIME_SETUP_ID)
size_t prime_methods_write(const prime_methods_t *set, char buf[PRIME_SETUP_STATE_CAP]);
/* Include installed IDs even if absent from this package. They must never
 * disappear from the selection without an explicit user action. */
bool prime_methods_catalog(prime_methods_t *out, const prime_methods_t *package,
                           const prime_methods_t *installed);
/* Indices match the TSF language profiles. The mask and the method order
 * are shared by setup preflight, registration and runtime activation. */
enum { PRIME_ZH_CN, PRIME_ZH_TW, PRIME_ZH_HK, PRIME_JA_JP, PRIME_KO_KR, PRIME_PROFILE_COUNT };
extern const char *const prime_profile_keys[PRIME_PROFILE_COUNT];
unsigned prime_methods_profiles(const char *ini, size_t len, const prime_methods_t *installed,
                                prime_methods_t profiles[PRIME_PROFILE_COUNT]);
/* Match the core's UTF-8 name and path capacities. Hangul has no files. */
#define PRIME_SETUP_NAME PRIME_NAME_MAX
typedef struct {
    char name[PRIME_SETUP_NAME];
    unsigned count;
    char path[2][PRIME_NAME_MAX];
} prime_setup_method_t;
bool prime_setup_parse_method(const char *ini, size_t len, const char *id,
                              prime_setup_method_t *method);

typedef enum {
    PRIME_SETUP_INVALID = 0,
    PRIME_SETUP_DATA, /* prime.ini, dict\pinyin.dict, ... */
    PRIME_SETUP_DLL,  /* PrimeTsf.dll, x86\PrimeTsf.dll, arm64\PrimeTsf.dll */
    PRIME_SETUP_GENERATED, /* installed.ini: owned, never copied from a package */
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
