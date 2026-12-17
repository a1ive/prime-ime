/* SPDX-License-Identifier: MPL-2.0 */
/* Minimal check macros shared by the host unit tests. */
#ifndef PRIME_TEST_H
#define PRIME_TEST_H

#include <stdio.h>
#include <string.h>

extern int g_failures, g_checks;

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

void test_unpack(void);
void test_dict(void);
void test_ime(void);
void test_phonetic(void);
void test_japanese(void);
void test_hangul(void);
void test_learning(void);
void test_markdown(void);
void test_protocol(void);
void test_textbuf_fail_after(int n);
void test_textbuf(void);
void test_textcodec(void);

#endif
