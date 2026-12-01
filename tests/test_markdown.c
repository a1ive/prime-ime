/* SPDX-License-Identifier: MPL-2.0 */
/* Markdown document model (widgets/markdown/prime_md.c). */
#include <stdlib.h>
#include <string.h>

#include "prime_md.h"
#include "test.h"

static char g_dump[8192];

static const char *dump(const char *src)
{
    prime_md_doc_t d;
    if (prime_md_parse(&d, src, strlen(src)) != PRIME_OK)
        return "(error)";
    prime_md_dump(&d, g_dump, sizeof(g_dump));
    prime_md_free(&d);
    return g_dump;
}

#define CHECK_MD(src, expected) CHECK_STR(dump(src), expected)

static void test_inline(void)
{
    CHECK_MD("# Title\n\nHello *em* **b** `c` ~~d~~ [l](u) ***x***\n",
             "H1 Title\n"
             "P Hello |[i]em| |[b]b| |[c]c| |[s]d| |[a]l| |[ib]x\n");
    CHECK_MD("###### six\nSetext\n===\n", "H6 six\nH1 Setext\n");
    /* Soft breaks: a space, except between two wide characters. */
    CHECK_MD("abc\ndef", "P abc def\n");
    CHECK_MD("中文\n测试\n", "P 中文测试\n");
    CHECK_MD("中文\nabc\n", "P 中文 abc\n");
    CHECK_MD("かな、\n漢字", "P かな、漢字\n");
    /* Hard breaks. */
    CHECK_MD("a  \nb\\\nc", "P a\\nb\\nc\n");
    /* Entities and NUL. */
    CHECK_MD("&amp; &copy; &#x4E2D; &#20013; &#0; &#xD800; &#9999999; &bogus; &ngE;",
             "P & © 中 中 \xef\xbf\xbd \xef\xbf\xbd \xef\xbf\xbd &bogus; \xe2\x89\xa7\xcc\xb8\n");
    {
        static const char nul[] = { 'a', 0, 'b' };
        prime_md_doc_t d;
        CHECK(prime_md_parse(&d, nul, sizeof(nul)) == PRIME_OK);
        prime_md_dump(&d, g_dump, sizeof(g_dump));
        CHECK_STR(g_dump, "P a\xef\xbf\xbd" "b\n");
        prime_md_free(&d);
    }
    /* Tabs in inline text become spaces. */
    CHECK_MD("a\tb", "P a b\n");
    /* Images show their alt text, raw HTML is text, footnote references. */
    CHECK_MD("![alt *x*](a.png)", "P [g][alt |[ig]x|[g]]\n");
    CHECK_MD("<b>x</b>\n\nA <i>y</i>", "P <b>x</b>\nP A <i>y</i>\n");
    CHECK_MD("a[^1] b[^n]\n\n[^n]: second\n[^1]: first\n",
             "P a|[n][1]| b|[n][2]\n"
             "FOOTNOTES\n"
             "  FN 1\n"
             "    P first\n"
             "  FN 2\n"
             "    P second\n");
    CHECK_MD("see https://example.com now", "P see |[a]https://example.com| now\n");
    CHECK_MD("", "");
    CHECK_MD("\n\n   \n", "");
}

static void test_blocks(void)
{
    CHECK_MD("```c\n\tx\ty\nz\n```\n", "CODE (c)     x   y\\nz\n");
    CHECK_MD("    indented\n\n", "CODE indented\n");
    CHECK_MD("```\n```\n", "CODE\n");
    CHECK_MD("```\n中\tx\n```", "CODE 中   x\n");
    CHECK_MD("a\n\n---\n\nb", "P a\nHR\nP b\n");
    CHECK_MD("- a\n- b\n  1. x\n  2. y\n",
             "UL tight\n"
             "  LI\n"
             "    P a\n"
             "  LI\n"
             "    P b\n"
             "    OL 1 tight\n"
             "      LI 1\n"
             "        P x\n"
             "      LI 2\n"
             "        P y\n");
    CHECK_MD("3. a\n\n4. b\n", "OL 3\n  LI 3\n    P a\n  LI 4\n    P b\n");
    CHECK_MD("- [ ] t\n- [x] d\n", "UL tight\n  LI [ ]\n    P t\n  LI [x]\n    P d\n");
    CHECK_MD("> q *e*\n>\n> > n\n", "QUOTE\n  P q |[i]e\n  QUOTE\n    P n\n");
    CHECK_MD("> [!WARNING]\n> careful\n", "ADM (warning)\n  P careful\n");
    CHECK_MD("| a | b | c |\n|:-|-:|:-:|\n| 1 | **2** |\n",
             "TABLE 3\n"
             "  TR head\n"
             "    TH:l a\n"
             "    TH:r b\n"
             "    TH:c c\n"
             "  TR\n"
             "    TD:l 1\n"
             "    TD:r [b]2\n"
             "    TD:c\n");
    /* Lists nest the list level. */
    {
        prime_md_doc_t d;
        const char *src = "- a\n  - b\n    - c\n";
        CHECK(prime_md_parse(&d, src, strlen(src)) == PRIME_OK);
        unsigned levels = 0;
        for (uint32_t i = 0; i < d.nnode; i++) {
            if (d.nodes[i].kind == PRIME_MD_UL)
                levels = levels * 10 + d.nodes[i].level + 1;
        }
        CHECK(levels == 123);
        prime_md_free(&d);
    }
}

