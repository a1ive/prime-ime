/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * PRIME IME API: engine (shared, read-only data) and contexts (one per
 * input session). This is the in-process form of the operations the EFI
 * protocol exposes (plan.md §6): EnumMethods, CreateContext, SetMethod,
 * ProcessKey, GetState, GetPreedit, GetSegments, GetCandidates,
 * SelectCandidate, ResizeSegment, Commit, Reset.
 *
 * The engine owns the loaded input methods and their dictionaries. It does
 * no I/O itself: files are read through the host callbacks. Contexts hold
 * all mutable input state; an engine can serve many contexts.
 *
 * Strings are UTF-8 with explicit lengths. Pointers returned by the getters
 * stay valid until the next call that changes the context.
 */
#ifndef PRIME_IME_H
#define PRIME_IME_H

#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------- host */

typedef struct prime_host {
    void *user;
    /* Required. alloc returns memory aligned for any object, or NULL. */
    void *(*alloc)(void *user, size_t size);
    void (*free)(void *user, void *ptr);
    /*
     * Read a whole file below the data root (EFI\PRIME\), '/' separated.
     * The buffer must be 4-byte aligned. Required for loading methods by
     * name; free_file releases the buffer.
     */
    prime_status_t (*read_file)(void *user, const char *path, void **data, size_t *size);
    void (*free_file)(void *user, void *data);
    /* Optional diagnostics (one message per call, no newline). */
    void (*log)(void *user, const char *message);
} prime_host_t;

/* ----------------------------------------------------------- engine */

typedef struct prime_engine prime_engine_t;
typedef struct prime_context prime_context_t;

#define PRIME_METHOD_NONE 0xffffffffu

typedef struct prime_method_info {
    const char *id;        /* "wubi86" (file name methods/<id>.ini) */
    const char *name;      /* "五笔86" */
    const char *language;  /* "zh_CN" */
    const char *engine;    /* "table" */
    const char *indicator; /* short status-bar label, "五" */
} prime_method_info_t;

/* The host structure is copied. */
prime_status_t prime_engine_create(const prime_host_t *host, prime_engine_t **out);

/* Fails with PRIME_E_BUSY while contexts exist. */
prime_status_t prime_engine_destroy(prime_engine_t *engine);

/*
 * Apply the [ime] section of prime.ini and load the methods it lists:
 *
 *   [ime]
 *   methods = wubi86, cangjie5     ; methods/<id>.ini, in method_next order
 *   enabled = false                ; initial IME state of new contexts
 *   verify_checksum = true         ; CRC-check dictionaries when loading
 *
 * Methods whose INI cannot be read are reported through host.log and
 * skipped; the first error is returned. Dictionaries open on first use
 * (prime_engine_load_method).
 */
prime_status_t prime_engine_load_config(prime_engine_t *engine, const char *ini, size_t len);

/*
 * Register methods/<id>.ini. Only its [method] section is read now; the
 * dictionary is read and the engine options are applied when a context
 * first selects the method (or prime_engine_open_method is called).
 */
prime_status_t prime_engine_load_method(prime_engine_t *engine, const char *id);

/*
 * Open a method's dictionary now. Returns PRIME_OK once open; a method that
 * failed for a reason other than PRIME_E_NOMEM keeps returning that error
 * and cannot be selected. Contexts call this when they switch methods.
 */
prime_status_t prime_engine_open_method(prime_engine_t *engine, uint32_t index);

/*
 * Add a method from INI text already in memory. If dict is not NULL it is
 * used instead of the [method] dictionary file; it must stay valid until
 * the engine is destroyed.
 */
prime_status_t prime_engine_add_method(prime_engine_t *engine, const char *ini, size_t len,
                                       const void *dict, size_t dict_size);

uint32_t prime_engine_method_count(const prime_engine_t *engine);
prime_status_t prime_engine_method_info(const prime_engine_t *engine, uint32_t index,
                                        prime_method_info_t *info);
/* Index of a method id, or PRIME_METHOD_NONE. */
uint32_t prime_engine_find_method(const prime_engine_t *engine, const char *id);

/* ---------------------------------------------------------- context */

