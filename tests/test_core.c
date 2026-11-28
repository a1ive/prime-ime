/* SPDX-License-Identifier: MPL-2.0 */
/* Host unit tests for the M0 core: UTF-8, INI, keymap, UEFI key
 * translation, the UEFI libc shim and the unifont*.bin format. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime.h"
#include "prime_unifont.h"
#include "uefi_key_translate.h"

static int g_failures, g_checks;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        g_checks++;                                                                    \
        if (!(cond)) {                                                                 \
            g_failures++;                                                              \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);   \
        }                                                                              \
    } while (0)

#define CHECK_STR(a, b)                                                                \
    do {                                                                               \
        const char *a_ = (a), *b_ = (b);                                               \
        g_checks++;                                                                    \
        if (strcmp(a_, b_) != 0) {                                                     \
            g_failures++;                                                              \
            fprintf(stderr, "%s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, a_, b_);  \
        }                                                                              \
    } while (0)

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
    CHECK_STR(desc, "Zenkaku, F12");
    CHECK(lookup(&km, PRIME_KEY_ZENKAKU_HANKAKU, 0, 0) == PRIME_ACTION_IME_TOGGLE);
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
    RUN(test_unifont);
    printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
