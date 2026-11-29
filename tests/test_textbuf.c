/* SPDX-License-Identifier: MPL-2.0 */
/* Host unit tests: editor text buffer (gap buffer, lines, undo) and file
 * encodings. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime_textbuf.h"
#include "prime_textcodec.h"
#include "test.h"

static const char *text_of(prime_textbuf_t *tb)
{
    static char buf[4096];
    size_t n = prime_textbuf_copy(tb, 0, prime_textbuf_length(tb), buf);
    buf[n] = '\0';
    return buf;
}

/* Recompute line starts from scratch and compare with the index. */
static bool lines_ok(const prime_textbuf_t *tb)
{
    size_t len = prime_textbuf_length(tb), line = 0;
    if (prime_textbuf_line_start(tb, 0) != 0)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (prime_textbuf_byte(tb, i) == '\n') {
            line++;
            if (line >= prime_textbuf_line_count(tb) || prime_textbuf_line_start(tb, line) != i + 1)
                return false;
        }
    }
    return line + 1 == prime_textbuf_line_count(tb);
}

static void test_textbuf_random(void)
{
    prime_textbuf_t tb;
    char model[8192];
    size_t mlen = 0;
    unsigned seed = 99;
    bool ok = true;

    prime_textbuf_init(&tb);
    for (int round = 0; round < 4000 && ok; round++) {
        seed = seed * 1103515245u + 12345u;
        size_t pos = mlen ? (seed >> 8) % (mlen + 1) : 0;
        seed = seed * 1103515245u + 12345u;
        if ((seed >> 16) % 3 != 0 || mlen < 10) {
            static const char *const pieces[] = { "a", "\n", "xy\nz", "中", "\n\n", "hello " };
            const char *p = pieces[(seed >> 4) % 6];
            size_t n = strlen(p);
            if (mlen + n >= sizeof(model))
                continue;
            ok &= prime_textbuf_insert(&tb, pos, p, n);
            memmove(model + pos + n, model + pos, mlen - pos);
            memcpy(model + pos, p, n);
            mlen += n;
        } else {
            size_t end = pos + (seed >> 20) % 7;
            if (end > mlen)
                end = mlen;
            ok &= prime_textbuf_delete(&tb, pos, end);
            memmove(model + pos, model + end, mlen - end);
            mlen -= end - pos;
        }
        if (round % 7 == 0)
            prime_textbuf_break(&tb);
        ok &= prime_textbuf_length(&tb) == mlen && memcmp(text_of(&tb), model, mlen) == 0;
        ok &= lines_ok(&tb);
    }
    CHECK(ok);

    /* Undo everything, then redo everything. */
    char final_text[8192];
    memcpy(final_text, model, mlen);
    size_t final_len = mlen, cursor;
    unsigned undos = 0;
    while (prime_textbuf_undo(&tb, &cursor)) {
        undos++;
        ok &= lines_ok(&tb);
    }
    CHECK(ok && prime_textbuf_length(&tb) == 0 && undos > 100);
    while (prime_textbuf_redo(&tb, &cursor))
        ok &= lines_ok(&tb);
    CHECK(ok && prime_textbuf_length(&tb) == final_len &&
          memcmp(text_of(&tb), final_text, final_len) == 0);
    prime_textbuf_free(&tb);
}