/* prime_context_process_key() & co. return a mask of: */
#define PRIME_RESULT_CONSUMED 0x0001u /* the application must not handle the key */
#define PRIME_RESULT_COMMIT   0x0002u /* text to insert: prime_context_commit_text() */
#define PRIME_RESULT_UPDATE   0x0004u /* preedit, segments or candidates changed */
#define PRIME_RESULT_STATE    0x0008u /* IME on/off or input method changed */
#define PRIME_RESULT_NOMEM    0x0010u /* operation could not finish; retry the key */

typedef enum prime_segment_status {
    PRIME_SEGMENT_INPUT = 0, /* raw input (code, kana) */
    PRIME_SEGMENT_CONVERTED, /* converted, not focused */
    PRIME_SEGMENT_FOCUSED,   /* the segment the candidates belong to */
} prime_segment_status_t;

#define PRIME_MAX_SEGMENTS 128
typedef struct prime_segment {
    uint32_t start;  /* byte offset in the preedit */
    uint32_t length; /* bytes */
    uint32_t status; /* prime_segment_status_t */
} prime_segment_t;

typedef struct prime_reading_range {
    uint32_t begin, end; /* half-open code point offsets in the reading */
} prime_reading_range_t;

typedef struct prime_candidate {
    const char *text;
    size_t text_len;
    const char *comment; /* hint shown next to the candidate (rest of the code) */
    size_t comment_len;
} prime_candidate_t;

typedef struct prime_state {
    bool enabled;             /* IME on */
    bool composing;           /* preedit not empty */
    uint32_t method;          /* current method index or PRIME_METHOD_NONE */
    uint32_t candidate_count;
    uint32_t page_size;
    uint32_t page_start;      /* index of the first candidate on this page */
    uint32_t highlight;       /* index of the highlighted candidate */
    uint32_t segment_count;
    uint32_t focus_segment;
    uint32_t cursor;          /* caret, byte offset in the preedit */
} prime_state_t;

prime_status_t prime_context_create(prime_engine_t *engine, prime_context_t **out);
void prime_context_destroy(prime_context_t *ctx);

/* Switch method (discarding any composition). */
prime_status_t prime_context_set_method(prime_context_t *ctx, uint32_t index);
/* Turn the IME on or off. Turning it off commits the raw input. */
uint32_t prime_context_set_enabled(prime_context_t *ctx, bool enabled);

/*
 * Handle a key whose action was set by prime_keymap_apply(). Keys that are
 * not consumed must be handled by the application as usual (after
 * inserting any commit text).
 */
uint32_t prime_context_process_key(prime_context_t *ctx, const prime_key_event_t *ev);

void prime_context_get_state(const prime_context_t *ctx, prime_state_t *state);

/* Text committed by the last call (empty if none). */
const char *prime_context_commit_text(const prime_context_t *ctx, size_t *len);

/* Text being composed (empty when not composing). */
const char *prime_context_preedit(const prime_context_t *ctx, size_t *len);

/* Copy up to max segments; returns the segment count. */
uint32_t prime_context_get_segments(const prime_context_t *ctx, prime_segment_t *out,
                                    uint32_t max);

/* Japanese segments' source reading ranges; zero when unavailable. */
uint32_t prime_context_get_reading_ranges(const prime_context_t *ctx, prime_reading_range_t *out,
                                          uint32_t max);

/* Copy candidates [first, first + max); returns the number copied. */
uint32_t prime_context_get_candidates(const prime_context_t *ctx, uint32_t first,
                                      prime_candidate_t *out, uint32_t max);

/* Select candidate index (absolute). Japanese keeps the selection in preedit until commit. */
uint32_t prime_context_select_candidate(prime_context_t *ctx, uint32_t index);

/* Move the highlight to candidate index (absolute). */
uint32_t prime_context_highlight_candidate(prime_context_t *ctx, uint32_t index);

/* Grow (+) or shrink (-) the focused segment. */
uint32_t prime_context_resize_segment(prime_context_t *ctx, int delta);

/* Commit the composition as shown (what the commit action does). */
uint32_t prime_context_commit(prime_context_t *ctx);

/* Discard the composition. */
uint32_t prime_context_reset(prime_context_t *ctx);

#ifdef __cplusplus
}
#endif

#endif
