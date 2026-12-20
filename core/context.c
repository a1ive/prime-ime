/* SPDX-License-Identifier: MPL-2.0 */
/* Engine (methods, dictionaries) and context (input session) management. */
#include <string.h>

#include "prime_internal.h"
#include "prime_utf8.h"

static const prime_engine_class_t *const engine_classes[] = {
    &prime_table_engine_class,
    &prime_phonetic_engine_class,
    &prime_mixed_engine_class,
    &prime_japanese_engine_class,
    &prime_hangul_engine_class,
};

/* ----------------------------------------------------------- helpers */

void prime_log(prime_engine_t *e, const char *a, const char *b, const char *c)
{
    char msg[256];
    size_t n = 0;
    const char *parts[3] = { a, b, c };

    if (!e->host.log)
        return;
    for (int i = 0; i < 3; i++) {
        for (const char *p = parts[i]; p && *p && n + 1 < sizeof(msg); p++)
            msg[n++] = *p;
    }
    msg[n] = '\0';
    e->host.log(e->host.user, msg);
}

void prime_span_copy(prime_span_t s, char *dst, size_t size)
{
    size_t n = s.len < size - 1 ? s.len : size - 1;
    /* Do not cut a UTF-8 sequence in half. */
    while (n < s.len && n > 0 && ((unsigned char)s.ptr[n] & 0xc0) == 0x80)
        n--;
    memcpy(dst, s.ptr, n);
    dst[n] = '\0';
}

bool prime_span_bool(prime_span_t s, bool *out)
{
    if (prime_span_eq(s, "true") || prime_span_eq(s, "yes") || prime_span_eq(s, "on") ||
        prime_span_eq(s, "1")) {
        *out = true;
        return true;
    }
    if (prime_span_eq(s, "false") || prime_span_eq(s, "no") || prime_span_eq(s, "off") ||
        prime_span_eq(s, "0")) {
        *out = false;
        return true;
    }
    return false;
}

bool prime_span_uint(prime_span_t s, uint32_t *out)
{
    uint64_t v = 0;
    if (s.len == 0 || s.len > 9)
        return false;
    for (size_t i = 0; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9')
            return false;
        v = v * 10 + (uint64_t)(s.ptr[i] - '0');
    }
    *out = (uint32_t)v;
    return true;
}

static bool valid_id(const char *s, size_t n)
{
    if (n == 0 || n >= PRIME_ID_MAX)
        return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '_' || c == '-'))
            return false;
    }
    return true;
}

/* ------------------------------------------------------------ engine */

prime_status_t prime_engine_create(const prime_host_t *host, prime_engine_t **out)
{
    *out = NULL;
    if (!host || !host->alloc || !host->free)
        return PRIME_E_INVALID;
    prime_engine_t *e = host->alloc(host->user, sizeof(*e));
    if (!e)
        return PRIME_E_NOMEM;
    memset(e, 0, sizeof(*e));
    e->host = *host;
    e->verify_checksum = true;
    e->save_interval_ms = 30000;
    *out = e;
    return PRIME_OK;
}

static void release_file(prime_engine_t *e, prime_dict_file_t *file)
{
    if (file && !--file->refs) {
        if (e->host.free_file)
            e->host.free_file(e->host.user, file->data);
        prime_free(e, file);
    }
}

static void method_free(prime_engine_t *e, prime_method_t *m)
{
    if (!m)
        return;
    if (m->ready && m->cls->method_fini)
        m->cls->method_fini(m);
    release_file(e, m->dict_file);
    release_file(e, m->table_file);
    prime_user_free(e, &m->user);
    prime_buf_free(e, &m->changes);
    prime_free(e, m->image);
    prime_free(e, m->ini);
    prime_free(e, m);
}

prime_status_t prime_engine_destroy(prime_engine_t *e)
{
    if (!e)
        return PRIME_OK;
    if (e->context_count)
        return PRIME_E_BUSY;
    for (uint32_t i = 0; i < e->method_count; i++)
        method_free(e, e->methods[i]);
    prime_free(e, e->methods);
    e->host.free(e->host.user, e);
    return PRIME_OK;
}