void test_textbuf(void)
{
    prime_textbuf_t tb;
    size_t cur = 0;

    prime_textbuf_init(&tb);
    CHECK(prime_textbuf_length(&tb) == 0 && prime_textbuf_line_count(&tb) == 1);
    CHECK(prime_textbuf_set(&tb, "abc\ndef\n\nxyz", 12));
    CHECK(prime_textbuf_line_count(&tb) == 4);
    CHECK(prime_textbuf_line_start(&tb, 1) == 4 && prime_textbuf_line_end(&tb, 1) == 7);
    CHECK(prime_textbuf_line_start(&tb, 2) == 8 && prime_textbuf_line_end(&tb, 2) == 8);
    CHECK(prime_textbuf_line_end(&tb, 3) == 12);
    CHECK(prime_textbuf_line_of(&tb, 0) == 0 && prime_textbuf_line_of(&tb, 3) == 0 &&
          prime_textbuf_line_of(&tb, 4) == 1 && prime_textbuf_line_of(&tb, 12) == 3);
    CHECK(!prime_textbuf_modified(&tb) && !prime_textbuf_can_undo(&tb));

    /* Typing merges into one undo step; break() separates steps. */
    CHECK(prime_textbuf_insert(&tb, 3, "1", 1));
    CHECK(prime_textbuf_insert(&tb, 4, "2", 1));
    CHECK(prime_textbuf_insert(&tb, 5, "\n", 1));
    CHECK_STR(text_of(&tb), "abc12\n\ndef\n\nxyz");
    CHECK(prime_textbuf_modified(&tb) && prime_textbuf_line_count(&tb) == 5);
    prime_textbuf_break(&tb);
    CHECK(prime_textbuf_delete(&tb, 0, 2));
    CHECK_STR(text_of(&tb), "c12\n\ndef\n\nxyz");
    CHECK(prime_textbuf_undo(&tb, &cur) && cur == 2);
    CHECK_STR(text_of(&tb), "abc12\n\ndef\n\nxyz");
    CHECK(prime_textbuf_undo(&tb, &cur) && cur == 3);
    CHECK_STR(text_of(&tb), "abc\ndef\n\nxyz");
    CHECK(!prime_textbuf_modified(&tb));
    CHECK(!prime_textbuf_undo(&tb, &cur));
    CHECK(prime_textbuf_redo(&tb, &cur) && cur == 6);
    CHECK(prime_textbuf_modified(&tb));
    prime_textbuf_mark_saved(&tb);
    CHECK(!prime_textbuf_modified(&tb));
    CHECK(prime_textbuf_redo(&tb, &cur) && cur == 0);
    CHECK(prime_textbuf_modified(&tb));
    CHECK(prime_textbuf_undo(&tb, &cur));
    CHECK(!prime_textbuf_modified(&tb));

    /* Backspace / Delete runs merge too; a new edit drops the redo tail. */
    prime_textbuf_set(&tb, "hello world", 11);
    prime_textbuf_delete(&tb, 10, 11);
    prime_textbuf_delete(&tb, 9, 10);
    prime_textbuf_delete(&tb, 0, 1);
    CHECK_STR(text_of(&tb), "ello wor");
    CHECK(prime_textbuf_undo(&tb, &cur));
    CHECK_STR(text_of(&tb), "hello world");
    CHECK(prime_textbuf_redo(&tb, &cur));
    CHECK(prime_textbuf_undo(&tb, &cur));
    prime_textbuf_insert(&tb, 0, ">", 1);
    CHECK(!prime_textbuf_can_redo(&tb));

    /* Code points, invalid bytes and words. */
    prime_textbuf_set(&tb, "a中\xff" "b", 6);
    CHECK(prime_textbuf_next(&tb, 0) == 1 && prime_textbuf_next(&tb, 1) == 4);
    CHECK(prime_textbuf_next(&tb, 4) == 5 && prime_textbuf_prev(&tb, 5) == 4);
    CHECK(prime_textbuf_prev(&tb, 4) == 1 && prime_textbuf_prev(&tb, 1) == 0);
    CHECK(prime_textbuf_char(&tb, 1) == 0x4e2d);
    prime_textbuf_set(&tb, "foo  bar.baz\nqux", 16);
    CHECK(prime_textbuf_word_right(&tb, 0) == 5);
    CHECK(prime_textbuf_word_right(&tb, 5) == 8);
    CHECK(prime_textbuf_word_right(&tb, 12) == 13);
    CHECK(prime_textbuf_word_left(&tb, 5) == 0);
    CHECK(prime_textbuf_word_left(&tb, 13) == 12);
    CHECK(prime_textbuf_word_left(&tb, 12) == 9);

    /* Find, with wrap-around and ASCII case folding. */
    prime_textbuf_set(&tb, "One two one TWO", 15);
    CHECK(prime_textbuf_find(&tb, 0, "one", 3, true, false) == 8);
    CHECK(prime_textbuf_find(&tb, 0, "one", 3, true, true) == 0);
    CHECK(prime_textbuf_find(&tb, 1, "one", 3, true, true) == 8);
    CHECK(prime_textbuf_find(&tb, 9, "one", 3, true, true) == 0);
    CHECK(prime_textbuf_find(&tb, 8, "two", 3, false, true) == 4);
    CHECK(prime_textbuf_find(&tb, 4, "two", 3, false, true) == 12);
    CHECK(prime_textbuf_find(&tb, 0, "three", 5, true, true) == SIZE_MAX);

    size_t dl;
    char *d = prime_textbuf_dup(&tb, 4, 7, &dl);
    CHECK(d && dl == 3 && strcmp(d, "two") == 0);
    free(d);
    prime_textbuf_free(&tb);

    prime_textbuf_init(&tb);
    CHECK(prime_textbuf_set(&tb, "saved", 5));
    CHECK(prime_textbuf_insert(&tb, 5, "\nedit", 5));
    for (int n = 0; n < 2; n++) {
        test_textbuf_fail_after(n); /* text allocation, then line allocation */
        CHECK(!prime_textbuf_set(&tb, "new\ndocument", 12));
        CHECK_STR(text_of(&tb), "saved\nedit");
        CHECK(lines_ok(&tb) && prime_textbuf_modified(&tb));
    }
    CHECK(prime_textbuf_undo(&tb, &cur) && !prime_textbuf_modified(&tb));
    CHECK_STR(text_of(&tb), "saved");
    prime_textbuf_free(&tb);

    test_textbuf_random();
}

