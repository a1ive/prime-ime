/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Internal interfaces of the IME core: engine classes (table, later
 * phonetic / composition), method and context layout, and the helpers
 * engines use to publish preedit, candidates and commits.
 */
#ifndef PRIME_INTERNAL_H
#define PRIME_INTERNAL_H

#include "prime_dict.h"
#include "prime_ime.h"
#include "prime_ini.h"

#define PRIME_ID_MAX 32
#define PRIME_NAME_MAX 64
#define PRIME_MAX_CANDIDATES 1024
#define PRIME_PAGE_SIZE_MAX 9
#define PRIME_PUNCT_OUT_MAX 16

/* Engine-internal result flag: the call could not finish for lack of
 * memory and left the context as it was. The context API turns it into
 * PRIME_E_NOMEM (plan.md §6). */
#define PRIME_RESULT_NOMEM 0x8000u

typedef struct prime_method prime_method_t;

prime_status_t prime_dict_open_profiled(prime_dict_t *d, const void *data, size_t size,
                                        unsigned flags, prime_method_profile_t *profile);

/* Growable byte buffer allocated through the host. */
typedef struct prime_buf {
    char *data;
    size_t len, cap;
} prime_buf_t;

/* ----------------------------------------------------- punctuation */

/*
 * [punct] section of a method file: an ASCII character -> its output, or
 * two outputs used alternately (paired quotes). Keys that cannot be written
 * as INI keys use "U+XX" notation.
 *
 *   [punct]
 *   , = ，
 *   " = “ ”
 *   U+3B = ；
 */
typedef struct prime_punct_item {
    uint8_t key;
    uint8_t count;                    /* 1 or 2 outputs */
    uint8_t len[2];
    char out[2][PRIME_PUNCT_OUT_MAX];
} prime_punct_item_t;

typedef struct prime_punct {
    prime_punct_item_t items[32];
    uint32_t count;
    char ascii[94];                   /* [ascii_punct] overrides for 0x21..0x7e */
    char digit_separators[8];         /* passed through after a digit */
} prime_punct_t;

/* [preedit] section: how input keys are shown (Cangjie radicals, Zhuyin).
 * Printable ASCII keys only; a zero length shows the key as typed. */
#define PRIME_DISPLAY_MAX 12
typedef struct prime_display {
    uint8_t len[95];
    char text[95][PRIME_DISPLAY_MAX];
} prime_display_t;

bool prime_display_parse(prime_display_t *d, prime_span_t key, prime_span_t value);
/* An INI key naming one printable ASCII key (0x21..0x7e): the character
 * itself or U+XX (for ; # [ = which cannot start an INI line). */
bool prime_ascii_key(prime_span_t key, uint32_t *out);
/* Write the display form of input s[0..n) to out; returns the bytes written.
 * Stops before a key whose text would not fit. */
size_t prime_display_map(const prime_display_t *d, const char *s, size_t n, char *out,
                         size_t size);

/* --------------------------------------------------- user dictionary */

#define PRIME_USER_MAX_ENTRIES 4096 /* per method; the least recently used go */
#define PRIME_USER_MAX_KEY 255      /* bytes */
#define PRIME_USER_MAX_TEXT 255     /* bytes */
#define PRIME_USER_MAX_HITS 16      /* learned texts listed per lookup */

typedef struct prime_user_entry {
    uint32_t tick;     /* user clock at the last use */
    uint32_t uses;
    uint8_t key_len, text_len;
    char data[];       /* key, then text (no NUL) */
} prime_user_entry_t;

enum { PRIME_USER_UNLOADED = 0, PRIME_USER_READY, PRIME_USER_BLOCKED };

typedef struct prime_user_dict {
    prime_user_entry_t **v;
    uint32_t count, cap;
    uint32_t clock;
    uint8_t state;     /* BLOCKED: the file could not be read; never overwrite it */
    bool dirty;
    bool recovered;    /* loaded from the temporary copy */
} prime_user_dict_t;

/* A learned text (pointers valid until the user dictionary changes). */
typedef struct prime_user_hit {
    const char *text;
    uint32_t text_len;
    uint32_t key_len;
    uint32_t tick;
} prime_user_hit_t;

/* Parse / serialize the user/<id>.dict format (see core/userdict.c). The
 * parser trusts nothing: any inconsistency rejects the whole file. */
prime_status_t prime_user_parse(prime_engine_t *e, prime_user_dict_t *u, const void *data,
                                size_t size);
prime_status_t prime_user_serialize(prime_engine_t *e, const prime_user_dict_t *u, void **data,
                                    size_t *size);
/* Record that text was chosen for key. Returns false when out of memory. */
bool prime_user_learn(prime_engine_t *e, prime_user_dict_t *u, const char *key, size_t key_len,
                      const char *text, size_t text_len);
void prime_user_free(prime_engine_t *e, prime_user_dict_t *u);
/* Read user/<id>.dict once the method is open and learning is on. */
void prime_user_load(prime_method_t *m);
/* Apply the context's learning records (the call succeeded). */
void prime_ctx_learn_apply(prime_context_t *c);

