/* SPDX-License-Identifier: MPL-2.0 */
/*
 * EFI_PRIME_PROTOCOL implemented over a prime_engine_t (protocol/service.c).
 *
 * PrimeDxe.efi installs one for the engine it loads; the client
 * (prime_client.h) creates one in-process when no driver is available, so
 * both ways of using PRIME go through the same ABI code. The service owns
 * the contexts it hands out but not the engine.
 */
#ifndef PRIME_SERVICE_H
#define PRIME_SERVICE_H

#include "prime_ime.h"
#include "prime_efi.h"
#include "prime_protocol.h"

typedef struct prime_service prime_service_t;

typedef struct prime_service_host {
    void *user;
    void *(*alloc)(void *user, size_t size);
    void (*free)(void *user, void *ptr);
    /* Monotonic milliseconds for the user dictionary save throttle; NULL:
     * save only when the last context is destroyed. */
    uint32_t (*ticks_ms)(void *user);
} prime_service_host_t;

prime_status_t prime_service_create(prime_engine_t *engine, const prime_service_host_t *host,
                                    prime_service_t **out);
EFI_PRIME_PROTOCOL *prime_service_protocol(prime_service_t *service);
uint32_t prime_service_context_count(const prime_service_t *service);
/* ExitBootServices: every call fails from now on; nothing is freed. */
void prime_service_shutdown(prime_service_t *service);
/* PRIME_E_BUSY while contexts exist; otherwise saves user dictionaries and
 * frees the service (not the engine). After shutdown it frees the contexts
 * too, without saving. */
prime_status_t prime_service_destroy(prime_service_t *service);

/* prime_status_t -> EFI_STATUS. */
EFI_STATUS prime_service_efi_status(prime_status_t st);

#endif