uint32_t prime_engine_method_count(const prime_engine_t *e)
{
    return e->method_count;
}

prime_status_t prime_engine_method_info(const prime_engine_t *e, uint32_t index,
                                        prime_method_info_t *info)
{
    if (index >= e->method_count)
        return PRIME_E_NOT_FOUND;
    const prime_method_t *m = e->methods[index];
    info->id = m->id;
    info->name = m->name;
    info->language = m->language;
    info->engine = m->cls->name;
    info->indicator = m->indicator;
    return PRIME_OK;
}

uint32_t prime_engine_find_method(const prime_engine_t *e, const char *id)
{
    for (uint32_t i = 0; i < e->method_count; i++) {
        if (strcmp(e->methods[i]->id, id) == 0)
            return i;
    }
    return PRIME_METHOD_NONE;
}

/* Method file parsing: pass 1 reads [method], pass 2 the rest. */
typedef struct {
    prime_method_t *m;
    int pass;
    unsigned bad_line;
    const char *engine_name;
    size_t engine_name_len;
} method_parse_t;

static bool method_ini_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                          unsigned line)
{
    method_parse_t *p = user;
    prime_method_t *m = p->m;
    bool ok = true;

    if (p->pass == 1) {
        if (!prime_span_eq(section, "method"))
            return true;
        if (prime_span_eq(key, "id")) {
            ok = valid_id(value.ptr, value.len);
            if (ok)
                prime_span_copy(value, m->id, sizeof(m->id));
        } else if (prime_span_eq(key, "name")) {
            prime_span_copy(value, m->name, sizeof(m->name));
        } else if (prime_span_eq(key, "language")) {
            prime_span_copy(value, m->language, sizeof(m->language));
        } else if (prime_span_eq(key, "indicator")) {
            prime_span_copy(value, m->indicator, sizeof(m->indicator));
        } else if (prime_span_eq(key, "engine")) {
            p->engine_name = value.ptr;
            p->engine_name_len = value.len;
        } else if (prime_span_eq(key, "dictionary")) {
            ok = value.len < sizeof(m->dict_path);
            if (ok)
                prime_span_copy(value, m->dict_path, sizeof(m->dict_path));
        } else if (prime_span_eq(key, "table_dictionary")) {
            ok = value.len && value.len < sizeof(m->table_path);
            if (ok)
                prime_span_copy(value, m->table_path, sizeof(m->table_path));
        } else if (prime_span_eq(key, "page_size")) {
            uint32_t n;
            ok = prime_span_uint(value, &n) && n >= 1 && n <= PRIME_PAGE_SIZE_MAX;
            if (ok)
                m->page_size = n;
        } else if (prime_span_eq(key, "digit_separators")) {
            ok = value.len < sizeof(m->punct.digit_separators);
            if (ok)
                prime_span_copy(value, m->punct.digit_separators,
                                sizeof(m->punct.digit_separators));
        } else {
            ok = false;
        }
    } else {
        if (prime_span_eq(section, "method"))
            return true;
        if (prime_span_eq(section, "punct"))
            ok = prime_punct_parse(&m->punct, key, value);
        else if (prime_span_eq(section, "ascii_punct")) {
            uint32_t from, to;
            ok = prime_ascii_key(key, &from) && prime_ascii_key(value, &to);
            if (ok)
                m->punct.ascii[from - 0x21] = (char)to;
        } else if (prime_span_eq(section, "preedit"))
            ok = prime_display_parse(&m->display, key, value);
        else if (prime_span_eq(section, m->cls->name))
            ok = m->cls->method_option && m->cls->method_option(m, key, value);
        /* Other sections are ignored (for other tools / future use). */
    }
    if (!ok && !p->bad_line)
        p->bad_line = line;
    return true;
}

/* Profile validation separately from file I/O, accumulating both resources. */
static prime_status_t validate_dict(prime_engine_t *e, prime_dict_t *d, const void *data,
                                    size_t size, prime_method_profile_t *profile)
{
    uint32_t flags = e->verify_checksum ? PRIME_DICT_OPEN_VERIFY_CHECKSUM : 0;
    uint32_t start = profile ? profile->ticks_ms() : 0;
    prime_method_profile_t part = { 0 };
    if (profile)
        part.ticks_ms = profile->ticks_ms;
    prime_status_t st = prime_dict_open_profiled(d, data, size, flags, profile ? &part : NULL);
    if (profile) {
        profile->validate_ms += profile->ticks_ms() - start - part.crc_ms;
        profile->crc_ms += part.crc_ms;
        profile->crc_checked |= part.crc_checked;
    }
    return st;
}

