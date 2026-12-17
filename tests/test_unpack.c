/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_unpack.h"
#include "test.h"

#include <stdlib.h>
#include <zstd.h>

typedef struct source {
    const uint8_t *data;
    size_t left;
    unsigned calls, fail;
} source_t;

static prime_status_t read_chunk(void *user, void *buf, size_t len)
{
    source_t *s = user;
    if (++s->calls == s->fail || len > s->left)
        return PRIME_E_IO;
    memcpy(buf, s->data, len);
    s->left -= len;
    s->data += len;
    return PRIME_OK;
}

static void reject(const void *frame, size_t len, unsigned fail)
{
    source_t src = { frame, len, 0, fail };
    void *out = &src;
    size_t n = 42;
    CHECK(prime_unpack(read_chunk, &src, len, &out, &n) == (fail ? PRIME_E_IO : PRIME_E_FORMAT));
    CHECK(!out && !n);
}

void test_unpack(void)
{
    /* Incompressible input crosses two input-buffer boundaries. */
    size_t n = 600001, cap = ZSTD_compressBound(n);
    uint8_t *original = malloc(n), *frame = malloc(2 * cap);
    ZSTD_CCtx *ctx = ZSTD_createCCtx();
    CHECK(original && frame && ctx);
    if (!original || !frame || !ctx)
        goto done;
    uint32_t x = 42;
    for (size_t i = 0; i < n; i++) {
        x = 1664525u * x + 1013904223u;
        original[i] = (uint8_t)(x >> 24);
    }
    CHECK(!ZSTD_isError(ZSTD_CCtx_setParameter(ctx, ZSTD_c_checksumFlag, 1)));
    size_t len = ZSTD_compress2(ctx, frame, cap, original, n);
    CHECK(!ZSTD_isError(len) && len > 524288);
    if (ZSTD_isError(len))
        goto done;
    source_t src = { frame, len };
    void *out;
    size_t size;
    CHECK(prime_unpack(read_chunk, &src, len, &out, &size) == PRIME_OK);
    CHECK(src.calls == 3 && !src.left && out && size == n && !memcmp(original, out, n) &&
          !((uint8_t *)out)[n] && !((uintptr_t)out & 3));
    free(out);
    reject(frame, 0, 0);
    reject(frame, 5, 0);
    reject(frame, len - 1, 0);
    reject(frame, len, 1);
    reject(frame, len, 2);
    memcpy(frame + len, frame, len);
    reject(frame, len + 1, 0);
    reject(frame, 2 * len, 0);
    frame[len - 1] ^= 1;
    reject(frame, len, 0);
    frame[0] ^= 1;
    reject(frame, len, 0);

    CHECK(!ZSTD_isError(ZSTD_CCtx_setParameter(ctx, ZSTD_c_contentSizeFlag, 0)));
    len = ZSTD_compress2(ctx, frame, cap, original, n);
    CHECK(!ZSTD_isError(len));
    if (!ZSTD_isError(len))
        reject(frame, len, 0);

    /* A small, highly compressible frame fits entirely in the first read. */
    memset(original, 0, n);
    len = ZSTD_compress(frame, cap, original, n, 9);
    CHECK(!ZSTD_isError(len) && len < 1024);
    if (ZSTD_isError(len))
        goto done;
    src = (source_t){ frame, len };
    CHECK(prime_unpack(read_chunk, &src, len, &out, &size) == PRIME_OK);
    CHECK(src.calls == 1 && size == n && out && !memcmp(original, out, n));
    free(out);
    frame[5] ^= 1; /* single-segment frame content size */
    reject(frame, len, 0);

    /* 256 MiB + 1 declared output, or 8 MiB window with a valid raw block. */
    const uint8_t big[] = { 0x28, 0xb5, 0x2f, 0xfd, 0xa0, 1, 0, 0, 0x10 };
    const uint8_t win[] = { 0x28, 0xb5, 0x2f, 0xfd, 0x80, 0x68, 1, 0, 0, 0,
                            9, 0, 0, 42 };
    reject(big, sizeof(big), 0);
    reject(win, sizeof(win), 0);
done:
    ZSTD_freeCCtx(ctx);
    free(frame);
    free(original);
}
