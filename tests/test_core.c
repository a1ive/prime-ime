/* SPDX-License-Identifier: MPL-2.0 */
/* Host unit tests: UTF-8, INI, keymap, UEFI key translation, the UEFI libc
 * shim and the unifont*.bin format; dictionaries and the IME core are in
 * test_ime.c. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime.h"
#include "prime_unifont.h"
#include "uefi_key_translate.h"
#include "win32_input_mode.h"
#include "win32_key_translate.h"
#include "win32_setup.h"
#include "win32_utf16.h"
#include "test.h"

int g_failures, g_checks;

/* ------------------------------------------- libc shim (renamed symbols) --- */

int prime_t_vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
int prime_t_snprintf(char *buf, size_t size, const char *fmt, ...);
void prime_t_qsort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
void *prime_t_bsearch(const void *key, const void *base, size_t n, size_t size,
                      int (*cmp)(const void *, const void *));
long prime_t_strtol(const char *s, char **end, int base);
unsigned long long prime_t_strtoull(const char *s, char **end, int base);
long long prime_t_strtoll(const char *s, char **end, int base);
void *prime_t_memmove(void *d, const void *s, size_t n);
void *prime_t_memcpy(void *d, const void *s, size_t n);
void *prime_t_memset(void *d, int c, size_t n);
char *prime_t_strstr(const char *h, const char *n);
char *prime_t_strrchr(const char *s, int c);
int prime_t_strncasecmp(const char *a, const char *b, size_t n);
char *prime_t_strndup(const char *s, size_t n);
extern int prime_t_errno;

/* The shim's strdup/strndup allocate through these. */
void *prime_t_malloc(size_t n) { return malloc(n); }
void prime_t_free(void *p) { free(p); }

static void check_fmt(const char *expect, const char *fmt, ...)
{
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = prime_t_vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_checks++;
    if (strcmp(buf, expect) != 0 || n != (int)strlen(expect)) {
        g_failures++;
        fprintf(stderr, "printf(\"%s\"): got \"%s\" (%d), want \"%s\"\n", fmt, buf, n, expect);
    }
}

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static void test_libc(void)
{
    check_fmt("42", "%d", 42);
    check_fmt("-42", "%d", -42);
    check_fmt("   42|42   |00042", "%5d|%-5d|%05d", 42, 42, 42);
    check_fmt("+7 7", "%+d %d", 7, 7);
    check_fmt("ff FF 0xff 377", "%x %X %#x %o", 255, 255, 255, 255);
    check_fmt("18446744073709551615", "%llu", 18446744073709551615ull);
    check_fmt("-9223372036854775808", "%lld", (long long)(-9223372036854775807ll - 1));
    check_fmt("12345678", "%zu", (size_t)12345678);
    check_fmt("abc|  abc|ab", "%s|%5s|%.2s", "abc", "abc", "abc");
    check_fmt("(null)", "%s", (char *)NULL);
    check_fmt("x%", "%c%%", 'x');
    check_fmt("0042", "%.4d", 42);
    check_fmt("  -042", "%6.3d", -42);
    check_fmt("0x0000000000001234", "%p", (void *)(uintptr_t)0x1234);

    char small[4];
    int n = prime_t_snprintf(small, sizeof(small), "%s", "hello");
    CHECK(n == 5);
    CHECK_STR(small, "hel");

    /* qsort against many sizes, with duplicates. */
    unsigned seed = 12345;
    for (int len = 0; len < 300; len += (len < 20 ? 1 : 37)) {
        int a[300];
        for (int i = 0; i < len; i++) {
            seed = seed * 1103515245u + 12345u;
            a[i] = (int)((seed >> 16) % (len < 50 ? 10 : 1000)) - 5;
        }
        prime_t_qsort(a, (size_t)len, sizeof(int), cmp_int);
        bool sorted = true;
        for (int i = 1; i < len; i++)
            sorted &= a[i - 1] <= a[i];
        CHECK(sorted);
        if (len > 0) {
            int key = a[len / 2];
            int *found = prime_t_bsearch(&key, a, (size_t)len, sizeof(int), cmp_int);
            CHECK(found && *found == key);
        }
    }
    int sorted5[] = { 1, 3, 5, 7, 9 };
    int missing = 4;
    CHECK(prime_t_bsearch(&missing, sorted5, 5, sizeof(int), cmp_int) == NULL);

    char *end;
    CHECK(prime_t_strtol("  -123xyz", &end, 10) == -123 && *end == 'x');
    CHECK(prime_t_strtol("0x1F", NULL, 0) == 31);
    CHECK(prime_t_strtol("017", NULL, 0) == 15);
    CHECK(prime_t_strtol("zz", NULL, 36) == 35 * 36 + 35);
    CHECK(prime_t_strtol("abc", &end, 10) == 0 && *end == 'a');
    prime_t_errno = 0;
    CHECK(prime_t_strtoll("99999999999999999999", NULL, 10) == 9223372036854775807ll);
    CHECK(prime_t_errno != 0);
    CHECK(prime_t_strtoull("18446744073709551615", NULL, 10) == 18446744073709551615ull);

    char mv[16] = "abcdefgh";
    prime_t_memmove(mv + 2, mv, 6);
    CHECK(memcmp(mv, "ababcdef", 8) == 0);
    prime_t_memmove(mv, mv + 2, 6);
    CHECK(memcmp(mv, "abcdefef", 8) == 0);
    char big[64];
    prime_t_memset(big, 'x', sizeof(big));
    prime_t_memcpy(big + 3, "0123456789abcdefghij", 20);
    CHECK(big[2] == 'x' && big[3] == '0' && big[22] == 'j' && big[23] == 'x');
    const char *hw = "hello world";
    CHECK(prime_t_strstr(hw, "o w") == hw + 4);
    CHECK(prime_t_strstr("abc", "abd") == NULL);
    CHECK(strcmp(prime_t_strrchr("a/b/c", '/'), "/c") == 0);
    CHECK(prime_t_strncasecmp("HeLLo", "hello", 5) == 0);
    char *d = prime_t_strndup("abcdef", 3);
    CHECK_STR(d, "abc");
    free(d);
}

/* ------------------------------------------------------- setjmp/longjmp */

#ifdef PRIME_TEST_SETJMP
typedef __attribute__((aligned(16))) unsigned long long prime_jmp_buf[32];
__attribute__((returns_twice)) int prime_setjmp(prime_jmp_buf env);
__attribute__((noreturn)) void prime_longjmp(prime_jmp_buf env, int val);

static prime_jmp_buf g_jb;
static int g_depth;

__attribute__((noinline)) static void jump_from_deep(int n, int val)
{
    volatile char pad[256];
    pad[0] = (char)n;
    g_depth = n + pad[0];
    if (n > 0)
        jump_from_deep(n - 1, val);
    prime_longjmp(g_jb, val);
}

static void test_setjmp(void)
{
    volatile int counter = 0;
    int r = prime_setjmp(g_jb);
    counter++;
    if (r == 0) {
        jump_from_deep(10, 7);
    } else if (r == 7) {
        CHECK(counter == 2);
        jump_from_deep(3, 0); /* longjmp(env, 0) must return 1 */
    } else {
        CHECK(r == 1);
        CHECK(counter == 3);
    }
    CHECK(counter == 3);
}
#endif

/* ------------------------------------------------------------------ UTF-8 */

static void test_utf8(void)
{
    char buf[4];
    uint32_t cp;
    const uint32_t samples[] = { 0x41, 0x7f, 0x80, 0x7ff, 0x800, 0x6f22, 0xffff, 0x10000,
                                 0x2000b, 0x10ffff };

    for (size_t i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        size_t n = prime_utf8_encode(samples[i], buf);
        CHECK(n >= 1 && n <= 4);
        CHECK(prime_utf8_decode(buf, n, &cp) == n && cp == samples[i]);
        CHECK(prime_utf8_prev_len(buf, n) == n);
    }
    CHECK(prime_utf8_encode(0xd800, buf) == 0);
    CHECK(prime_utf8_encode(0x110000, buf) == 0);
    CHECK(prime_utf8_decode("\xc0\x80", 2, &cp) == 1 && cp == PRIME_UTF8_REPLACEMENT);
    CHECK(prime_utf8_decode("\xed\xa0\x80", 3, &cp) == 1 && cp == PRIME_UTF8_REPLACEMENT);
    CHECK(prime_utf8_decode("\xe6\xbc", 2, &cp) == 1 && cp == PRIME_UTF8_REPLACEMENT);
    CHECK(prime_utf8_decode("", 0, &cp) == 0);
    CHECK(prime_utf8_count("a漢𠀋", strlen("a漢𠀋")) == 3);
}

/* -------------------------------------------------------------------- INI */

struct ini_rec {
    char log[512];
};

static bool ini_cb(void *user, prime_span_t s, prime_span_t k, prime_span_t v, unsigned line)
{
    struct ini_rec *r = user;
    size_t n = strlen(r->log);
    snprintf(r->log + n, sizeof(r->log) - n, "[%.*s]%.*s=%.*s@%u;", (int)s.len, s.ptr,
             (int)k.len, k.ptr, (int)v.len, v.ptr, line);
    return true;
}