/* Ready methods form the cache. Caller-owned in-memory dictionaries never
 * enter it, and an unchecked view cannot satisfy a verified open. */
static prime_status_t acquire_file(prime_method_t *m, const char *path, prime_dict_file_t **out,
                                   prime_method_profile_t *profile)
{
    prime_engine_t *e = m->engine;
    for (uint32_t i = 0; i < e->method_count; i++) {
        prime_method_t *other = e->methods[i];
        if (!other->ready)
            continue;
        prime_dict_file_t *files[] = { other->dict_file, other->table_file };
        for (unsigned j = 0; j < 2; j++) {
            prime_dict_file_t *f = files[j];
            if (f && (!e->verify_checksum || f->verified) && !strcmp(f->path, path)) {
                f->refs++;
                *out = f;
                return PRIME_OK;
            }
        }
    }
    if (!e->host.read_file)
        return PRIME_E_UNSUPPORTED;
    prime_dict_file_t *f = prime_alloc(e, sizeof(*f));
    if (!f)
        return PRIME_E_NOMEM;
    size_t size = 0;
    prime_status_t st = e->host.read_file(e->host.user, path, &f->data, &size);
    if (st != PRIME_OK) {
        prime_log(e, m->id, ": cannot read ", path);
        prime_free(e, f);
        return st;
    }
    f->refs = 1;
    f->verified = e->verify_checksum;
    memcpy(f->path, path, strlen(path) + 1);
    st = validate_dict(e, &f->dict, f->data, size, profile);
    if (st != PRIME_OK) {
        prime_log(e, m->id, ": invalid dictionary ", path);
        release_file(e, f);
        return st;
    }
    *out = f;
    return PRIME_OK;
}

/* Open the dictionaries, initialize the engine and apply its INI options. */
static prime_status_t method_open(prime_method_t *m, const char *ini, size_t len,
                                  const void *dict, size_t dict_size, prime_method_profile_t *profile)
{
    prime_engine_t *e = m->engine;
    prime_status_t st = PRIME_OK;
    if (dict)
        st = validate_dict(e, &m->dict, dict, dict_size, profile);
    else if (m->dict_path[0]) {
        st = acquire_file(m, m->dict_path, &m->dict_file, profile);
        if (st == PRIME_OK)
            m->dict = m->dict_file->dict;
    } else if (m->cls->needs_dict)
        st = PRIME_E_NOT_FOUND;
    if (st == PRIME_OK && m->table_path[0])
        st = acquire_file(m, m->table_path, &m->table_file, profile);

    uint32_t start = profile ? profile->ticks_ms() : 0;
    m->has_dict = st == PRIME_OK && (dict || m->dict_path[0]);
    if (st == PRIME_OK && m->cls->method_init)
        st = m->cls->method_init(m);
    if (st == PRIME_OK) {
        method_parse_t p = { 0 };
        p.m = m;
        p.pass = 2;
        prime_ini_parse(ini, len, method_ini_cb, &p, NULL);
        if (p.bad_line)
            prime_log(e, m->id, ": ignored an invalid option", NULL);
        if (m->cls->method_configure) {
            st = m->cls->method_configure(m, (prime_span_t){ ini, len });
            if (st != PRIME_OK)
                m->cls->method_fini(m);
        }
    }
    if (st != PRIME_OK) {
        prime_log(e, m->id, ": method initialization failed", NULL);
        release_file(e, m->dict_file);
        release_file(e, m->table_file);
        m->dict_file = m->table_file = NULL;
        m->has_dict = false;
        return st;
    }
    m->ready = true;

    if (e->learning)
        prime_user_load(m);
    if (profile)
        profile->init_ms = profile->ticks_ms() - start;
    return PRIME_OK;
}

