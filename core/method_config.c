/* SPDX-License-Identifier: MPL-2.0 */
/* Shared first pass for the engine and setup. No file reads or allocations. */
#include "prime_method_config.h"
#include "prime_utf8.h"
#include <string.h>

bool prime_method_valid_id(const char *s, size_t n)
{
    if (n == 0 || n >= PRIME_ID_MAX || s[0] == '-')
        return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-'))
            return false;
    }
    return true;
}

bool prime_method_valid_label(prime_span_t name)
{
    bool visible = false;
    for (size_t i = 0; i < name.len;) {
        uint32_t cp;
        size_t n = prime_utf8_decode(name.ptr + i, name.len - i, &cp);
        if (cp < 0x20 || cp == 0x7f || (n == 1 && cp == PRIME_UTF8_REPLACEMENT))
            return false;
        if (cp != ' ')
            visible = true;
        i += n;
    }
    return visible;
}

typedef struct {
    prime_method_config_t *cfg;
    unsigned bad_line;
} parser_t;

static bool read_field(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                       unsigned line)
{
    if (!prime_span_eq(section, "method"))
        return true;
    parser_t *p = user;
    prime_method_config_t *cfg = p->cfg;
    bool ok = true;
    if (prime_span_eq(key, "id")) {
        ok = !cfg->id.ptr && prime_method_valid_id(value.ptr, value.len);
        cfg->id = value;
    } else if (prime_span_eq(key, "name"))
        cfg->name = value;
    else if (prime_span_eq(key, "language"))
        cfg->language = value;
    else if (prime_span_eq(key, "indicator"))
        cfg->indicator = value;
    else if (prime_span_eq(key, "engine")) {
        ok = !cfg->engine.ptr && value.len;
        cfg->engine = value;
    } else if (prime_span_eq(key, "dictionary") || prime_span_eq(key, "table_dictionary")) {
        prime_span_t *path = prime_span_eq(key, "dictionary") ? &cfg->dictionary : &cfg->table;
        ok = !path->ptr && value.len && value.len < PRIME_NAME_MAX;
        for (size_t i = 0; ok && i < value.len; i++)
            ok = value.ptr[i] != '\0';
        *path = value;
    } else if (prime_span_eq(key, "page_size")) {
        ok = prime_span_uint(value, &cfg->page_size) && cfg->page_size >= 1 &&
             cfg->page_size <= PRIME_PAGE_SIZE_MAX;
    } else if (prime_span_eq(key, "digit_separators")) {
        ok = value.len < PRIME_DIGIT_SEPARATORS_MAX;
        cfg->digit_separators = value;
    } else {
        ok = false;
    }
    if (!ok)
        p->bad_line = line;
    return ok;
}

prime_status_t prime_method_config_parse(const char *ini, size_t len, const char *expected_id,
                                         prime_method_config_t *cfg, unsigned *err_line)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->page_size = 5;
    parser_t p = { cfg, 0 };
    prime_status_t st = prime_ini_parse(ini, len, read_field, &p, err_line);
    if (p.bad_line && err_line)
        *err_line = p.bad_line;
    if (st != PRIME_OK || p.bad_line || !cfg->id.len || !cfg->engine.len ||
        (expected_id && (strlen(expected_id) != cfg->id.len ||
                         memcmp(expected_id, cfg->id.ptr, cfg->id.len))) ||
        prime_span_eq(cfg->engine, "mixed") != (cfg->table.len != 0))
        return PRIME_E_FORMAT;
    if (cfg->name.len >= PRIME_NAME_MAX || !prime_method_valid_label(cfg->name))
        cfg->name = cfg->id;
    return PRIME_OK;
}
