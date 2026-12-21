/* SPDX-License-Identifier: MPL-2.0 */
#include "win32_setup.h"
#include "prime_ini.h"

#include <string.h>

typedef struct {
    bool enabled;
    prime_span_t value;
    const char *first_key;
} learning_setting_t;

static bool learning_cb(void *user, prime_span_t section, prime_span_t key,
                        prime_span_t value, unsigned line)
{
    (void)line;
    learning_setting_t *s = user;
    if (prime_span_eq(section, "windows")) {
        if (!s->first_key)
            s->first_key = key.ptr;
        if (prime_span_eq(key, "learning")) {
            /* The TSF reader uses the last valid value. Replace the last
             * occurrence so even a previously invalid override takes effect. */
            prime_span_bool(value, &s->enabled);
            s->value = value;
        }
    }
    return true;
}

size_t prime_setup_learning(const char *ini, size_t len, bool *current, bool enable, char *out)
{
    learning_setting_t s = { 0 };
    prime_ini_parse(ini, len, learning_cb, &s, NULL);
    *current = s.enabled;
    if (enable == s.enabled) {
        if (out)
            memcpy(out, ini, len);
        return len;
    }

    size_t start, end;
    const char *replacement = enable ? "true" : "false";
    if (s.value.ptr) {
        start = (size_t)(s.value.ptr - ini);
        end = start + s.value.len;
    } else {
        /* A missing option defaults to off. Add it before the first key,
         * or append a section for files with no Windows settings. */
        const char *lf = memchr(ini, '\n', len);
        bool crlf = !lf || (lf > ini && lf[-1] == '\r');
        if (s.first_key) {
            start = (size_t)(s.first_key - ini);
            while (start && ini[start - 1] != '\n')
                start--;
            replacement = crlf ? "learning = true\r\n" : "learning = true\n";
        } else {
            start = len;
            replacement = crlf ? "\r\n[windows]\r\nlearning = true\r\n"
                               : "\n[windows]\nlearning = true\n";
        }
        end = start;
    }
    size_t n = strlen(replacement);
    if (out) {
        memcpy(out, ini, start);
        memcpy(out + start, replacement, n);
        memcpy(out + start + n, ini + end, len - end);
    }
    return start + n + (len - end);
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
}

static bool eq_nocase(const char *s, size_t len, const char *lit)
{
    size_t i = 0;
    for (; i < len && lit[i]; i++)
        if (lower(s[i]) != lit[i])
            return false;
    return i == len && !lit[i];
}

static bool name_char(char c)
{
    c = lower(c);
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-';
}

/* [a-z0-9_][a-z0-9_.-]*\.(dict|bin|ini|txt), without case. */
static bool data_name(const char *s, size_t len)
{
    if (len == 0 || s[0] == '.' || s[0] == '-')
        return false;
    for (size_t i = 0; i < len; i++)
        if (!name_char(s[i]))
            return false;
    static const char *const ext[] = { ".dict", ".bin", ".ini", ".txt" };
    for (size_t i = 0; i < sizeof(ext) / sizeof(ext[0]); i++) {
        size_t n = 0;
        while (ext[i][n])
            n++;
        if (len > n && eq_nocase(s + len - n, n, ext[i]))
            return true;
    }
    return false;
}

prime_setup_kind_t prime_setup_classify(const char *path, size_t len)
{
    size_t slash = len;
    for (size_t i = 0; i < len; i++) {
        if (path[i] == '\\') {
            if (slash != len)
                return PRIME_SETUP_INVALID; /* one directory level at most */
            slash = i;
        }
    }
    if (slash == len) {
        if (eq_nocase(path, len, "primetsf.dll"))
            return PRIME_SETUP_DLL;
        if (eq_nocase(path, len, "primesetup.exe"))
            return PRIME_SETUP_EXE;
        if (eq_nocase(path, len, "installed.ini"))
            return PRIME_SETUP_GENERATED;
        if (eq_nocase(path, len, "prime.ini") || eq_nocase(path, len, "notepad.ini"))
            return PRIME_SETUP_DATA;
        return PRIME_SETUP_INVALID;
    }
    const char *dir = path, *name = path + slash + 1;
    size_t dir_len = slash, name_len = len - slash - 1;
    if (eq_nocase(dir, dir_len, "x86") || eq_nocase(dir, dir_len, "arm64")) {
        if (eq_nocase(name, name_len, "primetsf.dll"))
            return PRIME_SETUP_DLL;
        if (eq_nocase(name, name_len, "primesetup.exe"))
            return PRIME_SETUP_EXE;
        return PRIME_SETUP_INVALID;
    }
    static const char *const dirs[] = { "dict", "fonts", "layouts", "licenses", "methods" };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++)
        if (eq_nocase(dir, dir_len, dirs[i]))
            return data_name(name, name_len) ? PRIME_SETUP_DATA : PRIME_SETUP_INVALID;
    return PRIME_SETUP_INVALID;
}