/* ----------------------------------------------------- engine class */

typedef struct prime_engine_class {
    const char *name; /* [method] engine = <name>; also its option section */
    bool needs_dict;
    /* Allocate m->data with defaults. */
    prime_status_t (*method_init)(prime_method_t *m);
    /* One key of the [<name>] section. Return false if unknown/invalid. */
    bool (*method_option)(prime_method_t *m, prime_span_t key, prime_span_t value);
    /* Optional validation and indexing after all method options were read. */
    prime_status_t (*method_configure)(prime_method_t *m, prime_span_t ini);
    void (*method_fini)(prime_method_t *m);
    /* Discard the composition and engine state of a context. */
    void (*reset)(prime_context_t *c);
    /* Free c->estate (the context is destroyed or switches method). May be NULL. */
    void (*context_fini)(prime_context_t *c);
    /* ch: the character the key types (0 if none). Returns PRIME_RESULT_*. */
    uint32_t (*process_key)(prime_context_t *c, const prime_key_event_t *ev, uint32_t ch);
    uint32_t (*select)(prime_context_t *c, uint32_t index);
    uint32_t (*commit)(prime_context_t *c);
    uint32_t (*resize_segment)(prime_context_t *c, int delta); /* may be NULL */
} prime_engine_class_t;

extern const prime_engine_class_t prime_table_engine_class;
extern const prime_engine_class_t prime_phonetic_engine_class;
extern const prime_engine_class_t prime_mixed_engine_class;
extern const prime_engine_class_t prime_japanese_engine_class;
extern const prime_engine_class_t prime_hangul_engine_class;

/* Read-only file views shared by the methods of a single engine. */
typedef struct prime_dict_file {
    char path[PRIME_NAME_MAX];
    void *data;
    prime_dict_t dict;
    uint32_t refs;
    bool verified;
} prime_dict_file_t;

bool prime_table_extended_cjk(uint32_t ch);
void prime_table_query(prime_context_t *c, const prime_dict_t *d, const char *input,
                       uint32_t len, bool extended, uint32_t limit);
void prime_table_hint(prime_context_t *c, const prime_dict_t *d, uint32_t index,
                      uint32_t node, uint32_t len);

struct prime_method {
    prime_engine_t *engine;
    const prime_engine_class_t *cls;
    char id[PRIME_ID_MAX];
    char name[PRIME_NAME_MAX];
    char language[16];
    char indicator[16];
    char dict_path[PRIME_NAME_MAX], table_path[PRIME_NAME_MAX];
    uint32_t page_size;
    prime_dict_t dict;
    bool has_dict;
    prime_dict_file_t *dict_file, *table_file;
    prime_punct_t punct;
    prime_display_t display;
    void *data;      /* engine-specific options */
    /* Methods from files open on first use: until then only [method] is
     * parsed and the INI text is kept for the engine options. */
    char *ini;
    size_t ini_len;
    bool ready;            /* dictionary open, engine initialized */
    prime_status_t error;  /* set once opening failed; never retried */
    prime_user_dict_t user;
    /* Shared-file hosts replay only local changes, never a stale snapshot. */
    prime_buf_t changes;
    void *image;
    size_t writing;
    bool clear_pending, had_file;
};

struct prime_engine {
    prime_host_t host;
    prime_method_t **methods;
    uint32_t method_count, method_cap;
    uint32_t context_count;
    bool default_enabled;
    bool default_ascii_punct;
    bool verify_checksum;
    bool learning;
    bool shared_user;
    uint32_t save_interval_ms;
    bool dirty_seen;         /* save throttle: changes noticed at dirty_since */
    uint32_t dirty_since;
    bool save_error_logged;
};

/* Learning recorded by an engine during a call, applied when it succeeds. */
#define PRIME_LEARN_MAX 16
#define PRIME_LEARN_BUF 2048

typedef struct prime_cand {
    const char *text;
    uint32_t text_len;
    uint32_t comment;     /* offset into prime_context.comments */
    uint32_t comment_len;
    uint32_t cost;
    uint32_t node;        /* dictionary node (completions), PRIME_DICT_NODE_NONE */
} prime_cand_t;

/* Hangul engine: the syllable after each jamo typed into it (Backspace
 * pops one): initial, medial, final as compatibility jamo - U+3130, 0 =
 * none. Meaningful only while the preedit is not empty. */
typedef struct prime_hangul_state {
    uint8_t steps[8][3];
    uint32_t depth;
} prime_hangul_state_t;

struct prime_context {
    prime_engine_t *engine;
    prime_method_t *method;
    uint32_t method_index;
    bool enabled;
    bool ascii_punct;
    bool private_input;

    prime_buf_t preedit;
    prime_buf_t commit;      /* committed text not yet taken (accumulates) */
    size_t commit_mark;      /* commit.len when the current call began */
    bool oom;                /* a prime_ctx_* helper failed to allocate in this call */
    prime_buf_t comments;
    prime_cand_t *cands;
    uint32_t cand_count, cand_cap;
    uint32_t highlight;
    const prime_candidate_page_t *host_page; /* borrowed for one key */
    prime_segment_t seg[PRIME_MAX_SEGMENTS];
    uint32_t seg_count;
    uint32_t cursor;

