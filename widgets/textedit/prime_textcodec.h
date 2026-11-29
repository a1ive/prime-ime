/* SPDX-License-Identifier: MPL-2.0 */
/*
 * File encodings for the editor: UTF-8 (with or without BOM) and UTF-16
 * LE / BE with BOM, LF or CRLF line ends. The editor works on UTF-8 with
 * LF; files are converted when loaded and converted back when saved, so a
 * file keeps its encoding and line ends. No LVGL dependency.
 */
#ifndef PRIME_TEXTCODEC_H
#define PRIME_TEXTCODEC_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum prime_text_encoding {
    PRIME_ENC_UTF8 = 0,
    PRIME_ENC_UTF8_BOM,
    PRIME_ENC_UTF16LE,
    PRIME_ENC_UTF16BE,
} prime_text_encoding_t;

typedef struct prime_text_format {
    prime_text_encoding_t encoding;
    bool crlf;
} prime_text_format_t;

/* "UTF-8", "UTF-8 BOM", "UTF-16LE", "UTF-16BE". */
const char *prime_text_encoding_name(prime_text_encoding_t enc);

/*
 * Decode file bytes into malloc()ed UTF-8 text with LF line ends
 * (NUL-terminated, length in *out_len). The format detected is stored in
 * *fmt. CRLF mode is chosen by the first line end; lone CRs are kept.
 * Returns NULL only when out of memory.
 */
char *prime_text_decode(const void *data, size_t size, prime_text_format_t *fmt,
                        size_t *out_len);

/* Encode UTF-8 / LF text into malloc()ed file bytes in format fmt. */
void *prime_text_encode(const char *text, size_t len, const prime_text_format_t *fmt,
                        size_t *out_size);

#ifdef __cplusplus
}
#endif

#endif