static prime_status_t add_method(prime_engine_t *e, const char *ini, size_t len,
                                 const void *dict, size_t dict_size, const char *expect_id,
                                 bool lazy)
{
    prime_status_t st;
    method_parse_t p;
    prime_method_t *m = prime_alloc(e, sizeof(*m));

    if (!m)
        return PRIME_E_NOMEM;
    memset(m, 0, sizeof(*m));
    memset(&p, 0, sizeof(p));
    m->engine = e;
    m->page_size = 5;
    p.m = m;

    p.pass = 1;
    unsigned err_line;
    st = prime_ini_parse(ini, len, method_ini_cb, &p, &err_line);
    if (st != PRIME_OK || p.bad_line) {
        char num[12];
        unsigned l = p.bad_line ? p.bad_line : err_line;
        size_t n = 0;
        char tmp[12];
        do {
            tmp[n++] = (char)('0' + l % 10);
            l /= 10;
        } while (l && n < sizeof(tmp));
        for (size_t i = 0; i < n; i++)
            num[i] = tmp[n - 1 - i];
        num[n] = '\0';
        prime_log(e, expect_id ? expect_id : "method", ": bad [method] entry, line ", num);
        method_free(e, m);
        return PRIME_E_FORMAT;
    }
    if (!m->id[0]) {
        if (!expect_id) {
            prime_log(e, "method: missing [method] id", NULL, NULL);
            method_free(e, m);
            return PRIME_E_FORMAT;
        }
        size_t n = strlen(expect_id);
        memcpy(m->id, expect_id, n + 1);
    }
    if (prime_engine_find_method(e, m->id) != PRIME_METHOD_NONE) {
        prime_log(e, m->id, ": method already loaded", NULL);
        method_free(e, m);
        return PRIME_E_INVALID;
    }
    if (!m->name[0])
        memcpy(m->name, m->id, sizeof(m->id));
    for (size_t i = 0; i < sizeof(engine_classes) / sizeof(engine_classes[0]); i++) {
        prime_span_t en = { p.engine_name, p.engine_name_len };
        if (p.engine_name && prime_span_eq(en, engine_classes[i]->name))
            m->cls = engine_classes[i];
    }
    if (!m->cls) {
        prime_log(e, m->id, ": unknown or missing [method] engine", NULL);
        method_free(e, m);
        return PRIME_E_UNSUPPORTED;
    }

    if ((m->cls == &prime_mixed_engine_class) != (m->table_path[0] != 0)) {
        method_free(e, m);
        return PRIME_E_FORMAT;
    }
    if (lazy) {
        m->ini = prime_alloc(e, len ? len : 1);
        if (!m->ini) {
            method_free(e, m);
            return PRIME_E_NOMEM;
        }
        memcpy(m->ini, ini, len);
        m->ini_len = len;
    } else {
        st = method_open(m, ini, len, dict, dict_size, NULL);
        if (st != PRIME_OK) {
            method_free(e, m);
            return st;
        }
    }

    if (e->method_count == e->method_cap) {
        uint32_t cap = e->method_cap ? e->method_cap * 2 : 8;
        prime_method_t **v = prime_alloc(e, cap * sizeof(*v));
        if (!v) {
            method_free(e, m);
            return PRIME_E_NOMEM;
        }
        if (e->method_count)
            memcpy(v, e->methods, e->method_count * sizeof(*v));
        prime_free(e, e->methods);
        e->methods = v;
        e->method_cap = cap;
    }
    e->methods[e->method_count++] = m;
    return PRIME_OK;
}

prime_status_t prime_engine_add_method(prime_engine_t *e, const char *ini, size_t len,
                                       const void *dict, size_t dict_size)
{
    return add_method(e, ini, len, dict, dict_size, NULL, false);
}

prime_status_t prime_engine_load_method(prime_engine_t *e, const char *id)
{
    char path[PRIME_ID_MAX + 16];
    size_t n = strlen(id);
    void *data = NULL;
    size_t size = 0;

    if (!valid_id(id, n))
        return PRIME_E_INVALID;
    if (!e->host.read_file)
        return PRIME_E_UNSUPPORTED;
    memcpy(path, "methods/", 8);
    memcpy(path + 8, id, n);
    memcpy(path + 8 + n, ".ini", 5);
    prime_status_t st = e->host.read_file(e->host.user, path, &data, &size);
    if (st != PRIME_OK) {
        prime_log(e, "cannot read ", path, NULL);
        return st;
    }
    st = add_method(e, data, size, NULL, 0, id, true);
    if (e->host.free_file)
        e->host.free_file(e->host.user, data);
    return st;
}

