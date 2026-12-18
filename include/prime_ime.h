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
    /*
     * Optional: save a user dictionary ([ime] learning). Replace the file
     * at path (below the data root, creating its directory) so that a
     * failure or power loss leaves the old or the new file: write
     * path + PRIME_TEMP_SUFFIX, then rename it over path. The core reads
     * the temporary file when path is missing or damaged. Without it,
     * learning stays in memory.
     */
    prime_status_t (*write_file)(void *user, const char *path, const void *data, size_t size);
    /* Promote a validated path.tmp to path before the next save. If this
     * is absent or fails, the core leaves the recovery copy untouched. */
    prime_status_t (*restore_file)(void *user, const char *path);
} prime_host_t;

#define PRIME_TEMP_SUFFIX ".tmp"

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
 *   ascii_punct = false            ; start with the method punctuation map
 *   enabled = false                ; initial IME state of new contexts
 *   verify_checksum = true         ; CRC-check dictionaries when loading
 *   learning = false               ; user dictionaries (see below)
 *   save_interval = 30             ; seconds between user dictionary saves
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

/* Same operation with an optional monotonic clock. Times are zero for
 * cached methods. Validation excludes CRC; initialization includes INI
 * options and any learning data loaded after validation. */
typedef struct prime_method_profile {
    uint32_t (*ticks_ms)(void);
    uint32_t crc_ms, validate_ms, init_ms;
    bool crc_checked;
} prime_method_profile_t;

prime_status_t prime_engine_open_method_profiled(prime_engine_t *engine, uint32_t index,
                                                 prime_method_profile_t *profile);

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

/*
 * Learning (plan.md §6, off by default). The candidates a user picks over
 * the default are kept per method in a user dictionary, user/<id>.dict,
 * and listed first the next time: table methods reorder the candidates of
 * a code, phonetic methods also offer learned words and phrases for the
 * input, Japanese reorders a segment's candidates and converts a reading
 * as last chosen. User dictionaries are read when a method opens and are
 * shared by all contexts of the engine.
 *
 * Turning learning on reads the user dictionaries of open methods; turning
 * it off stops learning and using them (unsaved changes can still be saved).
 */
void prime_engine_set_learning(prime_engine_t *engine, bool on);
bool prime_engine_learning(const prime_engine_t *engine);

/* Suppress both personalization and recording for this context. A private
 * composition stays private until it ends, even if the input scope changes. */
void prime_context_set_private(prime_context_t *ctx, bool private_input);

/* Multi-writer hosts opt in before adding methods. They own the disk lock
 * and file I/O instead of using save_user. Merge the latest validated file
 * (NULL, 0 only if absent) with this method's pending picks in order.
 * On success the in-memory view is refreshed. A non-NULL image is owned
 * by the engine: atomically replace the file and call finish_user exactly
 * once, still under the disk lock. Failure keeps the picks for retry.
 * Other contexts can continue learning during the write. */
prime_status_t prime_engine_enable_shared_user(prime_engine_t *engine);
bool prime_engine_method_dirty(const prime_engine_t *engine, uint32_t index);
prime_status_t prime_engine_merge_user(prime_engine_t *engine, uint32_t index,
                                       const void *file, size_t size,
                                       const void **image, size_t *image_size);
void prime_engine_finish_user(prime_engine_t *engine, uint32_t index, bool saved);

/*
 * Save changed user dictionaries through host.write_file. Without force,
 * changes are saved only once they are save_interval old ([ime]); call it
 * after input calls with the host's monotonic time, and with force when
 * the last context closes. Returns PRIME_OK when there was nothing to do;
 * a failed write (read-only media) keeps the changes for a later attempt.
 */
prime_status_t prime_engine_save_user(prime_engine_t *engine, uint32_t now_ms, bool force);

/* True if a user dictionary has unsaved changes. */
bool prime_engine_user_dirty(const prime_engine_t *engine);

/* Forget what a method learned (saved as an empty user dictionary). */
prime_status_t prime_engine_clear_user(prime_engine_t *engine, uint32_t index);

/* ---------------------------------------------------------- context */

/*
 * Interface contract (plan.md §6, shared with the EFI Protocol):
 *
 * - Calls that change a context return a status and, on PRIME_OK, store a
 *   mask of PRIME_RESULT_* in *result (result may be NULL). On any error
 *   the context is unchanged (preedit, candidates, segments and pending
 *   commit text) and *result is 0: the key was not handled; retry or drop
 *   it, but do not pass it to the application.
 * - Committed text accumulates until it is taken; no later call drops it.
 * - Getters have no side effects. Those that fill caller arrays write all
 *   or nothing: PRIME_E_BUFFER_TOO_SMALL reports the size needed.
 */