void test_textcodec(void)
{
    prime_text_format_t f;
    size_t n;
    char *t;

    t = prime_text_decode("a\r\nb\rc\r\n", 8, &f, &n);
    CHECK(t && f.encoding == PRIME_ENC_UTF8 && f.crlf && n == 6 && memcmp(t, "a\nb\rc\n", 6) == 0);
    size_t sz;
    char *e = prime_text_encode(t, n, &f, &sz);
    CHECK(e && sz == 8 && memcmp(e, "a\r\nb\rc\r\n", 8) == 0);
    free(e);
    free(t);

    t = prime_text_decode("\xef\xbb\xbfx\ny", 6, &f, &n);
    CHECK(t && f.encoding == PRIME_ENC_UTF8_BOM && !f.crlf && n == 3 && strcmp(t, "x\ny") == 0);
    e = prime_text_encode(t, n, &f, &sz);
    CHECK(e && sz == 6 && memcmp(e, "\xef\xbb\xbfx\ny", 6) == 0);
    free(e);
    free(t);

    /* UTF-16LE with a surrogate pair and CRLF. */
    static const unsigned char u16[] = { 0xff, 0xfe, 0x2d, 0x4e, 0x0d, 0x00, 0x0a, 0x00,
                                         0x3d, 0xd8, 0x00, 0xde };
    t = prime_text_decode(u16, sizeof(u16), &f, &n);
    CHECK(t && f.encoding == PRIME_ENC_UTF16LE && f.crlf);
    CHECK(t && strcmp(t, "中\n\xf0\x9f\x98\x80") == 0);
    e = prime_text_encode(t, n, &f, &sz);
    CHECK(e && sz == sizeof(u16) && memcmp(e, u16, sz) == 0);
    free(e);
    f.encoding = PRIME_ENC_UTF16BE;
    f.crlf = false;
    e = prime_text_encode(t, n, &f, &sz);
    CHECK(e && sz == 10 && memcmp(e, "\xfe\xff\x4e\x2d\x00\x0a\xd8\x3d\xde\x00", 10) == 0);
    char *t2 = prime_text_decode(e, sz, &f, &n);
    CHECK(t2 && f.encoding == PRIME_ENC_UTF16BE && !f.crlf && strcmp(t2, t) == 0);
    free(t2);
    free(e);
    free(t);

    /* Unpaired surrogate and odd length. */
    static const unsigned char bad[] = { 0xff, 0xfe, 0x00, 0xdc, 0x41 };
    t = prime_text_decode(bad, sizeof(bad), &f, &n);
    CHECK(t && strcmp(t, "\xef\xbf\xbd\xef\xbf\xbd") == 0);
    free(t);
    CHECK_STR(prime_text_encoding_name(PRIME_ENC_UTF16BE), "UTF-16BE");
}