static void test_ini(void)
{
    const char text[] = "\xef\xbb\xbf; comment\n"
                        "top = 1\n"
                        "[Sec One]\r\n"
                        "  key  =  value with spaces  \n"
                        "# another comment\n"
                        "q = \"  quoted ; not comment \"\n"
                        "c = value ; trailing comment\n"
                        "empty =\n"
                        "broken line\n"
                        "[s2]\n"
                        "x=y";
    struct ini_rec r = { "" };
    unsigned bad = 0;
    prime_status_t st = prime_ini_parse(text, sizeof(text) - 1, ini_cb, &r, &bad);
    CHECK(st == PRIME_E_FORMAT);
    CHECK(bad == 9);
    CHECK_STR(r.log, "[]top=1@2;[Sec One]key=value with spaces@4;"
                     "[Sec One]q=  quoted ; not comment @6;[Sec One]c=value@7;"
                     "[Sec One]empty=@8;[s2]x=y@11;");
    CHECK(prime_span_eq((prime_span_t){ "KeyMap", 6 }, "keymap"));
    CHECK(!prime_span_eq((prime_span_t){ "keymap", 6 }, "keymaps"));
}

/* ---------------------------------------------------------------- keymap */

static prime_key_event_t key_ev(prime_key_t key, uint32_t code, unsigned mods)
{
    prime_key_event_t ev = { 0 };
    ev.key = (uint16_t)key;
    ev.code = code;
    ev.mods = (uint16_t)mods;
    return ev;
}

static prime_action_t lookup(const prime_keymap_t *km, prime_key_t key, uint32_t code,
                             unsigned mods)
{
    prime_key_event_t ev = key_ev(key, code, mods);
    return prime_keymap_lookup(km, &ev);
}

static char *read_text_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    /* Drop CRs (git may check text files out with CRLF). */
    size_t w = 0;
    for (size_t i = 0; i < got; i++) {
        if (buf[i] != '\r')
            buf[w++] = buf[i];
    }
    buf[w] = '\0';
    *len = w;
    return buf;
}

static void test_keymap(void)
{
    static prime_keymap_t km;
    char desc[128];

    prime_keymap_load_default(&km, "uefi");
    CHECK(km.errors == 0);
    CHECK_STR(km.name, "US ANSI");
    prime_keymap_describe(&km, PRIME_ACTION_IME_TOGGLE, desc, sizeof(desc));
    CHECK_STR(desc, "F12");
    prime_keymap_describe(&km, PRIME_ACTION_SEGMENT_SHRINK, desc, sizeof(desc));
    CHECK_STR(desc, "Shift+Left, Ctrl+K");
    CHECK(lookup(&km, PRIME_KEY_F12, 0, 0) == PRIME_ACTION_IME_TOGGLE);
    CHECK(lookup(&km, PRIME_KEY_F12, 0, PRIME_MOD_UNKNOWN) == PRIME_ACTION_IME_TOGGLE);
    CHECK(lookup(&km, PRIME_KEY_ZENKAKU_HANKAKU, 0, 0) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_MUHENKAN, 0, 0) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_F7, 0, 0) == PRIME_ACTION_TO_KATAKANA);
    CHECK(lookup(&km, PRIME_KEY_F11, 0, 0) == PRIME_ACTION_METHOD_NEXT);
    CHECK(lookup(&km, PRIME_KEY_SPACE, 0, 0) == PRIME_ACTION_CONVERT);
    CHECK(lookup(&km, PRIME_KEY_LEFT, 0, PRIME_MOD_SHIFT) == PRIME_ACTION_SEGMENT_SHRINK);
    CHECK(lookup(&km, PRIME_KEY_LEFT, 0, PRIME_MOD_UNKNOWN) == PRIME_ACTION_SEGMENT_PREV);
    CHECK(lookup(&km, PRIME_KEY_LEFT, 0, PRIME_MOD_CTRL) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_CHAR, '.', PRIME_MOD_CTRL) == PRIME_ACTION_PUNCT_TOGGLE);
    CHECK(lookup(&km, PRIME_KEY_CHAR, 'b', PRIME_MOD_CTRL | PRIME_MOD_UNKNOWN) ==
          PRIME_ACTION_PUNCT_TOGGLE);
    CHECK(lookup(&km, PRIME_KEY_CHAR, 'k', PRIME_MOD_CTRL | PRIME_MOD_UNKNOWN) ==
          PRIME_ACTION_SEGMENT_SHRINK);
    CHECK(lookup(&km, PRIME_KEY_CHAR, 'k', 0) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_CHAR, 'k', PRIME_MOD_SHIFT) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_CHAR, '1', 0) == PRIME_ACTION_SELECT_1);
    CHECK(lookup(&km, PRIME_KEY_CHAR, '9', PRIME_MOD_NUM_LOCK) == PRIME_ACTION_SELECT_9);
    CHECK(lookup(&km, PRIME_KEY_CHAR, '!', PRIME_MOD_SHIFT) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_MODIFIER, 0, PRIME_MOD_SHIFT) == PRIME_ACTION_NONE);

    prime_keymap_load_default(&km, "sdl");
    prime_keymap_describe(&km, PRIME_ACTION_IME_TOGGLE, desc, sizeof(desc));
    CHECK_STR(desc, "Zenkaku, Hangul, F12");
    CHECK(lookup(&km, PRIME_KEY_ZENKAKU_HANKAKU, 0, 0) == PRIME_ACTION_IME_TOGGLE);
    CHECK(lookup(&km, PRIME_KEY_HANGUL, 0, 0) == PRIME_ACTION_IME_TOGGLE);
    CHECK(lookup(&km, PRIME_KEY_MUHENKAN, 0, 0) == PRIME_ACTION_TO_KATAKANA);
    CHECK(lookup(&km, PRIME_KEY_HENKAN, 0, 0) == PRIME_ACTION_CONVERT);

    /* Binding syntax. */
    prime_key_binding_t b;
    CHECK(prime_key_binding_parse("Ctrl+Shift+PgUp", 15, &b) == PRIME_OK);
    CHECK(b.key == PRIME_KEY_PAGE_UP && b.mods == (PRIME_MOD_CTRL | PRIME_MOD_SHIFT));
    CHECK(prime_key_binding_parse("Ctrl++", 6, &b) == PRIME_OK);
    CHECK(b.key == PRIME_KEY_CHAR && b.code == '+' && b.mods == PRIME_MOD_CTRL);
    CHECK(prime_key_binding_parse("Comma", 5, &b) == PRIME_OK && b.code == ',');
    CHECK(prime_key_binding_parse("Alt+K", 5, &b) == PRIME_OK && b.code == 'k');
    CHECK(prime_key_binding_parse("Hyper+K", 7, &b) == PRIME_E_FORMAT);
    CHECK(prime_key_binding_parse("NoSuchKey", 9, &b) == PRIME_E_FORMAT);
    CHECK(prime_key_binding_parse("", 0, &b) == PRIME_E_FORMAT);
    char fmt[32];
    prime_key_format(PRIME_KEY_CHAR, 'k', PRIME_MOD_CTRL | PRIME_MOD_SHIFT, fmt, sizeof(fmt));
    CHECK_STR(fmt, "Ctrl+Shift+K");
    prime_key_format(PRIME_KEY_CHAR, 0x6f22, 0, fmt, sizeof(fmt));
    CHECK_STR(fmt, "漢");

    const char custom[] = "[layout]\nname = Test\n"
                          "[keymap]\n"
                          "commit = Enter, Ctrl+M\n"
                          "bogus_action = F1\n"
                          "cancel = Ctrl+Nope\n"
                          "page_next = PageDown\n"
                          "[keymap.uefi]\n"
                          "commit = F5\n"
                          "page_next =\n";
    CHECK(prime_keymap_load_ini(&km, custom, sizeof(custom) - 1, "uefi") == PRIME_E_FORMAT);
    CHECK(km.errors == 2 && km.first_error_line == 5);
    CHECK_STR(km.name, "Test");
    CHECK(lookup(&km, PRIME_KEY_ENTER, 0, 0) == PRIME_ACTION_NONE);
    CHECK(lookup(&km, PRIME_KEY_F5, 0, 0) == PRIME_ACTION_COMMIT);
    CHECK(lookup(&km, PRIME_KEY_PAGE_DOWN, 0, 0) == PRIME_ACTION_NONE);
    CHECK(prime_keymap_load_ini(&km, custom, sizeof(custom) - 1, NULL) == PRIME_E_FORMAT);
    CHECK(lookup(&km, PRIME_KEY_ENTER, 0, 0) == PRIME_ACTION_COMMIT);
    CHECK(lookup(&km, PRIME_KEY_CHAR, 'm', PRIME_MOD_CTRL) == PRIME_ACTION_COMMIT);

    /* data/layouts/ansi.ini must stay identical to the built-in default. */
    size_t len;
    char *ansi = read_text_file(PRIME_SOURCE_DIR "/data/layouts/ansi.ini", &len);
    CHECK(ansi != NULL);
    if (ansi) {
        CHECK(strcmp(ansi, prime_keymap_default_ini()) == 0);
        free(ansi);
    }
    char *jis = read_text_file(PRIME_SOURCE_DIR "/data/layouts/jis109.ini", &len);
    CHECK(jis != NULL);
    if (jis) {
        CHECK(prime_keymap_load_ini(&km, jis, len, "sdl") == PRIME_OK);
        CHECK(lookup(&km, PRIME_KEY_KATAKANA_HIRAGANA, 0, 0) == PRIME_ACTION_IME_TOGGLE);
        free(jis);
    }

    /* Every action has a distinct name that round-trips. */
    for (unsigned a = 1; a < PRIME_ACTION__COUNT; a++) {
        const char *name = prime_action_name((prime_action_t)a);
        CHECK(prime_action_from_name(name, strlen(name)) == (prime_action_t)a);
    }
}

/* ------------------------------------------------------ UEFI translation */

