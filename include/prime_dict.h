/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * Read-only access to a *.dict file held in memory (format:
 * prime_dict_format.h). prime_dict_open() checks the header, the section
 * table, every offset and index; queries bounds-check every trie access, so
 * a corrupt or truncated file cannot cause out-of-range reads.
 *
 * The dictionary does not copy or own the data: it must stay valid (and be
 * at least 4-byte aligned) while the prime_dict_t is used.
 */
#ifndef PRIME_DICT_H
#define PRIME_DICT_H

#include "prime_types.h"
#include "prime_dict_format.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PRIME_DICT_NODE_NONE 0xffffffffu
#define PRIME_DICT_ROOT 0u

/* prime_dict_open() flags */
#define PRIME_DICT_OPEN_VERIFY_CHECKSUM 0x0001u

typedef struct prime_dict {
    const uint8_t *data;
    size_t size;
    uint32_t kind;
    uint32_t key_count;
    uint32_t max_key_len;
    const uint32_t *alphabet;
    uint32_t alphabet_count;
    const prime_dict_da_unit_t *units;
    uint32_t unit_count;
    const void *links;   /* prime_dict_link8_t or prime_dict_link16_t [unit_count] */
    uint32_t link_size;  /* 2 or 4 */
    const uint32_t *key_index;
    const uint8_t *entries;
    uint32_t entry_count;
    uint32_t entry_stride;
    const char *strings;
    uint32_t strings_size;
    const char *info;
    uint32_t info_size;
    const char *syllables;    /* SYLL text (phonetic), validated; NULL if absent */
    uint32_t syllables_size;
    uint32_t pos_count, connection_width;
    const uint16_t *penalties;
    const uint8_t *connections, *boundaries;
    const char *romaji, *halfwidth;
    uint32_t romaji_size, halfwidth_size;
    uint16_t ascii_label[128]; /* label of ASCII symbols, 0 = not in alphabet */
} prime_dict_t;

typedef struct prime_dict_entry_view {
    const char *text;
    size_t text_len;
    uint16_t cost;
    uint8_t flags;
    prime_dict_pos_t pos; /* zero for methods without POS data */
} prime_dict_entry_view_t;

/* CRC-32 (IEEE 802.3), continuing from crc (start with 0). */
uint32_t prime_crc32(uint32_t crc, const void *data, size_t len);

/* Check and open. Returns PRIME_E_FORMAT for anything malformed. */
prime_status_t prime_dict_open(prime_dict_t *d, const void *data, size_t size, unsigned flags);

/* Trie label of a key symbol (code point); 0 if not in the alphabet. */
uint32_t prime_dict_label(const prime_dict_t *d, uint32_t symbol);

/* Symbol (code point) of a label 1..alphabet_count; 0 otherwise. */
uint32_t prime_dict_symbol(const prime_dict_t *d, uint32_t label);

/* Child of node for a key symbol, or PRIME_DICT_NODE_NONE. */
uint32_t prime_dict_step(const prime_dict_t *d, uint32_t node, uint32_t symbol);

/* Child of node for a label 1..alphabet_count, or PRIME_DICT_NODE_NONE. */
uint32_t prime_dict_step_label(const prime_dict_t *d, uint32_t node, uint32_t label);

/*
 * Children of a node in ascending label order, following the LINK chains
 * (the terminal child, label 0, is not listed):
 *
 *   prime_dict_iter_t it;
 *   prime_dict_iter_init(d, &it, node);
 *   while (prime_dict_iter_next(d, &it, &label, &child)) ...
 *
 * A corrupt chain ends the iteration.
 */
typedef struct prime_dict_iter {
    uint32_t node;
    uint32_t next; /* next label + 1, 0 = done */
} prime_dict_iter_t;
void prime_dict_iter_init(const prime_dict_t *d, prime_dict_iter_t *it, uint32_t node);
bool prime_dict_iter_next(const prime_dict_t *d, prime_dict_iter_t *it, uint32_t *label,
                          uint32_t *child);

/* Walk a UTF-8 key from node. Returns the node reached or NODE_NONE. */
uint32_t prime_dict_walk(const prime_dict_t *d, uint32_t node, const char *key, size_t len);

/* If a key ends at node, store its index and return true. */
bool prime_dict_node_key(const prime_dict_t *d, uint32_t node, uint32_t *key_index);

/* Exact lookup of a UTF-8 key. */
bool prime_dict_lookup(const prime_dict_t *d, const char *key, size_t len, uint32_t *key_index);

/* Entries of a key: stores the first entry index, returns the count. */
uint32_t prime_dict_key_entries(const prime_dict_t *d, uint32_t key_index, uint32_t *first);

/* Entry i (0 <= i < entry_count). */
bool prime_dict_entry(const prime_dict_t *d, uint32_t index, prime_dict_entry_view_t *out);

/* Japanese segment break after left_rid and before right_lid. */
bool prime_dict_is_boundary(const prime_dict_t *d, unsigned left_rid, unsigned right_lid);

/*
 * Visit every key at or below node in lexicographic order. depth is the
 * number of symbols the key has beyond node; key_node is the node where the
 * key ends (use prime_dict_node_path() to spell it). Return false from the
 * callback to stop. Returns false if stopped.
 */
typedef bool (*prime_dict_visit_cb)(void *user, uint32_t key_index, uint32_t key_node,
                                    uint32_t depth);
bool prime_dict_predict(const prime_dict_t *d, uint32_t node, prime_dict_visit_cb cb, void *user);

/*
 * Spell the path from the root to node as UTF-8 into buf (NUL-terminated
 * when size > 0). Returns the length, or 0 for the root or an invalid node.
 * If the path does not fit, returns 0 and buf is empty.
 */
size_t prime_dict_node_path(const prime_dict_t *d, uint32_t node, char *buf, size_t size);

/*
 * Spelling of syllable label (1..alphabet_count) of a phonetic dictionary:
 * the line of SYLL ("lve lue": spelling and alternatives, no newline).
 */
bool prime_dict_syllable(const prime_dict_t *d, uint32_t label, const char **line, size_t *len);

/* Value of an INFO line ("license"), not NUL-terminated. False if absent. */
bool prime_dict_info(const prime_dict_t *d, const char *name, const char **value, size_t *len);

#ifdef __cplusplus
}
#endif

#endif