prime_status_t prime_engine_open_method(prime_engine_t *e, uint32_t index)
{
    return prime_engine_open_method_profiled(e, index, NULL);
}

prime_status_t prime_engine_open_method_profiled(prime_engine_t *e, uint32_t index,
                                                 prime_method_profile_t *profile)
{
    if (profile) {
        profile->crc_ms = profile->validate_ms = profile->init_ms = 0;
        profile->crc_checked = false;
        if (!profile->ticks_ms)
            profile = NULL;
    }
    if (index >= e->method_count)
        return PRIME_E_NOT_FOUND;
    prime_method_t *m = e->methods[index];
    if (m->ready || m->error != PRIME_OK)
        return m->error;
    prime_status_t st = method_open(m, m->ini, m->ini_len, NULL, 0, profile);
    if (st == PRIME_E_NOMEM)
        return st; /* may succeed later */
    m->error = st;
    prime_free(e, m->ini);
    m->ini = NULL;
    m->ini_len = 0;
    return st;
}

typedef struct {
    prime_engine_t *e;
    int pass; /* 1: options, 2: methods */
    prime_status_t first_error;
} config_parse_t;

static bool config_ini_cb(void *user, prime_span_t section, prime_span_t key, prime_span_t value,
                          unsigned line)
{
    config_parse_t *p = user;
    prime_engine_t *e = p->e;

    if (!prime_span_eq(section, "ime"))
        return true;
    if (p->pass == 1) {
        if (prime_span_eq(key, "enabled"))
            prime_span_bool(value, &e->default_enabled);
        else if (prime_span_eq(key, "ascii_punct"))
            prime_span_bool(value, &e->default_ascii_punct);
        else if (prime_span_eq(key, "verify_checksum"))
            prime_span_bool(value, &e->verify_checksum);
        else if (prime_span_eq(key, "learning"))
            prime_span_bool(value, &e->learning);
        else if (prime_span_eq(key, "save_interval")) {
            uint32_t s;
            if (prime_span_uint(value, &s) && s <= 86400)
                e->save_interval_ms = s * 1000;
        }
        return true;
    }
    if (prime_span_eq(key, "methods")) {
        size_t pos = 0;
        while (pos < value.len) {
            while (pos < value.len && (value.ptr[pos] == ' ' || value.ptr[pos] == ','))
                pos++;
            size_t start = pos;
            while (pos < value.len && value.ptr[pos] != ',' && value.ptr[pos] != ' ')
                pos++;
            if (pos == start)
                break;
            char id[PRIME_ID_MAX];
            prime_status_t st;
            if (!valid_id(value.ptr + start, pos - start)) {
                st = PRIME_E_INVALID;
            } else {
                memcpy(id, value.ptr + start, pos - start);
                id[pos - start] = '\0';
                st = prime_engine_load_method(e, id);
            }
            if (st != PRIME_OK && p->first_error == PRIME_OK)
                p->first_error = st;
        }
    }
    return true;
}

prime_status_t prime_engine_load_config(prime_engine_t *e, const char *ini, size_t len)
{
    /* Options first, so they apply whatever the order of the keys. */
    config_parse_t p = { e, 1, PRIME_OK };
    prime_ini_parse(ini, len, config_ini_cb, &p, NULL);
    p.pass = 2;
    prime_ini_parse(ini, len, config_ini_cb, &p, NULL);
    return p.first_error;
}

/* ----------------------------------------------------------- context */

