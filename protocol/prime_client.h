/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PRIME client for applications: one input context on EFI_PRIME_PROTOCOL.
 *
 * prime_client_open() connects in this order (plan.md §6):
 *
 *   1. LocateProtocol: PrimeDxe.efi is resident (loaded by the Shell, a
 *      Driver#### option, or an earlier application);
 *   2. LoadImage + StartImage of PrimeDxe.efi from the application's own
 *      directory; the driver stays resident for later applications;
 *   3. static: an engine in the application, behind the same protocol
 *      code (protocol/service.c).
 *
 * prime.ini chooses how far to go:
 *
 *   [ime]
 *   driver = auto        ; 1, 2, 3 (default)
 *   driver = resident    ; 1, 3: never load the driver
 *   driver = off         ; 3: always static
 *
 * Builds without UEFI (SDL) always use 3. Every mode goes through the
 * protocol ABI, so applications behave the same with and without the
 * driver.
 *
 * The functions mirror the context API of prime_ime.h, with its contract.
 * Pointers returned by getters point into client buffers and stay valid
 * until the next call on the client. Committed text is moved from the
 * context into the client when peeked, and stays there until consumed.
 */
#ifndef PRIME_CLIENT_H
#define PRIME_CLIENT_H

#include "prime_ime.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_client prime_client_t;

typedef enum prime_client_mode {
    PRIME_CLIENT_STATIC = 0, /* engine inside the application */
    PRIME_CLIENT_RESIDENT,   /* PrimeDxe was already installed */
    PRIME_CLIENT_LOADED,     /* this client loaded PrimeDxe.efi */
} prime_client_mode_t;

typedef struct prime_client_config {
    /*
     * Client memory (alloc and free are required) and, in static mode, the
     * engine's host: files below the data root, log, user dictionaries.
     */
    prime_host_t host;
    const char *ini;               /* prime.ini text (may be NULL) */
    size_t ini_len;
    uint32_t (*ticks_ms)(void);    /* static mode: user dictionary save throttle */
    void *efi_image;               /* UEFI: the application's image handle */
    void *efi_system_table;        /* UEFI: its system table */
} prime_client_config_t;

/* Connect and create the context. Fails only without memory or methods
 * the static engine could load (PRIME_E_*). */
prime_status_t prime_client_open(const prime_client_config_t *config, prime_client_t **out);
/* Destroy the context; a static engine saves what it learned. */
void prime_client_close(prime_client_t *client);

prime_client_mode_t prime_client_mode(const prime_client_t *client);
const char *prime_client_mode_name(prime_client_mode_t mode);

uint32_t prime_client_method_count(const prime_client_t *client);
prime_status_t prime_client_method_info(const prime_client_t *client, uint32_t index,
                                        prime_method_info_t *info);

prime_status_t prime_client_set_method(prime_client_t *client, uint32_t index, uint32_t *result);
prime_status_t prime_client_set_enabled(prime_client_t *client, bool enabled, uint32_t *result);
prime_status_t prime_client_process_key(prime_client_t *client, const prime_key_event_t *ev,
                                        uint32_t *result);
prime_status_t prime_client_select_candidate(prime_client_t *client, uint32_t index,
                                             uint32_t *result);
prime_status_t prime_client_highlight_candidate(prime_client_t *client, uint32_t index,
                                                uint32_t *result);
prime_status_t prime_client_resize_segment(prime_client_t *client, int delta, uint32_t *result);
prime_status_t prime_client_commit(prime_client_t *client, uint32_t *result);
prime_status_t prime_client_reset(prime_client_t *client, uint32_t *result);

/* commit_pending includes text already moved into the client. A failed
 * query leaves the state zeroed (method PRIME_METHOD_NONE). */
void prime_client_get_state(prime_client_t *client, prime_state_t *state);
/* Empty when it cannot be read. */
const char *prime_client_preedit(prime_client_t *client, size_t *len);
prime_status_t prime_client_get_segments(prime_client_t *client, prime_segment_t *out,
                                         uint32_t *count);
prime_status_t prime_client_get_reading_ranges(prime_client_t *client, prime_reading_range_t *out,
                                               uint32_t *count);
uint32_t prime_client_get_candidates(prime_client_t *client, uint32_t first,
                                     prime_candidate_t *out, uint32_t max);

/* All committed text not yet consumed. On error, nothing is consumed. */
prime_status_t prime_client_read_commit(prime_client_t *client, const char **text, size_t *len);
/* Peek at the locally available prefix if fetching the rest fails. */
const char *prime_client_peek_commit(prime_client_t *client, size_t *len);
void prime_client_consume_commit(prime_client_t *client, size_t len);

#ifdef __cplusplus
}
#endif

#endif