static void test_depth(void)
{
    char src[256];
    size_t n = 0;
    for (int i = 0; i < 40; i++)
        src[n++] = '>';
    memcpy(src + n, " deep\n", 7);
    prime_md_doc_t d;
    CHECK(prime_md_parse(&d, src, strlen(src)) == PRIME_OK);
    unsigned quotes = 0, paras = 0;
    for (uint32_t i = 0; i < d.nnode; i++) {
        quotes += d.nodes[i].kind == PRIME_MD_QUOTE;
        paras += d.nodes[i].kind == PRIME_MD_PARA;
    }
    CHECK(quotes == PRIME_MD_MAX_DEPTH && paras == 1);
    prime_md_free(&d);

    /* Deep lists: the items still show their text. */
    n = 0;
    for (int i = 0; i < 30; i++) {
        memset(src + n, ' ', (size_t)i * 2);
        n += (size_t)i * 2;
        memcpy(src + n, "- x\n", 4);
        n += 4;
        if (n > sizeof(src) - 70)
            break;
    }
    src[n] = '\0';
    CHECK(prime_md_parse(&d, src, n) == PRIME_OK);
    paras = 0;
    for (uint32_t i = 0; i < d.nnode; i++)
        paras += d.nodes[i].kind == PRIME_MD_PARA;
    CHECK(paras > 0);
    prime_md_free(&d);
}

static void test_compare(void)
{
    prime_md_doc_t a, b;
    const char *s1 = "# A\n\npara one\n\n- x\n";
    const char *s2 = "# A\n\npara two\n\n- x\n";
    CHECK(prime_md_parse(&a, s1, strlen(s1)) == PRIME_OK);
    CHECK(prime_md_parse(&b, s2, strlen(s2)) == PRIME_OK);
    CHECK(prime_md_block_count(&a) == 3 && prime_md_block_count(&b) == 3);
    uint32_t a0 = a.nodes[0].first_child, b0 = b.nodes[0].first_child;
    uint32_t a1 = a.nodes[a0].next, b1 = b.nodes[b0].next;
    uint32_t a2 = a.nodes[a1].next, b2 = b.nodes[b1].next;
    CHECK(prime_md_equal(&a, a0, &b, b0));
    CHECK(!prime_md_equal(&a, a1, &b, b1));
    CHECK(prime_md_equal(&a, a2, &b, b2));
    CHECK(!prime_md_equal(&a, a0, &b, b1));
    /* Source offsets include Markdown markers. */
    CHECK(a.nodes[a0].src == 0 && a.nodes[a1].src == 5 && a.nodes[a2].src == 15);
    prime_md_free(&a);
    prime_md_free(&b);

    /* Same text, different structure. */
    CHECK(prime_md_parse(&a, "- a\n- b\n", 8) == PRIME_OK);
    CHECK(prime_md_parse(&b, "- a\n\n- b\n", 9) == PRIME_OK);
    CHECK(!prime_md_equal(&a, a.nodes[0].first_child, &b, b.nodes[0].first_child));
    prime_md_free(&a);
    prime_md_free(&b);
}