static void test_uefi_translate(void)
{
    static prime_keymap_t km;
    prime_key_event_t ev;
    const prime_key_source_t ex = PRIME_KEY_SOURCE_UEFI_TEXT_INPUT_EX;
    const uint32_t V = PRIME_EFI_SHIFT_STATE_VALID;

    prime_keymap_load_default(&km, "uefi");

    CHECK(prime_uefi_translate_key(0x16, 0, 0, 0, ex, &ev));
    CHECK(ev.key == PRIME_KEY_F12 && ev.mods == PRIME_MOD_UNKNOWN && ev.text == 0);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_IME_TOGGLE);
    CHECK(prime_uefi_translate_key(0x0b, 0, 0, 0, ex, &ev) && ev.key == PRIME_KEY_F1);
    CHECK(prime_uefi_translate_key(0x14, 0, 0, 0, ex, &ev) && ev.key == PRIME_KEY_F10);
    CHECK(prime_uefi_translate_key(0x17, 0, 0, 0, ex, &ev) && ev.key == PRIME_KEY_ESCAPE);
    CHECK(prime_uefi_translate_key(0x09, 0, 0, 0, ex, &ev) && ev.key == PRIME_KEY_PAGE_UP);
    CHECK(prime_uefi_translate_key(0x73, 0, 0, 0, ex, &ev) && ev.key == PRIME_KEY_F24);
    CHECK(!prime_uefi_translate_key(0x55, 0, 0, 0, ex, &ev));

    /* Shift+Left with a valid shift state. */
    CHECK(prime_uefi_translate_key(0x04, 0, V | PRIME_EFI_LEFT_SHIFT_PRESSED, 0, ex, &ev));
    CHECK(ev.key == PRIME_KEY_LEFT && ev.mods == PRIME_MOD_SHIFT);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SEGMENT_SHRINK);

    /* Ctrl+K as ASCII 0x0B, shift state not valid: the fallback binding. */
    CHECK(prime_uefi_translate_key(0, 0x0b, 0, 0, ex, &ev));
    CHECK(ev.key == PRIME_KEY_CHAR && ev.code == 'k' && ev.text == 0);
    CHECK(ev.mods == (PRIME_MOD_CTRL | PRIME_MOD_UNKNOWN) && (ev.flags & PRIME_KEYF_CTRL_CODE));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SEGMENT_SHRINK);
    CHECK(prime_uefi_translate_key(0, 0x0c, 0, 0, ex, &ev));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SEGMENT_EXPAND);

    /* Ctrl+K reported as 'k' plus the Ctrl bit. */
    CHECK(prime_uefi_translate_key(0, 'k', V | PRIME_EFI_LEFT_CONTROL_PRESSED, 0, ex, &ev));
    CHECK(ev.code == 'k' && ev.text == 0 && ev.mods == PRIME_MOD_CTRL);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SEGMENT_SHRINK);

    /* Plain characters. */
    CHECK(prime_uefi_translate_key(0, 'A', V | PRIME_EFI_RIGHT_SHIFT_PRESSED, 0, ex, &ev));
    CHECK(ev.key == PRIME_KEY_CHAR && ev.code == 'a' && ev.text == 'A' && ev.mods == PRIME_MOD_SHIFT);
    CHECK(prime_uefi_translate_key(0, 0x00e9, 0, 0, ex, &ev) && ev.text == 0xe9 && ev.code == 0xe9);
    CHECK(prime_uefi_translate_key(0, '1', 0, 0, ex, &ev));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SELECT_1);
    CHECK(prime_uefi_translate_key(0, ' ', 0, 0, ex, &ev) && ev.key == PRIME_KEY_SPACE && ev.text == ' ');
    CHECK(prime_uefi_translate_key(0, 0x08, 0, 0, ex, &ev) && ev.key == PRIME_KEY_BACKSPACE);
    CHECK(prime_uefi_translate_key(0, 0x0d, 0, 0, ex, &ev) && ev.key == PRIME_KEY_ENTER);
    CHECK(prime_uefi_translate_key(0, 0x09, 0, 0, ex, &ev) && ev.key == PRIME_KEY_TAB);
    CHECK(prime_uefi_translate_key(0, 0x1b, 0, 0, ex, &ev) && ev.key == PRIME_KEY_ESCAPE);
    CHECK(prime_uefi_translate_key(0, 0x1c, 0, 0, ex, &ev) && ev.code == '\\');

    /* AltGr types; Alt does not. */
    CHECK(prime_uefi_translate_key(0, '@', V | PRIME_EFI_RIGHT_ALT_PRESSED, 0, ex, &ev));
    CHECK(ev.text == '@' && (ev.mods & PRIME_MOD_ALTGR));
    CHECK(prime_uefi_translate_key(0, 'x', V | PRIME_EFI_LEFT_ALT_PRESSED, 0, ex, &ev));
    CHECK(ev.text == 0 && ev.mods == PRIME_MOD_ALT);

    /* Toggle state and partial keystrokes. */
    CHECK(prime_uefi_translate_key(0, 'a', V, PRIME_EFI_TOGGLE_STATE_VALID | PRIME_EFI_CAPS_LOCK_ACTIVE,
                                   ex, &ev));
    CHECK(ev.mods == PRIME_MOD_CAPS_LOCK);
    CHECK(prime_uefi_translate_key(0, 0, V | PRIME_EFI_LEFT_SHIFT_PRESSED, 0, ex, &ev));
    CHECK(ev.key == PRIME_KEY_MODIFIER && (ev.flags & PRIME_KEYF_PARTIAL));
    CHECK(!prime_uefi_translate_key(0, 0, 0, 0, ex, &ev));

    /* Raw data is preserved. */
    CHECK(prime_uefi_translate_key(0x05, 0, 0x1234, 0x56, ex, &ev));
    CHECK(ev.raw_scan == 5 && ev.raw_shift == 0x1234 && ev.raw_toggle == 0x56 && ev.source == ex);
}

/* --------------------------------------------------- layout compensation */

static prime_layout_t g_us, g_kb;
static prime_layout_state_t g_dead_state;
static prime_key_event_t g_ev, g_extra;

static bool load_layout_file(const char *name, prime_layout_t *l, prime_keymap_t *km)
{
    char path[256];
    size_t len;

    snprintf(path, sizeof(path), "%s/data/layouts/%s", PRIME_SOURCE_DIR, name);
    char *text = read_text_file(path, &len);
    if (!text)
        return false;
    bool ok = prime_layout_load_ini(l, text, len) == PRIME_OK && l->errors == 0;
    if (!ok)
        fprintf(stderr, "%s: %u layout errors, first at line %u\n", name, l->errors,
                l->first_error_line);
    if (km && prime_keymap_load_ini(km, text, len, "uefi") != PRIME_OK)
        ok = false;
    free(text);
    return ok;
}

/* Firmware keystroke (US layout) -> events; returns how many. */
static unsigned fw_key(uint16_t unicode, uint32_t shift, uint8_t toggle)
{
    if (!prime_uefi_translate_key(0, unicode, shift, toggle, PRIME_KEY_SOURCE_UEFI_TEXT_INPUT_EX,
                                  &g_ev))
        return 0;
    return prime_layout_remap(&g_us, &g_kb, &g_dead_state, &g_ev, &g_extra);
}

/* One keystroke that types exactly one character. */
static uint32_t typed(uint16_t unicode)
{
    return fw_key(unicode, 0, 0) == 1 ? g_ev.text : 0xffffffffu;
}

static uint32_t typed_altgr(uint16_t unicode, bool shift)
{
    uint32_t s = PRIME_EFI_SHIFT_STATE_VALID | PRIME_EFI_RIGHT_ALT_PRESSED |
                 (shift ? PRIME_EFI_LEFT_SHIFT_PRESSED : 0);
    return fw_key(unicode, s, 0) == 1 ? g_ev.text : 0xffffffffu;
}

static uint32_t typed_caps(uint16_t unicode)
{
    return fw_key(unicode, 0, PRIME_EFI_TOGGLE_STATE_VALID | PRIME_EFI_CAPS_LOCK_ACTIVE) == 1
               ? g_ev.text
               : 0xffffffffu;
}

static void put_hii_key(uint8_t *d, uint32_t efi_key, const uint16_t ch[4], uint16_t modifier,
                        uint16_t affected)
{
    d[0] = (uint8_t)efi_key;
    d[1] = d[2] = d[3] = 0;
    for (unsigned j = 0; j < 4; j++) {
        d[4 + 2 * j] = (uint8_t)ch[j];
        d[5 + 2 * j] = (uint8_t)(ch[j] >> 8);
    }
    d[12] = (uint8_t)modifier;
    d[13] = (uint8_t)(modifier >> 8);
    d[14] = (uint8_t)affected;
    d[15] = (uint8_t)(affected >> 8);
}