#define PRIME_RESULT_CONSUMED 0x0001u /* the application must not handle the key */
#define PRIME_RESULT_COMMIT   0x0002u /* this call added commit text (insert it first) */
#define PRIME_RESULT_UPDATE   0x0004u /* preedit, segments or candidates changed */
#define PRIME_RESULT_STATE    0x0008u /* IME on/off, method or punctuation changed */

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
    size_t commit_pending;    /* bytes of committed text not yet taken */
    bool has_punct;           /* current method has a punctuation map */
    bool ascii_punct;         /* context preference, even while inactive */
} prime_state_t;

prime_status_t prime_context_create(prime_engine_t *engine, prime_context_t **out);
void prime_context_destroy(prime_context_t *ctx);

/* Switch method (discarding any composition). */
prime_status_t prime_context_set_method(prime_context_t *ctx, uint32_t index);
/* Restore a context's punctuation preference without changing its preedit. */
prime_status_t prime_context_set_ascii_punct(prime_context_t *ctx, bool ascii_punct,
                                             uint32_t *result);
/* Turn the IME on or off. Turning it off commits the raw input. */
prime_status_t prime_context_set_enabled(prime_context_t *ctx, bool enabled, uint32_t *result);

/*
 * Handle a key whose action was set by prime_keymap_apply(). A key without
 * PRIME_RESULT_CONSUMED must be handled by the application as usual, after
 * inserting the commit text this call added.
 */
prime_status_t prime_context_process_key(prime_context_t *ctx, const prime_key_event_t *ev,
                                         uint32_t *result);

/* A host drawing its own candidates may paginate them differently. Override
 * just this key's paging and numbered selection, after engine-specific code
 * keys have been handled. Indices are absolute, end is exclusive. */
typedef struct prime_candidate_page {
    uint32_t previous; /* first index of the previous page, 0 on page one */
    uint32_t start;
    uint32_t end;
} prime_candidate_page_t;
prime_status_t prime_context_process_key_paged(prime_context_t *ctx, const prime_key_event_t *ev,
                                               const prime_candidate_page_t *page, uint32_t *result);

void prime_context_get_state(const prime_context_t *ctx, prime_state_t *state);

/*
 * Committed text not yet taken (empty if none). It stays until consumed or
 * taken, whatever other calls are made in between.
 */
const char *prime_context_peek_commit(const prime_context_t *ctx, size_t *len);
/* Remove the first len bytes of the pending text (after inserting them). */
void prime_context_consume_commit(prime_context_t *ctx, size_t len);
/*
 * Copy the pending text to buf and remove it. *size is the capacity on
 * entry and the text length on return; if the text does not fit, returns
 * PRIME_E_BUFFER_TOO_SMALL and keeps it.
 */
prime_status_t prime_context_take_commit(prime_context_t *ctx, char *buf, size_t *size);

/* Text being composed (empty when not composing). */
const char *prime_context_preedit(const prime_context_t *ctx, size_t *len);

/*
 * Copy all segments. *count is the capacity on entry and the segment count
 * on return; PRIME_E_BUFFER_TOO_SMALL (nothing copied) if they do not fit.
 */
prime_status_t prime_context_get_segments(const prime_context_t *ctx, prime_segment_t *out,
                                          uint32_t *count);

/* Japanese segments' source reading ranges, as prime_context_get_segments.
 * Other methods have none (*count = 0). */
prime_status_t prime_context_get_reading_ranges(const prime_context_t *ctx,
                                                prime_reading_range_t *out, uint32_t *count);

/* Copy candidates [first, first + max) that exist; returns the number copied. */
uint32_t prime_context_get_candidates(const prime_context_t *ctx, uint32_t first,
                                      prime_candidate_t *out, uint32_t max);

/* Select candidate index (absolute). Japanese keeps the selection in preedit until commit. */
prime_status_t prime_context_select_candidate(prime_context_t *ctx, uint32_t index,
                                              uint32_t *result);

/* Move the highlight to candidate index (absolute). */
prime_status_t prime_context_highlight_candidate(prime_context_t *ctx, uint32_t index,
                                                 uint32_t *result);

/* Grow (+) or shrink (-) the focused segment. */
prime_status_t prime_context_resize_segment(prime_context_t *ctx, int delta, uint32_t *result);

/* Commit the composition as shown (what the commit action does). */
prime_status_t prime_context_commit(prime_context_t *ctx, uint32_t *result);

/* Discard the composition. */
prime_status_t prime_context_reset(prime_context_t *ctx, uint32_t *result);

#ifdef __cplusplus
}
#endif

#endif