prime_status_t prime_context_create(prime_engine_t *e, prime_context_t **out)
{
    *out = NULL;
    prime_context_t *c = prime_alloc(e, sizeof(*c));
    if (!c)
        return PRIME_E_NOMEM;
    memset(c, 0, sizeof(*c));
    c->engine = e;
    c->enabled = e->default_enabled;
    c->ascii_punct = e->default_ascii_punct;
    c->method_index = PRIME_METHOD_NONE;
    /* The first method that opens; the others open when selected. */
    for (uint32_t i = 0; i < e->method_count; i++) {
        if (prime_engine_open_method(e, i) == PRIME_OK) {
            c->method_index = i;
            c->method = e->methods[i];
            break;
        }
    }
    e->context_count++;
    *out = c;
    return PRIME_OK;
}

void prime_context_destroy(prime_context_t *c)
{
    if (!c)
        return;
    prime_engine_t *e = c->engine;
    if (c->method && c->method->cls->context_fini)
        c->method->cls->context_fini(c);
    prime_buf_free(e, &c->preedit);
    prime_buf_free(e, &c->commit);
    prime_buf_free(e, &c->comments);
    prime_free(e, c->cands);
    prime_free(e, c);
    e->context_count--;
}

/* Calls that change the context: remember where this call's commit text
 * starts, so a failed call can drop exactly what it added. */
static void begin_call(prime_context_t *c)
{
    c->commit_mark = c->commit.len;
    c->oom = false;
    c->nlearn = 0;
    c->learn_used = 0;
}

/*
 * Turn an engine result into the public contract (plan.md §6): an engine
 * that ran out of memory left its state as it was; drop the commit text the
 * call added and report PRIME_E_NOMEM with no result flags.
 */
static prime_status_t end_call(prime_context_t *c, uint32_t r, uint32_t *result)
{
    if (r & PRIME_RESULT_NOMEM) {
        c->commit.len = c->commit_mark;
        c->nlearn = 0;
        c->learn_used = 0;
        if (result)
            *result = 0;
        return PRIME_E_NOMEM;
    }
    /* Learning is engine state, not context state: best effort. */
    prime_ctx_learn_apply(c);
    r &= ~PRIME_RESULT_COMMIT;
    if (c->commit.len > c->commit_mark)
        r |= PRIME_RESULT_COMMIT;
    if (result)
        *result = r;
    return PRIME_OK;
}

static bool composing(const prime_context_t *c)
{
    return c->preedit.len > 0;
}

static void engine_reset(prime_context_t *c)
{
    if (c->method)
        c->method->cls->reset(c);
    prime_ctx_clear(c);
}

/* Update last_char from what this call produced. */
static void track_last_char(prime_context_t *c, uint32_t result, uint32_t ch)
{
    if (result & PRIME_RESULT_NOMEM)
        return;
    if (c->commit.len > c->commit_mark) {
        size_t n = c->commit.len;
        size_t l = prime_utf8_prev_len(c->commit.data, n);
        prime_utf8_decode(c->commit.data + n - l, l, &c->last_char);
    } else {
        /* Passed through: the application typed ch. Consumed: the key
         * started or edited a composition. */
        c->last_char = (result & PRIME_RESULT_CONSUMED) ? 0 : ch;
    }
}

/* Switch to a method that is already open (discarding any composition). */
static void switch_method(prime_context_t *c, uint32_t index)
{
    engine_reset(c);
    if (c->method && c->method->cls->context_fini)
        c->method->cls->context_fini(c);
    c->method_index = index;
    c->method = c->engine->methods[index];
    memset(c->punct_alt, 0, sizeof(c->punct_alt));
}

prime_status_t prime_context_set_method(prime_context_t *c, uint32_t index)
{
    prime_status_t st = prime_engine_open_method(c->engine, index);
    if (st != PRIME_OK)
        return st; /* keep the current method */
    begin_call(c);
    switch_method(c, index);
    return PRIME_OK;
}

prime_status_t prime_context_set_ascii_punct(prime_context_t *c, bool ascii_punct,
                                             uint32_t *result)
{
    begin_call(c);
    bool changed = c->ascii_punct != ascii_punct;
    c->ascii_punct = ascii_punct;
    return end_call(c, changed ? PRIME_RESULT_STATE : 0, result);
}