static void test_layout(void)
{
    static prime_keymap_t km;
    static prime_layout_t l;
    unsigned u, lvl;
    uint32_t lost[16];

    /* Built-in US = EDK2's UsbKbDxe default layout. */
    prime_layout_load_default(&g_us);
    CHECK(g_us.errors == 0);
    CHECK_STR(g_us.name, "US ANSI");
    CHECK(g_us.keys[0x04].ch[0] == 'a' && g_us.keys[0x04].ch[1] == 'A');
    CHECK(g_us.keys[0x04].flags & PRIME_LAYOUT_KEY_CAPS);
    CHECK(!(g_us.keys[0x1e].flags & PRIME_LAYOUT_KEY_CAPS));
    CHECK(g_us.keys[0x20].ch[1] == '#' && g_us.keys[0x33].ch[0] == ';');
    CHECK(g_us.keys[0x34].ch[1] == '"' && g_us.keys[0x2e].ch[0] == '=');
    CHECK(!(g_us.keys[0x64].flags & PRIME_LAYOUT_KEY_DEFINED));
    CHECK(prime_layout_find(&g_us, '?', NULL, &u, &lvl) && u == 0x38 && lvl == 1);
    CHECK(prime_layout_find(&g_us, '\\', NULL, &u, &lvl) && u == 0x31 && lvl == 0);
    CHECK(!prime_layout_find(&g_us, 0xe9, NULL, &u, &lvl));

    /* Syntax: key names, dead keys, U+XXXX, none, errors. */
    static const char text[] =
        "[layout]\nname = Test\n[keys]\n"
        "0x04 = a A U+00E1 none\n"
        "0x05 = Zenkaku\n"
        "0x06 = dead:^ dead:U+00A8\n"
        "0x07 = é É\n"
        "0x08 = x\n"
        "0x59 = 1 1\n"       /* keypad: rejected */
        "0x100 = a\n"        /* out of range */
        "0x09 = a b c d e\n" /* too many levels */
        "0x0a = ab\n"        /* not one character */
        "0x0b = F12+\n"
        "[compose]\n^ = aâ eê\nU+00A8 = aä\n~ = x\n";
    CHECK(prime_layout_load_ini(&l, text, sizeof(text) - 1) == PRIME_E_FORMAT);
    CHECK(l.errors == 6);
    CHECK(l.first_error_line == 9);
    CHECK_STR(l.name, "Test");
    CHECK(l.keys[0x04].ch[2] == 0xe1 && l.keys[0x04].ch[3] == 0);
    CHECK(l.keys[0x05].key == PRIME_KEY_ZENKAKU_HANKAKU && l.keys[0x05].ch[0] == 0);
    CHECK(l.keys[0x06].ch[0] == (PRIME_LAYOUT_DEAD | '^'));
    CHECK(l.keys[0x06].ch[1] == (PRIME_LAYOUT_DEAD | 0xa8));
    CHECK(l.keys[0x07].flags & PRIME_LAYOUT_KEY_CAPS);
    CHECK(l.keys[0x08].ch[0] == 'x' && l.keys[0x08].ch[1] == 0);
    CHECK(!(l.keys[0x08].flags & PRIME_LAYOUT_KEY_CAPS));
    CHECK(!(l.keys[0x59].flags & PRIME_LAYOUT_KEY_DEFINED));
    CHECK(!(l.keys[0x09].flags & PRIME_LAYOUT_KEY_DEFINED));
    CHECK(l.compose_count == 3);
    CHECK(prime_layout_compose(&l, '^', 'e') == 0xea);
    CHECK(prime_layout_compose(&l, 0xa8, 'a') == 0xe4);
    CHECK(prime_layout_compose(&l, '^', 'x') == 0);
    CHECK(!prime_layout_find(&l, '^', NULL, &u, &lvl)); /* dead keys are not searched */

    /* Shipped layouts load cleanly, and every character stays typeable under
     * EDK2's US layout (keys it drops have substitutes). */
    static const char *const files[] = { "ansi.ini", "jis109.ini", "de.ini", "fr.ini", "uk.ini" };
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        CHECK(load_layout_file(files[i], &l, &km));
        CHECK(l.name[0] != '\0');
        size_t n = prime_layout_unreachable(&g_us, &l, lost, 16);
        CHECK(n == 0);
        if (n)
            fprintf(stderr, "%s: U+%04X not typeable under the US firmware layout\n", files[i],
                    (unsigned)lost[0]);
        CHECK(km.count > 0);
    }

    /* Without substitutes the ISO key and the JIS Ro / Yen keys are lost. */
    static const char iso[] = "[keys]\n0x04 = a A\n0x64 = < > |\n0x87 = \\ _\n";
    CHECK(prime_layout_load_ini(&l, iso, sizeof(iso) - 1) == PRIME_OK);
    CHECK(prime_layout_unreachable(&g_us, &l, lost, 16) == 5);
    CHECK(lost[0] == '<' && lost[2] == '|' && lost[3] == '\\' && lost[4] == '_');
    CHECK(prime_layout_unreachable(&g_us, &l, lost, 2) == 2);

    /* US keyboard, US firmware: nothing changes. */
    prime_layout_load_default(&g_kb);
    for (uint16_t c = 0x21; c < 0x7f; c++) {
        CHECK(fw_key(c, 0, 0) == 1 && g_ev.text == c && !(g_ev.flags & PRIME_KEYF_REMAPPED));
    }
    /* Characters the firmware layout does not type pass through. */
    CHECK(typed(0xe9) == 0xe9);
    g_ev = (prime_key_event_t){ .key = PRIME_KEY_CHAR, .code = 'a', .text = 'a' };
    CHECK(prime_layout_remap(NULL, &g_kb, &g_dead_state, &g_ev, &g_extra) == 1 && g_ev.text == 'a');

    /* German QWERTZ. */
    CHECK(load_layout_file("de.ini", &g_kb, NULL));
    g_dead_state.dead = 0;
    CHECK(typed('y') == 'z' && typed('z') == 'y' && typed('Y') == 'Z');
    CHECK(g_ev.flags & PRIME_KEYF_REMAPPED);
    CHECK(g_ev.raw_char == 'Y' && g_ev.code == 'z');
    CHECK(typed('a') == 'a' && !(g_ev.flags & PRIME_KEYF_REMAPPED));
    CHECK(typed('@') == '"' && typed('#') == 0xa7 && typed('^') == '&' && typed('&') == '/');
    CHECK(typed(';') == 0xf6 && typed(':') == 0xd6 && typed('[') == 0xfc && typed('\'') == 0xe4);
    CHECK(typed('-') == 0xdf && typed('_') == '?' && typed(']') == '+' && typed('}') == '*');
    CHECK(typed('\\') == '#' && typed('|') == '\'' && typed('/') == '-' && typed('?') == '_');
    CHECK(typed('<') == ';' && typed('>') == ':');
    /* Caps Lock: letters (also the umlauts) shift; Caps+Shift undoes it. */
    CHECK(typed_caps(';') == 0xd6 && typed_caps('Y') == 'Z' && typed_caps('y') == 'z');
    CHECK(typed_caps('1') == '1');
    /* AltGr levels (right Alt with a valid shift state). */
    CHECK(typed_altgr('q', false) == '@' && typed_altgr('e', false) == 0x20ac);
    CHECK(typed_altgr('7', false) == '{' && typed_altgr('-', false) == '\\');
    CHECK(typed_altgr(',', false) == '<' && typed_altgr('.', false) == '>');
    CHECK(typed_altgr('/', false) == '|' && typed_altgr('2', false) == 0xb2);
    CHECK(typed_altgr('a', false) == 'a'); /* nothing on AltGr: the plain level */
    /* Dead keys. */
    CHECK(fw_key('=', 0, 0) == 0 && g_dead_state.dead == 0xb4);
    CHECK(typed('e') == 0xe9 && g_dead_state.dead == 0);
    CHECK(fw_key('+', 0, 0) == 0 && typed('A') == 0xc0);
    CHECK(fw_key('`', 0, 0) == 0 && typed('o') == 0xf4);
    CHECK(fw_key('=', 0, 0) == 0 && fw_key(' ', 0, 0) == 1 && g_ev.key == PRIME_KEY_CHAR &&
          g_ev.text == 0xb4);
    CHECK(fw_key('=', 0, 0) == 0 && fw_key('x', 0, 0) == 2 && g_ev.text == 0xb4 &&
          g_extra.text == 'x');
    CHECK(fw_key('=', 0, 0) == 0 && fw_key('=', 0, 0) == 1 && g_ev.text == 0xb4 &&
          g_dead_state.dead == 0);
    CHECK(fw_key('=', 0, 0) == 0 && fw_key('`', 0, 0) == 1 && g_ev.text == 0xb4 &&
          g_dead_state.dead == '^');
    CHECK(fw_key(0x08, 0, 0) == 0 && g_dead_state.dead == 0); /* Backspace cancels */
    CHECK(fw_key('`', 0, 0) == 0 && fw_key(0x0d, 0, 0) == 1 && g_ev.key == PRIME_KEY_ENTER &&
          g_dead_state.dead == 0);
    /* Ctrl chords follow the key labels when they are letters. */
    CHECK(fw_key(0x19, 0, 0) == 1 && g_ev.code == 'z' && (g_ev.mods & PRIME_MOD_CTRL));
    CHECK(fw_key(0x1a, 0, 0) == 1 && g_ev.code == 'y');
    CHECK(fw_key('y', PRIME_EFI_SHIFT_STATE_VALID | PRIME_EFI_LEFT_CONTROL_PRESSED, 0) == 1 &&
          g_ev.code == 'z' && g_ev.text == 0);
    CHECK(fw_key(';', PRIME_EFI_SHIFT_STATE_VALID | PRIME_EFI_LEFT_CONTROL_PRESSED, 0) == 1 &&
          g_ev.code == ';');

    /* French AZERTY. */
    CHECK(load_layout_file("fr.ini", &g_kb, NULL));
    g_dead_state.dead = 0;
    CHECK(typed('1') == '&' && typed('!') == '1' && typed('2') == 0xe9 && typed('0') == 0xe0);
    CHECK(typed('q') == 'a' && typed('a') == 'q' && typed('w') == 'z' && typed('z') == 'w');
    CHECK(typed(';') == 'm' && typed('m') == ',' && typed('M') == '?' && typed(',') == ';');
    CHECK(typed('3') == '"' && typed('#') == '3' && typed('\'') == 0xf9 && typed('`') == 0xb2);
    CHECK(typed_altgr('3', false) == '#' && typed_altgr('0', false) == '@');
    CHECK(typed_altgr(',', false) == '<' && typed_altgr('.', false) == '>');
    CHECK(fw_key('[', 0, 0) == 0 && typed('e') == 0xea);
    CHECK(fw_key('{', 0, 0) == 0 && typed('i') == 0xef);
    CHECK(fw_key('{', 0, 0) == 0 && typed('Y') == 0x178);
    CHECK(fw_key(0x11, 0, 0) == 1 && g_ev.code == 'a'); /* Ctrl+A */
    CHECK(fw_key('1', PRIME_EFI_SHIFT_STATE_VALID | PRIME_EFI_LEFT_CONTROL_PRESSED, 0) == 1 &&
          g_ev.code == '1');

    /* United Kingdom. */
    CHECK(load_layout_file("uk.ini", &g_kb, NULL));
    CHECK(typed('@') == '"' && typed('#') == 0xa3 && typed('"') == '@' && typed('\\') == '#');
    CHECK(typed('|') == '~' && typed('~') == 0xac && typed('`') == '`');
    CHECK(typed_altgr('\\', false) == '\\' && typed_altgr('|', true) == '|');
    CHECK(typed_altgr('e', false) == 0xe9 && typed_altgr('E', true) == 0xc9);

    /* Japanese JIS: Zenkaku arrives as ` / ~; Ro and Yen have substitutes. */
    CHECK(load_layout_file("jis109.ini", &g_kb, &km));
    CHECK(fw_key('`', 0, 0) == 1 && g_ev.key == PRIME_KEY_ZENKAKU_HANKAKU && g_ev.text == 0);
    prime_keymap_apply(&km, &g_ev);
    CHECK(g_ev.action == PRIME_ACTION_IME_TOGGLE);
    CHECK(fw_key('~', 0, 0) == 1 && g_ev.key == PRIME_KEY_ZENKAKU_HANKAKU);
    CHECK(typed('@') == '"' && typed('^') == '&' && typed('&') == '\'' && typed(')') == '_');
    CHECK(typed('[') == '@' && typed('{') == '`' && typed(']') == '[' && typed('}') == '{');
    CHECK(typed('\\') == ']' && typed('|') == '}' && typed('=') == '^' && typed('+') == '~');
    CHECK(typed('\'') == ':' && typed('"') == '*' && typed(':') == '+' && typed(';') == ';');
    CHECK(typed_altgr('=', false) == '\\' && typed_altgr('+', true) == '|');
    CHECK(typed_altgr('/', false) == '\\' && typed_altgr('?', true) == '_');
    CHECK(typed('k') == 'k');

    /* EFI_HII_KEYBOARD_LAYOUT -> table. */
    uint8_t hii[23 + 5 * 16];
    memset(hii, 0, sizeof(hii));
    hii[0] = sizeof(hii);
    hii[22] = 5;
    put_hii_key(hii + 23, 32, (const uint16_t[4]){ 'a', 'A', 0xe1, 0 }, 0, 3);  /* C1 */
    put_hii_key(hii + 39, 70, (const uint16_t[4]){ '2', '"', 0xb2, 0 }, 0, 1); /* E2 */
    put_hii_key(hii + 55, 13, (const uint16_t[4]){ 0x0d, 0x0d, 0, 0 }, 0, 0);  /* Enter */
    put_hii_key(hii + 71, 86, (const uint16_t[4]){ '/', '/', 0, 0 }, 0, 0);    /* keypad */
    put_hii_key(hii + 87, 68, (const uint16_t[4]){ 0xe0, 0, 0, 0 }, 0x15, 0); /* NS dependency */
    CHECK(prime_uefi_layout_from_hii(hii, sizeof(hii), &l) == PRIME_OK);
    CHECK(l.keys[0x04].ch[0] == 'a' && l.keys[0x04].ch[2] == 0xe1);
    CHECK(l.keys[0x04].flags & PRIME_LAYOUT_KEY_CAPS);
    CHECK(l.keys[0x1f].ch[1] == '"' && !(l.keys[0x1f].flags & PRIME_LAYOUT_KEY_CAPS));
    CHECK(!(l.keys[0x28].flags & PRIME_LAYOUT_KEY_DEFINED));
    CHECK(!(l.keys[0x54].flags & PRIME_LAYOUT_KEY_DEFINED));
    CHECK(!(l.keys[0x35].flags & PRIME_LAYOUT_KEY_DEFINED));
    CHECK(prime_uefi_layout_from_hii(hii, 22, &l) == PRIME_E_FORMAT);
    CHECK(prime_uefi_layout_from_hii(hii, sizeof(hii) - 1, &l) == PRIME_E_FORMAT);
    hii[22] = 6;
    CHECK(prime_uefi_layout_from_hii(hii, sizeof(hii), &l) == PRIME_E_FORMAT);
    hii[22] = 1; /* only Enter */
    put_hii_key(hii + 23, 13, (const uint16_t[4]){ 0x0d, 0x0d, 0, 0 }, 0, 0);
    CHECK(prime_uefi_layout_from_hii(hii, sizeof(hii), &l) == PRIME_E_NOT_FOUND);
}