static void test_block_sources(void)
{
    static const char src[] = "Intro\r\n\r\n  # Title\r\n\r\n---\r\n\r\n"
                              "```\r\n```\r\n\r\n>\r\n\r\nBody";
    static const char *const starts[] = { "Intro", "  #", "---", "```", ">", "Body" };
    prime_md_doc_t d;
    CHECK(prime_md_parse(&d, src, sizeof(src) - 1) == PRIME_OK);
    CHECK(prime_md_block_count(&d) == sizeof(starts) / sizeof(starts[0]));
    uint32_t i = d.nodes[0].first_child;
    for (size_t j = 0; j < sizeof(starts) / sizeof(starts[0]) && i != PRIME_MD_NONE; j++) {
        CHECK(d.nodes[i].src == (size_t)(strstr(src, starts[j]) - src));
        i = d.nodes[i].next;
    }
    prime_md_free(&d);

    static const char after_def[] = "[ref]: /path\n---\n  Body";
    CHECK(prime_md_parse(&d, after_def, sizeof(after_def) - 1) == PRIME_OK);
    CHECK(prime_md_block_count(&d) == 2);
    i = d.nodes[0].first_child;
    CHECK(d.nodes[i].kind == PRIME_MD_HR && d.nodes[i].src == 13);
    i = d.nodes[i].next;
    CHECK(d.nodes[i].kind == PRIME_MD_PARA && d.nodes[i].src == 17);
    prime_md_free(&d);
}

/* Random Markdown-ish input: no crash, and every index stays in range. */
static void test_random(void)
{
    static const char *const atoms[] = {
        "#", "*", "_", "`", "```", "-", "+", ">", "|", "[", "]", "(", ")", "!", "~~", "\n",
        "\n\n", " ", "  ", "\t", "1.", "x", "abc", "中", "&amp;", "&#", ";", "\\", "<", "[^1]",
        "[^1]: ", "[!NOTE]", "|-|", ":-:", "[x] ", "    ",
    };
    char src[512];
    unsigned seed = 12345;
    int bad = 0;

    for (int iter = 0; iter < 3000; iter++) {
        size_t n = 0;
        seed = seed * 1103515245u + 12345u;
        unsigned count = (seed >> 16) % 80;
        for (unsigned k = 0; k < count; k++) {
            seed = seed * 1103515245u + 12345u;
            const char *a = atoms[(seed >> 16) % (sizeof(atoms) / sizeof(atoms[0]))];
            size_t l = strlen(a);
            if (n + l >= sizeof(src))
                break;
            memcpy(src + n, a, l);
            n += l;
        }
        prime_md_doc_t d;
        if (prime_md_parse(&d, src, n) != PRIME_OK) {
            bad++;
            continue;
        }
        for (uint32_t i = 0; i < d.nnode; i++) {
            const prime_md_node_t *x = &d.nodes[i];
            if ((x->first_child != PRIME_MD_NONE && x->first_child >= d.nnode) ||
                (x->next != PRIME_MD_NONE && x->next >= d.nnode) || x->run + x->nrun > d.nrun ||
                x->info + x->info_len > d.text_len || x->kind >= PRIME_MD_KIND_COUNT ||
                (x->src != PRIME_MD_NONE && x->src >= n))
                bad++;
            for (uint32_t r = 0; r < x->nrun; r++) {
                const prime_md_run_t *run = &d.runs[x->run + r];
                if (run->text + run->len > d.text_len || run->len == 0)
                    bad++;
            }
        }
        CHECK(prime_md_equal(&d, 0, &d, 0));
        prime_md_dump(&d, g_dump, sizeof(g_dump));
        prime_md_free(&d);
    }
    CHECK(bad == 0);
}

static void test_wide(void)
{
    CHECK(prime_md_is_wide(0x4e2d) && prime_md_is_wide(0x3042) && prime_md_is_wide(0xac00));
    CHECK(prime_md_is_wide(0xff01) && prime_md_is_wide(0x3001) && prime_md_is_wide(0x20000));
    CHECK(!prime_md_is_wide('a') && !prime_md_is_wide(0xe9) && !prime_md_is_wide(0xff61));
    CHECK(!prime_md_is_wide(0) && !prime_md_is_wide(0x2022));
}

void test_markdown(void)
{
    test_inline();
    test_blocks();
    test_depth();
    test_compare();
    test_block_sources();
    test_random();
    test_wide();

    /* The dump truncates but reports the full length. */
    prime_md_doc_t d;
    char small[8];
    CHECK(prime_md_parse(&d, "# Long heading", 14) == PRIME_OK);
    CHECK(prime_md_dump(&d, small, sizeof(small)) == strlen("H1 Long heading\n"));
    CHECK_STR(small, "H1 Long");
    prime_md_free(&d);
}