bool prime_setup_next_line(const char *buf, size_t len, size_t *pos, const char **line,
                           size_t *line_len)
{
    size_t p = *pos;
    if (p == 0 && len >= 3 && (uint8_t)buf[0] == 0xef && (uint8_t)buf[1] == 0xbb &&
        (uint8_t)buf[2] == 0xbf)
        p = 3;
    while (p < len) {
        size_t start = p;
        while (p < len && buf[p] != '\n' && buf[p] != '\r')
            p++;
        size_t end = p;
        while (p < len && (buf[p] == '\n' || buf[p] == '\r'))
            p++;
        if (end > start) {
            *line = buf + start;
            *line_len = end - start;
            *pos = p;
            return true;
        }
    }
    *pos = p;
    return false;
}

void prime_setup_plan(prime_setup_arch_t arch, prime_setup_plan_t *plan)
{
    switch (arch) {
    case PRIME_SETUP_X86:
        plan->dll = "x86\\PrimeTsf.dll";
        plan->setup = "x86\\PrimeSetup.exe";
        plan->wow_dll = NULL;
        break;
    case PRIME_SETUP_ARM64:
        plan->dll = "arm64\\PrimeTsf.dll";
        plan->setup = "arm64\\PrimeSetup.exe";
        plan->wow_dll = "x86\\PrimeTsf.dll";
        break;
    default:
        plan->dll = "PrimeTsf.dll";
        plan->setup = "PrimeSetup.exe";
        plan->wow_dll = "x86\\PrimeTsf.dll";
        break;
    }
}

bool prime_setup_dll_is_wow(prime_setup_arch_t arch, const char *path, size_t len)
{
    return arch != PRIME_SETUP_X86 && eq_nocase(path, len, "x86\\primetsf.dll");
}

bool prime_methods_has(const prime_methods_t *set, const char *id)
{
    for (int i = 0; i < set->count; i++)
        if (eq_nocase(id, strlen(id), set->id[i]))
            return true;
    return false;
}

bool prime_methods_add(prime_methods_t *set, const char *id, size_t len)
{
    char key[PRIME_SETUP_ID];
    if (!prime_method_valid_id(id, len))
        return false;
    for (size_t i = 0; i < len; i++)
        key[i] = lower(id[i]);
    key[len] = 0;
    if (prime_methods_has(set, key))
        return true;
    if (set->count == PRIME_SETUP_METHODS)
        return false;
    memcpy(set->id[set->count++], key, len + 1);
    return true;
}

bool prime_methods_parse(prime_methods_t *set, const char *csv, size_t len)
{
    set->count = 0;
    size_t pos = 0;
    for (;;) {
        while (pos < len && (csv[pos] == ' ' || csv[pos] == '\t'))
            pos++;
        size_t start = pos;
        while (pos < len && csv[pos] != ',')
            pos++;
        size_t end = pos;
        while (end > start && (csv[end - 1] == ' ' || csv[end - 1] == '\t'))
            end--;
        if (!prime_methods_add(set, csv + start, end - start))
            return false;
        if (pos == len)
            return true;
        pos++;
    }
}

static bool read_selection(void *user, prime_span_t section, prime_span_t key,
                           prime_span_t value, unsigned line)
{
    (void)line;
    prime_methods_t *set = user;
    if (set->count || !prime_span_eq(section, "installation") ||
        !prime_span_eq(key, "methods") || !prime_methods_parse(set, value.ptr, value.len)) {
        set->count = 0;
        return false;
    }
    return true;
}

bool prime_methods_read(prime_methods_t *set, const char *ini, size_t len)
{
    set->count = 0;
    return prime_ini_parse(ini, len, read_selection, set, NULL) == PRIME_OK && set->count > 0;
}

size_t prime_methods_write(const prime_methods_t *set, char buf[PRIME_SETUP_STATE_CAP])
{
    static const char header[] = "[installation]\r\nmethods = ";
    size_t n = sizeof(header) - 1;
    memcpy(buf, header, n);
    for (int i = 0; i < set->count; i++) {
        if (i)
            buf[n++] = ',';
        size_t len = strlen(set->id[i]);
        memcpy(buf + n, set->id[i], len);
        n += len;
    }
    memcpy(buf + n, "\r\n", 3);
    return n + 2;
}

bool prime_methods_catalog(prime_methods_t *out, const prime_methods_t *package,
                           const prime_methods_t *installed)
{
    *out = *package;
    for (int i = 0; i < installed->count; i++) {
        const char *id = installed->id[i];
        if (!prime_methods_add(out, id, strlen(id)))
            return false;
    }
    /* A stable order, with the full dictionary before its lite variant. */
    for (int i = 1; i < out->count; i++) {
        char id[PRIME_SETUP_ID];
        memcpy(id, out->id[i], sizeof(id));
        int j = i;
        while (j && strcmp(id, out->id[j - 1]) < 0) {
            memcpy(out->id[j], out->id[j - 1], sizeof(id));
            j--;
        }
        memcpy(out->id[j], id, sizeof(id));
    }
    return true;
}

const char *const prime_profile_keys[PRIME_PROFILE_COUNT] = {
    "zh_CN", "zh_TW", "zh_HK", "ja_JP", "ko_KR"
};