/* ---------------------------------------------------- Windows translation */

static bool win32_key(uint32_t vk, uint32_t text, bool extended, const uint8_t *ks,
                      prime_key_event_t *ev)
{
    prime_win32_key_t k = { vk, 0x1e, extended, false, ks, text };
    return prime_win32_translate_key(&k, ev);
}

static void *method_alloc(void *user, size_t size) { return malloc(size); }
static void method_free(void *user, void *ptr) { free(ptr); }

static void test_win32_preferred_method(void)
{
    /* Two dictionary-free methods suffice to check ID and profile order. */
    prime_host_t host = {NULL, method_alloc, method_free};
    prime_engine_t *engine = NULL;
    CHECK(prime_engine_create(&host, &engine) == PRIME_OK);
    CHECK(prime_win32_preferred_method(engine, "missing") == PRIME_METHOD_NONE);
    const char first[] = "[method]\nid=first\nengine=hangul\n";
    const char second[] = "[method]\nid=second\nengine=hangul\n";
    CHECK(prime_engine_add_method(engine, first, sizeof(first) - 1, NULL, 0) == PRIME_OK);
    CHECK(prime_engine_add_method(engine, second, sizeof(second) - 1, NULL, 0) == PRIME_OK);
    CHECK(prime_win32_preferred_method(engine, "second") == 1);
    CHECK(prime_win32_preferred_method(engine, "first") == 0);
    CHECK(prime_win32_preferred_method(engine, "uninstalled") == 0);
    CHECK(prime_engine_destroy(engine) == PRIME_OK);
}

static void test_win32_input_mode(void)
{
    CHECK(!prime_win32_private_scope(0) && !prime_win32_private_scope(57));
    CHECK(prime_win32_private_scope(31) && prime_win32_private_scope(61));
    CHECK(!prime_win32_private_scope(62) && !prime_win32_private_scope(67));
    for (int i = 63; i <= 66; i++)
        CHECK(prime_win32_private_scope(i));
    prime_state_t st = {0};
    st.has_punct = true;
    const uint32_t other = 0x80000080u;
    const uint32_t chinese = PRIME_MODE_NATIVE | PRIME_MODE_SYMBOL;
    const uint32_t japanese = PRIME_MODE_NATIVE | PRIME_MODE_FULLSHAPE | PRIME_MODE_ROMAN;
    CHECK(prime_win32_conversion(&st, false, chinese) == 0);
    CHECK(!prime_win32_ascii_punct(&st, 0));
    st.enabled = true;
    CHECK(prime_win32_conversion(&st, false, other | japanese) == (other | chinese));
    CHECK(prime_win32_ascii_punct(&st, PRIME_MODE_NATIVE));
    st.ascii_punct = true;
    CHECK(prime_win32_conversion(&st, false, chinese) == PRIME_MODE_NATIVE);
    CHECK(!prime_win32_ascii_punct(&st, chinese));
    CHECK(prime_win32_ascii_punct(&st, 0));
    st.has_punct = false;
    CHECK(prime_win32_ascii_punct(&st, chinese));
    CHECK(prime_win32_conversion(&st, true, chinese | PRIME_MODE_KATAKANA) == japanese);
    CHECK(prime_win32_conversion(&st, false, japanese) == PRIME_MODE_NATIVE);
    st.enabled = false;
    CHECK(prime_win32_conversion(&st, true, other | japanese) == other);
}