static uint32_t set_enabled(prime_context_t *c, bool enabled)
{
    uint32_t r = 0;
    if (c->enabled == enabled)
        return 0;
    if (!enabled && composing(c)) {
        r = c->method->cls->commit(c);
        if (r & PRIME_RESULT_NOMEM)
            return r;
        engine_reset(c);
        r |= PRIME_RESULT_UPDATE;
    }
    c->enabled = enabled;
    return r | PRIME_RESULT_STATE;
}

prime_status_t prime_context_set_enabled(prime_context_t *c, bool enabled, uint32_t *result)
{
    begin_call(c);
    uint32_t r = set_enabled(c, enabled);
    track_last_char(c, r, 0);
    return end_call(c, r, result);
}

/* method_next: the next method that opens; methods that cannot are skipped. */
static uint32_t next_method(prime_context_t *c)
{
    uint32_t r = PRIME_RESULT_CONSUMED | PRIME_RESULT_STATE;
    if (!c->enabled) {
        c->enabled = true;
        return r;
    }
    uint32_t n = c->engine->method_count;
    uint32_t from = c->method_index == PRIME_METHOD_NONE ? n - 1 : c->method_index;
    for (uint32_t k = 1; k <= n; k++) {
        uint32_t next = (from + k) % n;
        if (next == c->method_index)
            break;
        prime_status_t st = prime_engine_open_method(c->engine, next);
        if (st == PRIME_E_NOMEM)
            return PRIME_RESULT_NOMEM; /* the method may open on a retry */
        if (st == PRIME_OK) {
            r |= composing(c) ? PRIME_RESULT_UPDATE : 0;
            switch_method(c, next);
            break;
        }
    }
    return r;
}

prime_status_t prime_context_process_key(prime_context_t *c, const prime_key_event_t *ev,
                                         uint32_t *result)
{
    return prime_context_process_key_paged(c, ev, NULL, result);
}

prime_status_t prime_context_process_key_paged(prime_context_t *c, const prime_key_event_t *ev,
                                               const prime_candidate_page_t *page, uint32_t *result)
{
    if (page && (page->start > c->highlight || c->highlight >= page->end ||
                 page->end > c->cand_count ||
                 (page->start ? page->previous >= page->start : page->previous != 0))) {
        if (result)
            *result = 0;
        return PRIME_E_INVALID;
    }
    uint32_t ch = prime_key_event_char(ev);
    uint32_t r = 0;

    begin_call(c);
    if (ev->key == PRIME_KEY_MODIFIER || (ev->flags & PRIME_KEYF_PARTIAL))
        return end_call(c, 0, result);

    if (ev->action == PRIME_ACTION_IME_TOGGLE) {
        r = set_enabled(c, !c->enabled);
        if (!(r & PRIME_RESULT_NOMEM))
            r |= PRIME_RESULT_CONSUMED;
        track_last_char(c, r, 0);
        return end_call(c, r, result);
    }
    if (ev->action == PRIME_ACTION_METHOD_NEXT && c->engine->method_count)
        return end_call(c, next_method(c), result);

    if (ev->action == PRIME_ACTION_PUNCT_TOGGLE) {
        if (!c->enabled || !c->method || !c->method->punct.count)
            return end_call(c, 0, result);
        /* Preserve the preedit, quote pairing and preceding digit. */
        if (ev->flags & PRIME_KEYF_REPEAT)
            return end_call(c, PRIME_RESULT_CONSUMED, result);
        c->ascii_punct = !c->ascii_punct;
        return end_call(c, PRIME_RESULT_CONSUMED | PRIME_RESULT_STATE, result);
    }

    if (!c->enabled || !c->method) {
        c->last_char = ch;
        return end_call(c, 0, result);
    }
    c->host_page = page;
    r = c->method->cls->process_key(c, ev, ch);
    c->host_page = NULL;
    track_last_char(c, r, ch);
    return end_call(c, r, result);
}

void prime_context_get_state(const prime_context_t *c, prime_state_t *s)
{
    memset(s, 0, sizeof(*s));
    s->enabled = c->enabled;
    s->has_punct = c->method && c->method->punct.count;
    s->ascii_punct = c->ascii_punct;
    s->composing = composing(c);
    s->method = c->method_index;
    s->candidate_count = c->cand_count;
    s->page_size = c->method ? c->method->page_size : 5;
    s->highlight = c->highlight;
    s->page_start = c->highlight - c->highlight % s->page_size;
    s->segment_count = c->seg_count;
    s->focus_segment = 0;
    for (uint32_t i = 0; i < c->seg_count; ++i)
        if (c->seg[i].status == PRIME_SEGMENT_FOCUSED)
            s->focus_segment = i;
    s->cursor = c->cursor;
    s->commit_pending = c->commit.len;
}