    uint32_t last_char;      /* last character typed or committed */
    uint32_t punct_alt[4];   /* alternation state of paired punctuation */

    /* Engine working memory allocated by the method's class (context_fini). */
    void *estate;

    /* prime_ctx_learn() records of the current call. */
    struct {
        uint16_t offset;
        uint8_t key_len, text_len;
    } learn[PRIME_LEARN_MAX];
    uint32_t nlearn;
    uint32_t learn_used;
    char learn_buf[PRIME_LEARN_BUF];

    /* Small engine state, sized for the largest engine. */
    union {
        struct {
            char input[PRIME_DICT_MAX_KEY_LEN * 4 + 1];
            uint32_t input_len;  /* bytes */
            uint32_t input_syms; /* code points */
        } table;
        prime_hangul_state_t hangul;
    } u;
};

/* ---------------------------------------------------------- helpers */

bool prime_dict_index_sizes_valid(uint32_t keys, uint32_t alphabet_count,
                                  const prime_dict_section_t *trie,
                                  const prime_dict_section_t *link,
                                  const prime_dict_section_t *kidx);

void *prime_alloc(prime_engine_t *e, size_t size);
void prime_free(prime_engine_t *e, void *p);
void prime_log(prime_engine_t *e, const char *a, const char *b, const char *c);

bool prime_buf_reserve(prime_engine_t *e, prime_buf_t *b, size_t capacity);
bool prime_buf_set(prime_engine_t *e, prime_buf_t *b, const char *s, size_t n);
bool prime_buf_append(prime_engine_t *e, prime_buf_t *b, const char *s, size_t n);
void prime_buf_free(prime_engine_t *e, prime_buf_t *b);

/* Copy a span into a fixed buffer (truncated, NUL-terminated). */
void prime_span_copy(prime_span_t s, char *dst, size_t size);
/* "true"/"yes"/"on"/"1" and "false"/"no"/"off"/"0". */
bool prime_span_bool(prime_span_t s, bool *out);
/* Decimal unsigned integer. */
bool prime_span_uint(prime_span_t s, uint32_t *out);

/* Engine-side context helpers. */
bool prime_ctx_commit_append(prime_context_t *c, const char *s, size_t n);
bool prime_ctx_set_preedit(prime_context_t *c, const char *s, size_t n);
void prime_ctx_clear_candidates(prime_context_t *c);
/* Append a candidate; comment may be NULL. Returns false when full. */
bool prime_ctx_add_candidate(prime_context_t *c, const char *text, uint32_t text_len,
                             uint32_t cost, uint32_t node);
uint32_t prime_text_hash(const char *t, size_t n);
/* seen has 2 * PRIME_MAX_CANDIDATES zero-initialized entries. */
bool prime_ctx_add_unique(prime_context_t *c, uint32_t *seen, bool compare_end,
                          const char *text, uint32_t len, uint32_t cost, uint32_t end);
bool prime_ctx_set_comment(prime_context_t *c, uint32_t index, const char *s, size_t n);
/*
 * Learning (engine side). prime_ctx_learn records that the user chose
 * text1 + text2 for key; it is added to the method's user dictionary when
 * the call succeeds (nothing is learned from a call that fails). Does
 * nothing when learning is off; oversized records are dropped.
 */
void prime_ctx_learn(prime_context_t *c, const char *key, size_t key_len, const char *text1,
                     size_t len1, const char *text2, size_t len2);
bool prime_ctx_learning(const prime_context_t *c);
/* Learned texts of key, most recent first. */
uint32_t prime_ctx_user_lookup(const prime_context_t *c, const char *key, size_t key_len,
                               prime_user_hit_t *out, uint32_t max);
/* Learned entries whose key is a prefix of s[0..n), most recent first. */
uint32_t prime_ctx_user_prefixes(const prime_context_t *c, const char *s, size_t n,
                                 prime_user_hit_t *out, uint32_t max);

/* Move the highlight; clamps to the candidate list. */
void prime_ctx_set_highlight(prime_context_t *c, int64_t index);
/* Highlight the first candidate of the previous / next page. */
void prime_ctx_page(prime_context_t *c, int dir);
uint32_t prime_ctx_page_target(const prime_context_t *c, int dir);
uint32_t prime_ctx_page_digit(const prime_context_t *c, uint32_t digit);
/* Clear preedit, segments and candidates. */
void prime_ctx_clear(prime_context_t *c);

/*
 * Punctuation for character ch (advancing paired alternation), honoring
 * digit separators. Returns false if ch is not mapped.
 */
bool prime_ctx_punct(prime_context_t *c, uint32_t ch, const char **out, size_t *len);

/* Parse one [punct] entry. */
bool prime_punct_parse(prime_punct_t *p, prime_span_t key, prime_span_t value);

/* The character a key event types, 0 if none (Ctrl/Alt/Super chords). */
uint32_t prime_key_event_char(const prime_key_event_t *ev);

#endif
