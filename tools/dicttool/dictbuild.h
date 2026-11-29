/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Host-side *.dict builder (plan.md §5.2): double-array trie construction
 * and serialization. Used by tools/dicttool and the unit tests. Not part of
 * libprime: it uses the hosted C library.
 *
 * Source text (written by tools/dictgen):
 *
 *   # comment
 *   #! key = value                 INFO line (name, source, license...)
 *   #~ alias<TAB>syllable          phonetic: alternative spelling of a syllable
 *   key<TAB>text<TAB>cost          one entry; cost 0..65535, lower is better
 *   Japanese rows append <TAB>lid<TAB>rid. Distinct POS pairs are retained.
 *
 * Keys and texts are UTF-8. A key may have many entries; the same
 * key/text pair may appear only once (later duplicates are dropped).
 *
 * Phonetic dictionaries (PRIME_DICT_KIND_PHONETIC): a key is a sequence of
 * syllables separated by single spaces ("zhong guo"). The syllable
 * inventory is every syllable used in a key, sorted; syllable i becomes
 * the key symbol U+E000 + i and line i of the SYLL section.
 */
#ifndef PRIME_DICTBUILD_H
#define PRIME_DICTBUILD_H

#include <stddef.h>
#include <stdint.h>

#include "prime_dict_format.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct prime_dictbuild prime_dictbuild_t;

prime_dictbuild_t *prime_dictbuild_new(uint32_t kind);
/* Attach borrowed PCST, CONN, BNDY, ROMA and HWID sections, in that order. */
void prime_dictbuild_grammar(prime_dictbuild_t *b, unsigned index, const void *data, size_t size);
void prime_dictbuild_free(prime_dictbuild_t *b);

/* Add an INFO line. Returns 0 on success. */
int prime_dictbuild_info(prime_dictbuild_t *b, const char *key, const char *value);

/* Add an entry. Returns 0 on success, -1 (with a message) on bad input. */
int prime_dictbuild_add(prime_dictbuild_t *b, const char *key, size_t key_len, const char *text,
                        size_t text_len, unsigned cost);

/* Phonetic: alias is accepted as a spelling of syllable. Returns 0. */
int prime_dictbuild_alias(prime_dictbuild_t *b, const char *alias, const char *syllable);

/*
 * Phonetic: turn "zhong guo" into the key the built dictionary uses (the
 * symbols U+E000 + i), given the SYLL text of a dictionary. Returns the
 * length, or 0 if a syllable is unknown or buf is too small.
 */
size_t prime_dictbuild_phonetic_key(const char *syll, size_t syll_size, const char *spelled,
                                    char *buf, size_t size);

/* Parse source text (format above). Returns 0, or -1 with a message. */
int prime_dictbuild_load(prime_dictbuild_t *b, const char *src, size_t len, const char *name);

/*
 * Build the dictionary into a malloc()ed buffer and check it with the
 * runtime reader. Returns 0, or -1 with a message.
 */
int prime_dictbuild_finish(prime_dictbuild_t *b, void **out, size_t *out_size);

/* Last error message ("" if none). */
const char *prime_dictbuild_error(const prime_dictbuild_t *b);

/* Statistics of the last finish(). */
typedef struct prime_dictbuild_stats {
    uint32_t keys, entries, dropped, alphabet, units, used_units, strings_size, syllables;
} prime_dictbuild_stats_t;
void prime_dictbuild_get_stats(const prime_dictbuild_t *b, prime_dictbuild_stats_t *st);

#ifdef __cplusplus
}
#endif

#endif