static void test_win32_translate(void)
{
    static prime_keymap_t km;
    uint8_t ks[256] = { 0 };
    prime_key_event_t ev;

    prime_keymap_load_default(&km, "windows");

    /* Letters: code folded to lower case, text as typed. */
    CHECK(win32_key('A', 'a', false, ks, &ev));
    CHECK(ev.key == PRIME_KEY_CHAR && ev.code == 'a' && ev.text == 'a' && ev.mods == 0);
    CHECK(ev.source == PRIME_KEY_SOURCE_WIN32 && ev.raw_char == 'A' && ev.raw_scan == 0x1e);
    ks[0x10] = 0x80; /* Shift */
    CHECK(win32_key('A', 'A', false, ks, &ev));
    CHECK(ev.code == 'a' && ev.text == 'A' && ev.mods == PRIME_MOD_SHIFT);
    CHECK(win32_key('1', '!', false, ks, &ev) && ev.code == '!');
    ks[0x10] = 0;
    CHECK(win32_key('1', '1', false, ks, &ev));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SELECT_1);
    /* Dead keys and keys without text are not translated. */
    CHECK(!win32_key(0xde, 0, false, ks, &ev));
    CHECK(!win32_key(0x0c, 0, false, ks, &ev)); /* VK_CLEAR */

    /* Ctrl clears the text; Ctrl+Space toggles, Ctrl+Shift+Space cycles. */
    ks[0x11] = ks[0xa2] = 0x80;
    CHECK(win32_key(0xbe, '.', false, ks, &ev) && ev.text == 0);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_PUNCT_TOGGLE);
    CHECK(win32_key('K', 'k', false, ks, &ev));
    CHECK(ev.code == 'k' && ev.text == 0 && ev.mods == PRIME_MOD_CTRL);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SEGMENT_SHRINK);
    CHECK(win32_key(0x20, ' ', false, ks, &ev) && ev.key == PRIME_KEY_SPACE && ev.text == 0);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_IME_TOGGLE);
    ks[0x10] = 0x80;
    CHECK(win32_key(0x20, ' ', false, ks, &ev));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_METHOD_NEXT);
    ks[0x10] = 0;

    /* AltGr (LCtrl + RAlt) types; Alt alone does not. */
    ks[0x12] = ks[0xa5] = 0x80;
    CHECK(win32_key('Q', '@', false, ks, &ev));
    CHECK(ev.text == '@' && (ev.mods & PRIME_MOD_ALTGR) && !(ev.mods & PRIME_MOD_CTRL));
    ks[0x11] = ks[0xa2] = ks[0xa5] = 0;
    ks[0xa4] = 0x80;
    CHECK(win32_key('X', 'x', false, ks, &ev) && ev.text == 0 && ev.mods == PRIME_MOD_ALT);
    /* Alt+` arrives as VK_KANJI: a toggle whatever the modifiers. */
    CHECK(win32_key(0x19, 0, false, ks, &ev));
    CHECK(ev.key == PRIME_KEY_ZENKAKU_HANKAKU && ev.mods == 0);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_IME_TOGGLE);
    ks[0x12] = ks[0xa4] = 0;

    /* F11 / F12 belong to applications on Windows. */
    CHECK(win32_key(0x7b, 0, false, ks, &ev) && ev.key == PRIME_KEY_F12);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_NONE);
    CHECK(win32_key(0x7a, 0, false, ks, &ev) && ev.key == PRIME_KEY_F11);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_NONE);
    CHECK(win32_key(0x75, 0, false, ks, &ev));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_TO_HIRAGANA);
    CHECK(win32_key(0x87, 0, false, ks, &ev) && ev.key == PRIME_KEY_F24);

    /* Japanese keys. */
    CHECK(win32_key(0xf3, 0, false, ks, &ev) && ev.key == PRIME_KEY_ZENKAKU_HANKAKU);
    CHECK(win32_key(0xf4, 0, false, ks, &ev) && ev.key == PRIME_KEY_ZENKAKU_HANKAKU);
    CHECK(win32_key(0xf2, 0, false, ks, &ev) && ev.key == PRIME_KEY_KATAKANA_HIRAGANA);
    CHECK(win32_key(0xf0, 0, false, ks, &ev) && ev.key == PRIME_KEY_EISU);
    CHECK(win32_key(0x1c, 0, false, ks, &ev) && ev.key == PRIME_KEY_HENKAN);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_CONVERT);
    CHECK(win32_key(0x1d, 0, false, ks, &ev) && ev.key == PRIME_KEY_MUHENKAN);
    CHECK(win32_key(0x15, 0, false, ks, &ev) && ev.key == PRIME_KEY_KATAKANA_HIRAGANA);

    /* Korean profile: the same VKs are 한/영 (also Right Alt, so Alt is
     * held) and 한자. */
    prime_win32_key_t kr = { 0x15, 0x38, true, false, ks, 0, true };
    ks[0x12] = ks[0xa5] = 0x80;
    CHECK(prime_win32_translate_key(&kr, &ev) && ev.key == PRIME_KEY_HANGUL && ev.mods == 0);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_IME_TOGGLE);
    ks[0x12] = ks[0xa5] = 0;
    kr.vk = 0x19;
    CHECK(prime_win32_translate_key(&kr, &ev) && ev.key == PRIME_KEY_HANJA);
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_NONE);
    kr.vk = 'A';
    kr.text = 'a';
    CHECK(prime_win32_translate_key(&kr, &ev) && ev.key == PRIME_KEY_CHAR && ev.text == 'a');

    /* Navigation: extended keys, or the keypad with Num Lock off. */
    ks[0x10] = 0x80;
    CHECK(win32_key(0x25, 0, true, ks, &ev) && ev.key == PRIME_KEY_LEFT && !(ev.flags & PRIME_KEYF_KEYPAD));
    CHECK(prime_keymap_lookup(&km, &ev) == PRIME_ACTION_SEGMENT_SHRINK);
    ks[0x10] = 0;
    CHECK(win32_key(0x24, 0, false, ks, &ev) && ev.key == PRIME_KEY_HOME && (ev.flags & PRIME_KEYF_KEYPAD));
    CHECK(win32_key(0x0d, '\r', true, ks, &ev) && ev.key == PRIME_KEY_ENTER && (ev.flags & PRIME_KEYF_KEYPAD));
    CHECK(win32_key(0x0d, '\r', false, ks, &ev) && ev.key == PRIME_KEY_ENTER && !(ev.flags & PRIME_KEYF_KEYPAD));
    CHECK(win32_key(0x08, 8, false, ks, &ev) && ev.key == PRIME_KEY_BACKSPACE && ev.text == 0);
    CHECK(win32_key(0x1b, 0x1b, false, ks, &ev) && ev.key == PRIME_KEY_ESCAPE);

    /* Keypad characters: the layout's text wins (decimal comma). */
    ks[0x90] = 1; /* Num Lock */
    CHECK(win32_key(0x63, '3', false, ks, &ev));
    CHECK(ev.key == PRIME_KEY_CHAR && ev.code == '3' && (ev.flags & PRIME_KEYF_KEYPAD));
    CHECK(ev.mods == PRIME_MOD_NUM_LOCK);
    CHECK(win32_key(0x6e, ',', false, ks, &ev) && ev.code == ',');
    CHECK(win32_key(0x6b, 0, false, ks, &ev) && ev.code == '+');
    ks[0x90] = 0;

    /* Modifiers alone are partial keystrokes; locks are reported. */
    ks[0x14] = 1;
    CHECK(win32_key(0x10, 0, false, ks, &ev));
    CHECK(ev.key == PRIME_KEY_MODIFIER && (ev.flags & PRIME_KEYF_PARTIAL) &&
          ev.mods == PRIME_MOD_CAPS_LOCK);
    CHECK(prime_win32_is_modifier(0xa1) && prime_win32_is_modifier(0x5b) &&
          !prime_win32_is_modifier('A'));
    ks[0x14] = 0;

    /* A supplementary-plane character from the layout. */
    CHECK(win32_key('A', 0x1f600, false, ks, &ev) && ev.text == 0x1f600);
}

static void test_utf16(void)
{
    uint16_t buf[16];
    const char s[] = "a\xe4\xb8\xad\xf0\x9f\x98\x80z"; /* a 中 😀 z */
    size_t len = sizeof(s) - 1;

    CHECK(prime_utf8_to_utf16(s, len, buf, 16) == 5);
    CHECK(buf[0] == 'a' && buf[1] == 0x4e2d && buf[2] == 0xd83d && buf[3] == 0xde00 &&
          buf[4] == 'z');
    /* A surrogate pair is never split. */
    buf[2] = 0;
    CHECK(prime_utf8_to_utf16(s, len, buf, 3) == 5 && buf[2] == 0);
    CHECK(prime_utf8_to_utf16(s, len, NULL, 0) == 5);
    /* Invalid UTF-8 becomes U+FFFD. */
    CHECK(prime_utf8_to_utf16("\xff", 1, buf, 16) == 1 && buf[0] == 0xfffd);

    CHECK(prime_utf16_offset(s, len, 0) == 0);
    CHECK(prime_utf16_offset(s, len, 1) == 1);
    CHECK(prime_utf16_offset(s, len, 4) == 2);
    CHECK(prime_utf16_offset(s, len, 8) == 4);
    CHECK(prime_utf16_offset(s, len, 100) == 5);
}

/* ----------------------------------------------------------- PrimeSetup */

static prime_setup_kind_t setup_kind(const char *s)
{
    return prime_setup_classify(s, strlen(s));
}

