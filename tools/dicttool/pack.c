/* SPDX-License-Identifier: MPL-2.0 */
/* Native build tool. Emit a single sized, checksummed frame. */
#include <stdio.h>
#include <stdlib.h>
#include <zstd.h>

int main(int argc, char **argv)
{
    if (argc != 3)
        return 1;
    FILE *in = fopen(argv[1], "rb");
    long n;
    if (!in || fseek(in, 0, SEEK_END) || (n = ftell(in)) <= 0 || n > (1L << 28) ||
        fseek(in, 0, SEEK_SET)) {
        fprintf(stderr, "Cannot size asset %s\n", argv[1]);
        return 1;
    }
    size_t size = (size_t)n, cap = ZSTD_compressBound(size);
    void *src = malloc(size), *dst = malloc(cap);
    ZSTD_CCtx *ctx = ZSTD_createCCtx();
    if (!src || !dst || !ctx || fread(src, 1, size, in) != size ||
        ZSTD_isError(ZSTD_CCtx_setParameter(ctx, ZSTD_c_compressionLevel, 9)) ||
        ZSTD_isError(ZSTD_CCtx_setParameter(ctx, ZSTD_c_windowLog, 22)) ||
        ZSTD_isError(ZSTD_CCtx_setParameter(ctx, ZSTD_c_checksumFlag, 1)))
        return 1;
    fclose(in);
    size_t len = ZSTD_compress2(ctx, dst, cap, src, size);
    if (ZSTD_isError(len)) {
        fprintf(stderr, "%s: %s\n", argv[1], ZSTD_getErrorName(len));
        return 1;
    }
    FILE *out = fopen(argv[2], "wb");
    if (!out)
        return 1;
    size_t written = fwrite(dst, 1, len, out);
    if (fclose(out) || written != len) {
        remove(argv[2]);
        return 1;
    }
    printf("%s: %zu -> %zu bytes\n", argv[1], size, len);
    ZSTD_freeCCtx(ctx);
    free(dst);
    free(src);
    return 0;
}