const char *prime_context_peek_commit(const prime_context_t *c, size_t *len)
{
    *len = c->commit.len;
    return c->commit.len ? c->commit.data : "";
}

void prime_context_consume_commit(prime_context_t *c, size_t len)
{
    if (len >= c->commit.len) {
        c->commit.len = 0;
        return;
    }
    memmove(c->commit.data, c->commit.data + len, c->commit.len - len);
    c->commit.len -= len;
}

prime_status_t prime_context_take_commit(prime_context_t *c, char *buf, size_t *size)
{
    size_t n = c->commit.len;
    if (!buf || *size < n) {
        *size = n;
        return n ? PRIME_E_BUFFER_TOO_SMALL : PRIME_OK;
    }
    if (n)
        memcpy(buf, c->commit.data, n);
    *size = n;
    c->commit.len = 0;
    return PRIME_OK;
}

const char *prime_context_preedit(const prime_context_t *c, size_t *len)
{
    *len = c->preedit.len;
    return c->preedit.len ? c->preedit.data : "";
}

prime_status_t prime_context_get_segments(const prime_context_t *c, prime_segment_t *out,
                                          uint32_t *count)
{
    uint32_t cap = *count;
    *count = c->seg_count;
    if (cap < c->seg_count)
        return PRIME_E_BUFFER_TOO_SMALL;
    for (uint32_t i = 0; i < c->seg_count; i++)
        out[i] = c->seg[i];
    return PRIME_OK;
}

uint32_t prime_context_get_candidates(const prime_context_t *c, uint32_t first,
                                      prime_candidate_t *out, uint32_t max)
{
    uint32_t n = 0;
    for (uint32_t i = first; i < c->cand_count && n < max; i++, n++) {
        const prime_cand_t *k = &c->cands[i];
        out[n].text = k->text;
        out[n].text_len = k->text_len;
        out[n].comment = k->comment_len ? c->comments.data + k->comment : "";
        out[n].comment_len = k->comment_len;
    }
    return n;
}

prime_status_t prime_context_select_candidate(prime_context_t *c, uint32_t index,
                                              uint32_t *result)
{
    begin_call(c);
    if (!c->enabled || !c->method || index >= c->cand_count) {
        if (result)
            *result = 0;
        return PRIME_E_NOT_FOUND;
    }
    uint32_t r = c->method->cls->select(c, index);
    track_last_char(c, r, 0);
    return end_call(c, r, result);
}

prime_status_t prime_context_highlight_candidate(prime_context_t *c, uint32_t index,
                                                 uint32_t *result)
{
    begin_call(c);
    if (index >= c->cand_count) {
        if (result)
            *result = 0;
        return PRIME_E_NOT_FOUND;
    }
    uint32_t r = index == c->highlight ? 0 : PRIME_RESULT_UPDATE;
    c->highlight = index;
    return end_call(c, r, result);
}

prime_status_t prime_context_resize_segment(prime_context_t *c, int delta, uint32_t *result)
{
    begin_call(c);
    uint32_t r = 0;
    if (c->method && c->method->cls->resize_segment && composing(c))
        r = c->method->cls->resize_segment(c, delta);
    return end_call(c, r, result);
}

prime_status_t prime_context_commit(prime_context_t *c, uint32_t *result)
{
    begin_call(c);
    uint32_t r = 0;
    if (c->method && composing(c)) {
        r = c->method->cls->commit(c);
        track_last_char(c, r, 0);
    }
    return end_call(c, r, result);
}

prime_status_t prime_context_reset(prime_context_t *c, uint32_t *result)
{
    begin_call(c);
    uint32_t r = 0;
    if (composing(c) || c->cand_count) {
        engine_reset(c);
        r = PRIME_RESULT_UPDATE;
    }
    return end_call(c, r, result);
}