static void test_setup(void)
{
    /* Only change the effective Windows setting. Keep BOM, case, quotes,
     * inline comments, unrelated sections and line endings byte for byte. */
    const char cfg[] = "\xef\xbb\xbf[ime]\r\nlearning=on\r\n[Windows]\r\nlearning=yes\r\n"
                       "  LEARNING = off ; disabled\r\n[other]\r\nlearning=0";
    const char expected[] = "\xef\xbb\xbf[ime]\r\nlearning=on\r\n[Windows]\r\nlearning=yes\r\n"
                            "  LEARNING = true ; disabled\r\n[other]\r\nlearning=0";
    char out[sizeof(cfg) + PRIME_LEARNING_EXTRA];
    bool enabled;
    size_t written = prime_setup_learning(cfg, strlen(cfg), &enabled, true, out);
    CHECK(!enabled && written == strlen(expected) && !memcmp(out, expected, written));
    const char quoted[] = "[windows]\nlearning=\"1\"\n";
    written = prime_setup_learning(quoted, strlen(quoted), &enabled, false, out);
    CHECK(enabled && written == strlen("[windows]\nlearning=\"false\"\n") &&
          !memcmp(out, "[windows]\nlearning=\"false\"\n", written));
    const char missing[] = "[windows]\n  enabled=true\n";
    written = prime_setup_learning(missing, strlen(missing), &enabled, true, out);
    CHECK(!enabled && written == strlen("[windows]\nlearning = true\n  enabled=true\n") &&
          !memcmp(out, "[windows]\nlearning = true\n  enabled=true\n", written));
    const char other[] = "[ime]\r\nlearning=on";
    written = prime_setup_learning(other, strlen(other), &enabled, true, out);
    CHECK(!enabled && written <= strlen(other) + PRIME_LEARNING_EXTRA);
    CHECK(prime_setup_learning(out, written, &enabled, true, NULL) == written && enabled);

    CHECK(setup_kind("PrimeTsf.dll") == PRIME_SETUP_DLL);
    CHECK(setup_kind("primetsf.DLL") == PRIME_SETUP_DLL);
    CHECK(setup_kind("x86\\PrimeTsf.dll") == PRIME_SETUP_DLL);
    CHECK(setup_kind("ARM64\\PrimeTsf.dll") == PRIME_SETUP_DLL);
    CHECK(setup_kind("PrimeSetup.exe") == PRIME_SETUP_EXE);
    CHECK(setup_kind("x86\\PrimeSetup.exe") == PRIME_SETUP_EXE);
    CHECK(setup_kind("arm64\\PrimeSetup.exe") == PRIME_SETUP_EXE);
    CHECK(setup_kind("prime.ini") == PRIME_SETUP_DATA);
    CHECK(setup_kind("notepad.ini") == PRIME_SETUP_DATA);
    CHECK(setup_kind("Installed.ini") == PRIME_SETUP_GENERATED);
    CHECK(setup_kind("dict\\pinyin.dict") == PRIME_SETUP_DATA);
    CHECK(setup_kind("fonts\\unifont_jp.bin") == PRIME_SETUP_DATA);
    CHECK(setup_kind("licenses\\LVGL-MIT.txt") == PRIME_SETUP_DATA);
    CHECK(setup_kind("methods\\wubi86.ini") == PRIME_SETUP_DATA);
    CHECK(setup_kind("layouts\\jis109.ini") == PRIME_SETUP_DATA);
    CHECK(setup_kind("licenses\\a.b-c.txt") == PRIME_SETUP_DATA);
    /* Anything else: names, directories, traversal, separators. */
    CHECK(setup_kind("") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("other.ini") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("PrimeTsf.pdb") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("x86\\prime.ini") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("x64\\PrimeTsf.dll") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\pinyin.exe") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\.dict") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\-a.dict") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\a b.dict") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\..\\prime.ini") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\sub\\a.dict") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict/pinyin.dict") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("\\prime.ini") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("C:\\prime.ini") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("..\\PrimeTsf.dll") == PRIME_SETUP_INVALID);
    CHECK(setup_kind("dict\\") == PRIME_SETUP_INVALID);
    CHECK(prime_setup_classify("prime.ini\0x", 11) == PRIME_SETUP_INVALID);

    prime_methods_t methods, profiles[PRIME_PROFILE_COUNT];
    CHECK(!prime_methods_parse(&methods, "", 0));
    CHECK(!prime_methods_parse(&methods, "bad/id", 6));
    CHECK(!prime_methods_parse(&methods, "a,,b", 4));
    CHECK(!prime_methods_parse(&methods, "a,", 2));
    CHECK(!prime_methods_parse(&methods, "a\0b", 3));
    const char state[] = "[installation]\r\nmethods=Pinyin, japanese-lite, pinyin\r\n";
    CHECK(prime_methods_read(&methods, state, sizeof(state) - 1));
    CHECK(methods.count == 2 && prime_methods_has(&methods, "PINYIN"));
    char saved[PRIME_SETUP_STATE_CAP];
    size_t bytes = prime_methods_write(&methods, saved);
    CHECK(bytes == strlen(saved));
    CHECK(!strcmp(saved, "[installation]\r\nmethods = pinyin,japanese-lite\r\n"));
    prime_methods_t available, catalog;
    CHECK(prime_methods_parse(&available, "pinyin,japanese", 15));
    CHECK(prime_methods_catalog(&catalog, &available, &methods));
    CHECK(catalog.count == 3 && !strcmp(catalog.id[0], "japanese") &&
          !strcmp(catalog.id[1], "japanese-lite") && !strcmp(catalog.id[2], "pinyin"));
    CHECK(prime_methods_read(&methods, saved, bytes) && methods.count == 2);
    CHECK(prime_methods_profiles("", 0, &methods, profiles) ==
          ((1u << PRIME_ZH_CN) | (1u << PRIME_JA_JP)));
    CHECK(profiles[PRIME_ZH_CN].count == 1 && profiles[PRIME_JA_JP].count == 1 &&
          !strcmp(profiles[PRIME_JA_JP].id[0], "japanese-lite"));
    CHECK(prime_methods_parse(&methods, "cangjie5", 8));
    CHECK(prime_methods_profiles("", 0, &methods, profiles) ==
          ((1u << PRIME_ZH_HK) | (1u << PRIME_ZH_TW)));
    const char config[] = "[windows]\nzh_TW=\nzh_HK=quick5 cangjie5\n";
    CHECK(prime_methods_add(&methods, "quick5", 6));
    CHECK(prime_methods_profiles(config, sizeof(config) - 1, &methods, profiles) ==
          (1u << PRIME_ZH_HK));
    CHECK(profiles[PRIME_ZH_HK].count == 2 && !strcmp(profiles[PRIME_ZH_HK].id[0], "quick5"));
    CHECK(prime_methods_profiles("", 0, NULL, profiles) == (1u << PRIME_PROFILE_COUNT) - 1);
    /* Built-in defaults follow data/prime.ini, including new layouts. */
    CHECK(prime_methods_parse(&methods, "abc,zrm,sogou", 13));
    CHECK(prime_methods_profiles("", 0, &methods, profiles) == (1u << PRIME_ZH_CN));
    CHECK(profiles[PRIME_ZH_CN].count == 3 && !strcmp(profiles[PRIME_ZH_CN].id[0], "zrm"));
    const char off[] = "[windows]\nzh_CN=\n";
    CHECK(!prime_methods_profiles(off, sizeof(off) - 1, &methods, profiles));
    const char alternatives[] = "[windows]\nzh_CN=custom,sogou,other,abc\n"
                                "[method_fallbacks]\ncustom=zrm\nother=custom\nabc=sogou\n";
    CHECK(prime_methods_profiles(alternatives, sizeof(alternatives) - 1, &methods, profiles) ==
          (1u << PRIME_ZH_CN));
    CHECK(profiles[PRIME_ZH_CN].count == 3 && !strcmp(profiles[PRIME_ZH_CN].id[0], "zrm") &&
          !strcmp(profiles[PRIME_ZH_CN].id[1], "sogou") && !strcmp(profiles[PRIME_ZH_CN].id[2], "abc"));
    const char chain[] = "[windows]\nzh_CN=a\n[method_fallbacks]\na=b\nb=zrm\n";
    CHECK(!prime_methods_profiles(chain, sizeof(chain) - 1, &methods, profiles));
    const char unsafe[] = "[windows]\nzh_CN=abc\n[method_fallbacks]\nabc=../other\n";
    CHECK(!prime_methods_profiles(unsafe, sizeof(unsafe) - 1, &methods, profiles));
    CHECK(prime_methods_parse(&methods, "japanese-lite", 13));
    const char disable[] = "[method_fallbacks]\njapanese=\n";
    CHECK(!prime_methods_profiles(disable, sizeof(disable) - 1, &methods, profiles));
    const char invalid[] = "[installation]\nmethods=pinyin\nmethods=hangul2\n";
    CHECK(!prime_methods_read(&methods, invalid, sizeof(invalid) - 1));
    prime_setup_method_t method;
    const char custom[] = "\xef\xbb\xbf[method]\nid=custom\nengine=hangul\n"
                          "Name = \"한국어 Test\"\n[other]\nname=ignored";
    CHECK(prime_setup_parse_method(custom, sizeof(custom) - 1, "custom", &method));
    CHECK(method.count == 0 && !strcmp(method.name, "한국어 Test"));
    const char ini[] = "[method]\nid=test\nengine=table\ndictionary=dict/shared.dict";
    CHECK(prime_setup_parse_method(ini, sizeof(ini) - 1, "test", &method));
    CHECK_STR(method.name, "test");
    CHECK(method.count == 1 && !strcmp(method.path[0], "dict\\shared.dict"));
    CHECK(!prime_setup_parse_method(ini, sizeof(ini) - 1, "other", &method));
    const char no_id[] = "[method]\nengine=hangul\n";
    CHECK(!prime_setup_parse_method(no_id, sizeof(no_id) - 1, "test", &method));
    const char dup[] = "[method]\nid=test\nengine=hangul\nid=test\n";
    CHECK(!prime_setup_parse_method(dup, sizeof(dup) - 1, "test", &method));
    const char blank[] = "[method]\nid=test\nengine=hangul\nname=\"   \"";
    CHECK(prime_setup_parse_method(blank, sizeof(blank) - 1, "test", &method));
    CHECK_STR(method.name, "test");
    const char nul[] = "[method]\nid=test\nengine=hangul\nname=foo\0bar";
    CHECK(prime_setup_parse_method(nul, sizeof(nul) - 1, "test", &method));
    CHECK_STR(method.name, "test");
    const char long_name[] = "[method]\nid=test\nengine=hangul\nname="
                             "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    CHECK(prime_setup_parse_method(long_name, sizeof(long_name) - 1, "test", &method));
    CHECK_STR(method.name, "test");
    const char escape[] = "[method]\nid=test\nengine=table\ndictionary=dict/../x.dict";
    CHECK(!prime_setup_parse_method(escape, sizeof(escape) - 1, "test", &method));
    const char mix[] = "[method]\nid=test\nengine=mixed\ndictionary=dict/pinyin.dict\n"
                       "table_dictionary=dict/wubi86.dict";
    CHECK(prime_setup_parse_method(mix, sizeof(mix) - 1, "test", &method));
    CHECK(method.count == 2 && !strcmp(method.path[0], "dict\\pinyin.dict") &&
          !strcmp(method.path[1], "dict\\wubi86.dict"));
    CHECK(!prime_setup_parse_method(mix, sizeof(mix) - 1 - strlen("table_dictionary=dict/wubi86.dict"),
                                    "test", &method));
    const char bad[] = "[method]\nid=test\nengine=mixed\ndictionary=dict/pinyin.dict\n"
                       "table_dictionary=dict/../x.dict";
    CHECK(!prime_setup_parse_method(bad, sizeof(bad) - 1, "test", &method));

    /* Manifest lines: BOM, CRLF / LF, empty lines, no final break. */
    const char m[] = "\xef\xbb\xbfPrimeTsf.dll\r\n\r\ndict\\a.dict\nx86\\PrimeTsf.dll";
    size_t pos = 0, n;
    const char *line;
    CHECK(prime_setup_next_line(m, sizeof(m) - 1, &pos, &line, &n) && n == 12 &&
          memcmp(line, "PrimeTsf.dll", 12) == 0);
    CHECK(prime_setup_next_line(m, sizeof(m) - 1, &pos, &line, &n) && n == 11 &&
          memcmp(line, "dict\\a.dict", 11) == 0);
    CHECK(prime_setup_next_line(m, sizeof(m) - 1, &pos, &line, &n) && n == 16 &&
          memcmp(line, "x86\\PrimeTsf.dll", 16) == 0);
    CHECK(!prime_setup_next_line(m, sizeof(m) - 1, &pos, &line, &n));
    pos = 0;
    CHECK(!prime_setup_next_line("\r\n\n", 3, &pos, &line, &n));
    pos = 0;
    CHECK(!prime_setup_next_line("", 0, &pos, &line, &n));

    prime_setup_plan_t plan;
    prime_setup_plan(PRIME_SETUP_X64, &plan);
    CHECK(strcmp(plan.dll, "PrimeTsf.dll") == 0 && strcmp(plan.setup, "PrimeSetup.exe") == 0 &&
          strcmp(plan.wow_dll, "x86\\PrimeTsf.dll") == 0);
    prime_setup_plan(PRIME_SETUP_X86, &plan);
    CHECK(strcmp(plan.dll, "x86\\PrimeTsf.dll") == 0 &&
          strcmp(plan.setup, "x86\\PrimeSetup.exe") == 0 && plan.wow_dll == NULL);
    prime_setup_plan(PRIME_SETUP_ARM64, &plan);
    CHECK(strcmp(plan.dll, "arm64\\PrimeTsf.dll") == 0 &&
          strcmp(plan.setup, "arm64\\PrimeSetup.exe") == 0 &&
          strcmp(plan.wow_dll, "x86\\PrimeTsf.dll") == 0);
    /* Every planned path is a valid package path of its kind. */
    for (int a = PRIME_SETUP_X86; a <= PRIME_SETUP_ARM64; a++) {
        prime_setup_plan((prime_setup_arch_t)a, &plan);
        CHECK(setup_kind(plan.dll) == PRIME_SETUP_DLL);
        CHECK(setup_kind(plan.setup) == PRIME_SETUP_EXE);
        CHECK(!plan.wow_dll || setup_kind(plan.wow_dll) == PRIME_SETUP_DLL);
    }

    CHECK(prime_setup_dll_is_wow(PRIME_SETUP_X64, "x86\\PrimeTsf.dll", 16));
    CHECK(prime_setup_dll_is_wow(PRIME_SETUP_ARM64, "X86\\primetsf.dll", 16));
    CHECK(!prime_setup_dll_is_wow(PRIME_SETUP_X86, "x86\\PrimeTsf.dll", 16));
    CHECK(!prime_setup_dll_is_wow(PRIME_SETUP_X64, "PrimeTsf.dll", 12));
    /* Earlier ARM64 installs put the ARM64 DLL at the top. */
    CHECK(!prime_setup_dll_is_wow(PRIME_SETUP_ARM64, "PrimeTsf.dll", 12));
    CHECK(!prime_setup_dll_is_wow(PRIME_SETUP_ARM64, "arm64\\PrimeTsf.dll", 18));
}

