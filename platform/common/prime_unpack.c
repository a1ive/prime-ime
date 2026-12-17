/* SPDX-License-Identifier: MPL-2.0 */
#include "prime_unpack.h"

#include <stdlib.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>
#include <zstd_errors.h>

#define INPUT_SIZE (256u << 10)
#define MAX_OUTPUT (256u << 20)
#define MAX_WINDOW (4u << 20)

prime_status_t prime_unpack(prime_unpack_read_t read, void *user, size_t packed,
                            void **data, size_t *size)
{
    *data = NULL;
    *size = 0;
    if (!packed || packed > ZSTD_COMPRESSBOUND(MAX_OUTPUT))
        return PRIME_E_FORMAT;

    size_t len = packed < INPUT_SIZE ? packed : INPUT_SIZE;
    void *input = malloc(len);
    if (!input)
        return PRIME_E_NOMEM;
    char *output = NULL;
    ZSTD_DCtx *ctx = NULL;
    prime_status_t st = read(user, input, len);
    if (st != PRIME_OK)
        goto done;

    ZSTD_frameHeader h;
    st = PRIME_E_FORMAT;
    if (ZSTD_getFrameHeader(&h, input, len) != 0 || h.frameType != ZSTD_frame || h.dictID ||
        !h.frameContentSize || h.frameContentSize > MAX_OUTPUT || h.windowSize > MAX_WINDOW)
        goto done;
    output = malloc((size_t)h.frameContentSize + 1);
    ctx = ZSTD_createDCtx();
    if (!ctx || !output) {
        st = PRIME_E_NOMEM;
        goto done;
    }

    /* Use the final buffer as history instead of allocating a window and
     * copying every decoded block out of it. Never move or resize it. */
    if (ZSTD_isError(ZSTD_DCtx_setParameter(ctx, ZSTD_d_stableOutBuffer, 1)))
        goto done;
    ZSTD_outBuffer out = { output, (size_t)h.frameContentSize, 0 };
    for (;;) {
        ZSTD_inBuffer in = { input, len, 0 };
        packed -= len;
        do {
            size_t before = in.pos;
            size_t result = ZSTD_decompressStream(ctx, &out, &in);
            if (ZSTD_isError(result)) {
                if (ZSTD_getErrorCode(result) == ZSTD_error_memory_allocation)
                    st = PRIME_E_NOMEM;
                goto done;
            }
            if (result == 0) {
                if (packed || in.pos != len || out.pos != out.size)
                    goto done; /* trailing bytes, extra frame or wrong size */
                output[out.size] = '\0';
                *data = output;
                *size = out.size;
                output = NULL;
                st = PRIME_OK;
                goto done;
            }
            if (in.pos == before)
                goto done;
        } while (in.pos < len);
        if (!packed)
            goto done; /* truncated */
        len = packed < INPUT_SIZE ? packed : INPUT_SIZE;
        st = read(user, input, len);
        if (st != PRIME_OK)
            goto done;
        st = PRIME_E_FORMAT;
    }
done:
    ZSTD_freeDCtx(ctx);
    free(output);
    free(input);
    return st;
}
