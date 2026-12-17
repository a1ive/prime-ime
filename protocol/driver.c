/* SPDX-License-Identifier: MPL-2.0 */
/*
 * PrimeDxe.efi: boot service driver that installs EFI_PRIME_PROTOCOL
 * (plan.md §6).
 *
 * It reads prime.ini and the input methods from its own directory
 * (EFI\PRIME\) and shares the engine, and so every loaded dictionary, with
 * all applications; each application has its own contexts. Dictionaries
 * open the first time a context selects a method and then stay loaded.
 *
 * Loading: `load fs0:\EFI\PRIME\PrimeDxe.efi` in the UEFI Shell, a
 * Driver#### boot option, or the client (prime_client.h), which loads it
 * from the application's directory when the protocol is not installed yet.
 * Loading it again while it is installed fails with EFI_ALREADY_STARTED.
 * `unload` works while no context exists (EFI_ACCESS_DENIED otherwise) and
 * saves the user dictionaries first.
 *
 * The driver writes user dictionaries ([ime] learning) itself: one engine
 * means one writer, so applications sharing it cannot overwrite each
 * other's learning. Saves are throttled ([ime] save_interval) and happen
 * inside protocol calls (never from a timer: a timer callback could run in
 * the middle of a call and see the engine half updated), and when the last
 * context is destroyed.
 */
#include "prime_efi.h"

#include <prime_libc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "prime_ime.h"
#include "prime_service.h"
#include "uefi_base.h"

static EFI_HANDLE g_image;
static EFI_SYSTEM_TABLE *g_st;
static EFI_HANDLE g_handle; /* the image handle once the protocol is installed on it */
static prime_engine_t *g_engine;
static prime_service_t *g_service;
static EFI_EVENT g_exit_event;
static bool g_console; /* the console belongs to us only during the entry point */

static EFI_GUID guid_prime = EFI_PRIME_PROTOCOL_GUID;
static EFI_GUID guid_loaded_image = EFI_LOADED_IMAGE_PROTOCOL_GUID;

/* --------------------------------------------------------------- host */

static void *h_alloc(void *user, size_t size)
{
    (void)user;
    return malloc(size);
}

static void h_free(void *user, void *ptr)
{
    (void)user;
    free(ptr);
}

static prime_status_t h_read(void *user, const char *path, void **data, size_t *size)
{
    (void)user;
    return prime_uefi_read_asset(path, data, size, NULL);
}

static void h_free_file(void *user, void *data)
{
    (void)user;
    prime_uefi_free_file(data);
}

static prime_status_t h_write(void *user, const char *path, const void *data, size_t size)
{
    (void)user;
    return prime_uefi_replace_file(path, data, size);
}

static prime_status_t h_write_restore(void *user, const char *path)
{
    (void)user;
    return prime_uefi_restore_file(path);
}

/* Later messages would draw over an application's screen: dropped. */
static void h_log(void *user, const char *msg)
{
    (void)user;
    if (!g_console)
        return;
    prime_libc_console_write("PrimeDxe: ", 10);
    prime_libc_console_write(msg, strlen(msg));
    prime_libc_console_write("\n", 1);
}

static uint32_t h_ticks(void *user)
{
    (void)user;
    return prime_uefi_ticks_ms();
}

/* ------------------------------------------------------------ lifetime */

static void EFIAPI on_exit_boot_services(EFI_EVENT event, VOID *context)
{
    (void)event;
    (void)context;
    /* Memory and files are gone: only refuse further calls. */
    if (g_service)
        prime_service_shutdown(g_service);
}

static void cleanup(void)
{
    if (g_exit_event)
        g_st->BootServices->CloseEvent(g_exit_event);
    g_exit_event = NULL;
    prime_service_destroy(g_service);
    g_service = NULL;
    prime_engine_destroy(g_engine);
    g_engine = NULL;
}

static EFI_STATUS EFIAPI driver_unload(EFI_HANDLE image)
{
    (void)image;
    if (g_service && prime_service_context_count(g_service))
        return EFI_ACCESS_DENIED;
    if (g_handle) {
        EFI_STATUS s = g_st->BootServices->UninstallProtocolInterface(
            g_handle, &guid_prime, prime_service_protocol(g_service));
        if (EFI_ERROR(s))
            return s;
        g_handle = NULL;
    }
    cleanup();
    return EFI_SUCCESS;
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE image, EFI_SYSTEM_TABLE *st)
{
    static const prime_host_t host = {
        .alloc = h_alloc, .free = h_free, .read_file = h_read, .free_file = h_free_file,
        .log = h_log, .write_file = h_write, .restore_file = h_write_restore,
    };
    static const prime_service_host_t service_host = {
        .alloc = h_alloc, .free = h_free, .ticks_ms = h_ticks,
    };
    EFI_BOOT_SERVICES *bs = st->BootServices;
    EFI_STATUS s;
    VOID *existing = NULL;

    g_image = image;
    g_st = st;
    prime_libc_init(image, st);

    /* Print only when started from the Shell or a boot option: the client
     * passes "quiet" while its application owns the screen. */
    EFI_LOADED_IMAGE_PROTOCOL *li = NULL;
    if (bs->HandleProtocol(image, &guid_loaded_image, (VOID **)&li) != EFI_SUCCESS)
        li = NULL;
    g_console = !(li && li->LoadOptions && li->LoadOptionsSize >= 10 &&
                  memcmp(li->LoadOptions, L"quiet", 10) == 0);

    if (bs->LocateProtocol(&guid_prime, NULL, &existing) == EFI_SUCCESS && existing) {
        h_log(NULL, "already installed");
        g_console = false;
        return EFI_ALREADY_STARTED;
    }
    prime_uefi_base_init(image, st);

    s = EFI_OUT_OF_RESOURCES;
    if (prime_engine_create(&host, &g_engine) != PRIME_OK)
        goto fail;
    void *ini = NULL;
    size_t ini_size = 0;
    if (prime_uefi_read_file("prime.ini", &ini, &ini_size) == PRIME_OK) {
        prime_engine_load_config(g_engine, ini, ini_size);
        prime_uefi_free_file(ini);
    } else {
        h_log(NULL, "cannot read prime.ini");
    }
    if (prime_service_create(g_engine, &service_host, &g_service) != PRIME_OK)
        goto fail;
    s = bs->CreateEvent(EVT_SIGNAL_EXIT_BOOT_SERVICES, TPL_NOTIFY, on_exit_boot_services, NULL,
                        &g_exit_event);
    if (EFI_ERROR(s))
        goto fail;
    /* On the image handle: LocateHandle finds what UnloadImage takes. */
    EFI_HANDLE handle = image;
    s = bs->InstallProtocolInterface(&handle, &guid_prime, EFI_NATIVE_INTERFACE,
                                     prime_service_protocol(g_service));
    if (EFI_ERROR(s))
        goto fail;
    g_handle = handle;

    if (li)
        li->Unload = driver_unload;

    {
        char msg[64];
        unsigned n = prime_engine_method_count(g_engine);
        snprintf(msg, sizeof(msg), "PRIME %s, %u input method(s)%s", PRIME_VERSION_STRING, n,
                 prime_engine_learning(g_engine) ? ", learning on" : "");
        h_log(NULL, msg);
    }
    g_console = false;
    return EFI_SUCCESS;

fail:
    h_log(NULL, "initialization failed");
    cleanup();
    g_console = false;
    return s;
}