static const char defaults[] = {
#include "prime_defaults.inc"
};

typedef struct {
    char id[PRIME_SETUP_ID];
    char alternative[PRIME_SETUP_ID];
} fallback_t;

typedef struct {
    prime_span_t methods[PRIME_PROFILE_COUNT];
    fallback_t rules[PRIME_SETUP_METHODS];
    int count;
    bool invalid;
} profile_config_t;

static bool profile_config(void *user, prime_span_t section, prime_span_t key,
                           prime_span_t value, unsigned line)
{
    (void)line;
    profile_config_t *cfg = user;
    if (prime_span_eq(section, "windows")) {
        for (int i = 0; i < PRIME_PROFILE_COUNT; i++)
            if (prime_span_eq(key, prime_profile_keys[i]))
                cfg->methods[i] = value;
    } else if (prime_span_eq(section, "method_fallbacks")) {
        int i = 0;
        while (i < cfg->count && !prime_span_eq(key, cfg->rules[i].id))
            i++;
        if (i == PRIME_SETUP_METHODS || !prime_method_valid_id(key.ptr, key.len) ||
            (value.len && !prime_method_valid_id(value.ptr, value.len))) {
            cfg->invalid = true;
            return false;
        }
        if (i == cfg->count)
            cfg->count++;
        fallback_t *rule = &cfg->rules[i];
        memcpy(rule->id, key.ptr, key.len);
        rule->id[key.len] = 0;
        memcpy(rule->alternative, value.ptr, value.len);
        rule->alternative[value.len] = 0;
    }
    return true;
}

/* Resolve only one hop. Reciprocal alternatives are common. */
static const char *resolve_method(const profile_config_t *cfg, const prime_methods_t *installed,
                                  const char *id)
{
    if (!installed || prime_methods_has(installed, id))
        return id;
    prime_span_t key = { id, strlen(id) };
    for (int i = 0; i < cfg->count; i++) {
        const fallback_t *rule = &cfg->rules[i];
        if (prime_span_eq(key, rule->id) && prime_methods_has(installed, rule->alternative))
            return rule->alternative;
    }
    return NULL;
}

static bool separator(char c)
{
    return c == ' ' || c == ',' || c == '\t';
}

static bool filter_profile(prime_methods_t *out, const profile_config_t *cfg,
                           prime_span_t list, const prime_methods_t *installed)
{
    out->count = 0;
    size_t pos = 0;
    while (pos < list.len) {
        if (separator(list.ptr[pos])) {
            pos++;
            continue;
        }
        size_t start = pos;
        while (pos < list.len && !separator(list.ptr[pos]))
            pos++;
        size_t len = pos - start;
        if (!prime_method_valid_id(list.ptr + start, len))
            continue;
        char id[PRIME_SETUP_ID];
        memcpy(id, list.ptr + start, len);
        id[len] = 0;
        const char *use = resolve_method(cfg, installed, id);
        if (use && !prime_methods_add(out, use, strlen(use)))
            return false;
    }
    return out->count > 0;
}

unsigned prime_methods_profiles(const char *ini, size_t len, const prime_methods_t *installed,
                                prime_methods_t profiles[PRIME_PROFILE_COUNT])
{
    profile_config_t cfg = { 0 };
    if (prime_ini_parse(defaults, sizeof(defaults), profile_config, &cfg, NULL) != PRIME_OK ||
        prime_ini_parse(ini, len, profile_config, &cfg, NULL) != PRIME_OK || cfg.invalid)
        return 0;
    unsigned mask = 0;
    for (int i = 0; i < PRIME_PROFILE_COUNT; i++)
        if (filter_profile(&profiles[i], &cfg, cfg.methods[i], installed))
            mask |= 1u << i;
    return mask;
}

static bool dict_path(prime_span_t d, char *path, size_t cap)
{
    if (d.len >= cap || d.len <= 10 || !eq_nocase(d.ptr, 5, "dict/") ||
        !eq_nocase(d.ptr + d.len - 5, 5, ".dict"))
        return false;
    memcpy(path, d.ptr, d.len);
    path[4] = '\\';
    path[d.len] = 0;
    return prime_setup_classify(path, d.len) == PRIME_SETUP_DATA;
}

bool prime_setup_parse_method(const char *ini, size_t len, const char *id,
                              prime_setup_method_t *method)
{
    prime_method_config_t cfg;
    method->name[0] = 0;
    method->count = 0;
    if (prime_method_config_parse(ini, len, id, &cfg, NULL) != PRIME_OK)
        return false;
    prime_span_copy(cfg.name, method->name, sizeof(method->name));
    bool mixed = cfg.table.len != 0;
    if (!cfg.dictionary.len)
        return prime_span_eq(cfg.engine, "hangul");
    if (!dict_path(cfg.dictionary, method->path[0], sizeof(method->path[0])))
        return false;
    if (mixed && (!dict_path(cfg.table, method->path[1], sizeof(method->path[1])) ||
                  !strcmp(method->path[0], method->path[1])))
        return false;
    method->count = mixed ? 2 : 1;
    return true;
}