/* -------------------------------------------------------------- unifont */

static void test_unifont(void)
{
    FILE *f = fopen(PRIME_STAGE_DIR "/fonts/unifont.bin", "rb");
    CHECK(f != NULL);
    if (!f)
        return;
    fseek(f, 0, SEEK_END);
    size_t size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = malloc(size);
    CHECK(fread(data, 1, size, f) == size);
    fclose(f);

    prime_unifont_data_t font;
    prime_unifont_glyph_t g;
    CHECK(prime_unifont_open(&font, data, size) == PRIME_OK);
    CHECK(font.hdr->height == 16 && font.hdr->descent == 2);
    CHECK(font.hdr->glyph_count > 100000);
    CHECK(strstr(font.info, "OFL") != NULL);

    CHECK(prime_unifont_find(&font, 'A', &g) && g.width == 8 && !g.combining);
    /* 'A' in Unifont: row 4 is 0x18. */
    CHECK(g.bitmap[4] == 0x18);
    CHECK(prime_unifont_find(&font, 0x6f22, &g) && g.width == 16);  /* 漢 */
    CHECK(prime_unifont_find(&font, 0x3042, &g) && g.width == 16);  /* あ */
    CHECK(prime_unifont_find(&font, 0xac00, &g) && g.width == 16);  /* 가 */
    CHECK(prime_unifont_find(&font, 0x3105, &g) && g.width == 16);  /* ㄅ */
    CHECK(prime_unifont_find(&font, 0x0301, &g) && g.combining && g.x_offset == -8);
    CHECK(prime_unifont_find(&font, 0x2000b, &g) && g.width == 16); /* 𠀋, plane 2 */
    CHECK(prime_unifont_find(&font, 0x1f600, &g));                  /* plane 1 emoji */
    CHECK(!prime_unifont_find(&font, 0xe000, &g));
    CHECK(!prime_unifont_find(&font, 0x10ffff, &g));

    /* Corruption is rejected. */
    uint8_t *bad = malloc(size);
    memcpy(bad, data, size);
    CHECK(prime_unifont_open(&font, bad, size - 1) == PRIME_E_FORMAT);
    bad[0] = 'X';
    CHECK(prime_unifont_open(&font, bad, size) == PRIME_E_FORMAT);
    memcpy(bad, data, size);
    prime_ufnt_header_t *h = (prime_ufnt_header_t *)bad;
    h->range_count += 1000000;
    CHECK(prime_unifont_open(&font, bad, size) == PRIME_E_FORMAT);
    memcpy(bad, data, size);
    prime_ufnt_range_t *r = (prime_ufnt_range_t *)(bad + h->range_offset);
    r[1].bitmap = 0xfffffff0u;
    CHECK(prime_unifont_open(&font, bad, size) == PRIME_E_FORMAT);
    free(bad);

    f = fopen(PRIME_STAGE_DIR "/fonts/unifont_jp.bin", "rb");
    CHECK(f != NULL);
    if (f) {
        fseek(f, 0, SEEK_END);
        size_t jsize = (size_t)ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *jdata = malloc(jsize);
        CHECK(fread(jdata, 1, jsize, f) == jsize);
        fclose(f);
        prime_unifont_data_t jp;
        prime_unifont_glyph_t a, b;
        CHECK(prime_unifont_open(&jp, jdata, jsize) == PRIME_OK);
        /* 直 (U+76F4) is drawn differently in the Japanese variant. */
        CHECK(prime_unifont_open(&font, data, size) == PRIME_OK);
        CHECK(prime_unifont_find(&font, 0x76f4, &a) && prime_unifont_find(&jp, 0x76f4, &b));
        CHECK(memcmp(a.bitmap, b.bitmap, 32) != 0);
        /* Shared glyphs (plane 1) come from unifont_upper in both. */
        CHECK(prime_unifont_find(&font, 0x1f600, &a) && prime_unifont_find(&jp, 0x1f600, &b));
        CHECK(memcmp(a.bitmap, b.bitmap, 32) == 0);
        free(jdata);
    }
    free(data);
}

#define RUN(t)                                                                         \
    do {                                                                               \
        fprintf(stderr, "== %s\n", #t);                                                \
        t();                                                                           \
    } while (0)

int main(void)
{
    RUN(test_libc);
#ifdef PRIME_TEST_SETJMP
    RUN(test_setjmp);
#endif
    RUN(test_utf8);
    RUN(test_ini);
    RUN(test_keymap);
    RUN(test_uefi_translate);
    RUN(test_layout);
    RUN(test_win32_input_mode);
    RUN(test_win32_preferred_method);
    RUN(test_win32_translate);
    RUN(test_utf16);
    RUN(test_setup);
    RUN(test_unifont);
    RUN(test_unpack);
    RUN(test_dict);
    RUN(test_ime);
    RUN(test_phonetic);
    RUN(test_japanese);
    RUN(test_hangul);
    RUN(test_learning);
    RUN(test_protocol);
    RUN(test_textbuf);
    RUN(test_textcodec);
    RUN(test_markdown);
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
