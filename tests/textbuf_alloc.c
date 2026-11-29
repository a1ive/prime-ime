/* SPDX-License-Identifier: MPL-2.0 */
/* Compile the ordinary editor buffer with deterministic allocation failure. */
#include <stdlib.h>

static int reallocs_before_failure = -1;

void test_textbuf_fail_after(int n)
{
    reallocs_before_failure = n;
}

static void *test_realloc(void *p, size_t size)
{
    if (reallocs_before_failure == 0) {
        reallocs_before_failure = -1;
        return NULL;
    }
    if (reallocs_before_failure > 0)
        reallocs_before_failure--;
    return realloc(p, size);
}

#define realloc test_realloc
#include "../widgets/textedit/prime_textbuf.c"
