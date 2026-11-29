/* SPDX-License-Identifier: MPL-2.0 */
#ifndef PRIME_JAPANESE_H
#define PRIME_JAPANESE_H
#include "prime_internal.h"
#include "prime_utf8.h"

#define JP_MAX_READING PRIME_MAX_SEGMENTS
#define JP_MAX_RAW (JP_MAX_READING * 4)
#define JP_LOCAL_PATHS 32
#define JP_MAX_OPTIONS (JP_LOCAL_PATHS + 2)

typedef struct jp_rule {
    prime_span_t key, value;
    size_t carry;
} jp_rule_t;

typedef struct jp_method {
    uint16_t unknown_pos;
    size_t nroma, nhalf;
    jp_rule_t rules[];
} jp_method_t;

typedef struct jp_word {
    size_t offset, size; /* byte span in frame.text */
    uint16_t lid, rid;
} jp_word_t;

typedef struct jp_segment {
    unsigned begin, end; /* code point offsets in reading */
    jp_word_t word;
    bool chosen;         /* the user picked word over the default (learned at commit) */
} jp_segment_t;

typedef struct jp_frame {
    char raw[JP_MAX_RAW];
    unsigned raw_len;
    uint32_t reading[JP_MAX_READING];
    unsigned raw_end[JP_MAX_READING];
    unsigned length;
    jp_segment_t segments[JP_MAX_READING];
    unsigned count, focus;
    jp_word_t options[JP_MAX_OPTIONS];
    unsigned noptions, selected;
    bool options_kept;   /* options[0] is the focused segment's earlier choice */
    prime_buf_t text;
} jp_frame_t;

/* Keep the published frame alive until a whole editing operation succeeds. */
typedef struct jp_context {
    jp_frame_t frames[2];
    unsigned active;
} jp_context_t;

prime_status_t jp_method_init(prime_method_t *m);
bool jp_compose(prime_context_t *c, jp_frame_t *f, bool finish);
bool jp_script(prime_context_t *c, jp_frame_t *f, unsigned begin, unsigned end, unsigned action,
               jp_word_t *out);
bool jp_sentence(prime_context_t *c, jp_frame_t *f);
bool jp_resegment(prime_context_t *c, jp_frame_t *f, unsigned index, bool pair);
bool jp_options(prime_context_t *c, jp_frame_t *f);
/* Reading [begin, end) as UTF-8 into buf (size bytes); 0 if it does not fit. */
size_t jp_reading_utf8(const jp_frame_t *f, unsigned begin, unsigned end, char *buf, size_t size);
/* Convert segments the user did not pick as last learned. */
bool jp_apply_learned(prime_context_t *c, jp_frame_t *f);
#endif
