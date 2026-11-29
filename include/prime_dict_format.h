/* SPDX-License-Identifier: BSD-2-Clause */
/*
 * *.dict: PRIME binary dictionary format (plan.md §5.2).
 *
 * Shared by the runtime (core/dictionary.c) and the host builder
 * (tools/dicttool). The file is loaded into memory as-is and queried in
 * place: all integers are little-endian, all offsets are relative to the
 * start of the file, and every section is 8-byte aligned.
 *
 *   header          64 bytes (prime_dict_header_t)
 *   section table   section_count * 16 bytes (prime_dict_section_t)
 *   sections        in any order
 *
 * Sections:
 *
 *   INFO  UTF-8 text, "key=value\n" lines: name, source, version, license,
 *         generator... (informational; plan.md §5.3).
 *   ALPH  uint32[count]: the key alphabet, code points sorted ascending.
 *         Key symbol alphabet[i] has trie label i + 1; label 0 ends a key.
 *   TRIE  prime_dict_da_unit_t[count]: double-array trie over labels.
 *         Unit 0 is the root. Node t is the child of node s with label l
 *         iff t == base[s] + l, t != 0 and check[t] == s. Unused units have
 *         check == PRIME_DICT_DA_FREE. The child with label 0 is a terminal:
 *         its base is the key index.
 *   LINK  child / sibling links, one pair per TRIE unit, so that the
 *         children of a node can be listed without probing every label:
 *         `first` is the smallest child label of the unit + 1, `next` is
 *         the next larger label among the unit's siblings + 1; 0 means
 *         none. uint8 pairs (prime_dict_link8_t) when the alphabet has at
 *         most PRIME_DICT_LINK8_MAX_ALPHABET symbols, else uint16 pairs
 *         (prime_dict_link16_t); the element size is size / count.
 *   KIDX  uint32[key_count + 1]: the entries of key k are
 *         [kidx[k], kidx[k + 1]); kidx[0] == 0 and kidx[key_count] ==
 *         entry count. Keys are numbered in lexicographic label order.
 *   ENTR  entries, `size / count` bytes each (at least
 *         sizeof(prime_dict_entry_t); dictionary kinds may append fields).
 *         Within a key, entries are sorted by cost, best first.
 *   STRS  UTF-8 text referenced by the entries (not NUL-terminated).
 *   SYLL  phonetic dictionaries only (and required there): the syllable
 *         inventory, ASCII text with one line per alphabet symbol in label
 *         order, each ending with '\n'. A line is the syllable's spelling
 *         followed by alternative spellings (accepted corrections such as
 *         "lve lue"), separated by single spaces. Spellings are 1 to
 *         PRIME_DICT_MAX_SPELLING bytes of printable ASCII other than
 *         space and '\''. The first spellings of the lines are strictly
 *         ascending (byte order), so the syllables sharing a prefix have
 *         consecutive labels. The builder uses U+E000 + i as the symbol of
 *         syllable i; readers must use the labels, not the symbols.
 *
 * The checksum is the CRC-32 (IEEE) of the whole file with the checksum
 * field taken as zero.
 */
#ifndef PRIME_DICT_FORMAT_H
#define PRIME_DICT_FORMAT_H

#include <stdint.h>

#define PRIME_DICT_MAGIC "PRIMEDIC"
#define PRIME_DICT_MAGIC_LEN 8
#define PRIME_DICT_VERSION 4
#define PRIME_DICT_HEADER_SIZE 64
#define PRIME_DICT_SECTION_SIZE 16
#define PRIME_DICT_BYTE_ORDER 0x01020304u
#define PRIME_DICT_ALIGN 8

/* Longest key, in symbols. */
#define PRIME_DICT_MAX_KEY_LEN 64
/* Longest entry text, in bytes. */
#define PRIME_DICT_MAX_TEXT_LEN 255
/* Largest alphabet (labels 1..65534, so that label + 1 fits in a LINK). */
#define PRIME_DICT_MAX_ALPHABET 65534u
/* Longest syllable spelling (SYLL). */
#define PRIME_DICT_MAX_SPELLING 15
/* First symbol of a phonetic dictionary's alphabet (as built). */
#define PRIME_DICT_SYLLABLE_BASE 0xe000u
/* Largest alphabet with 8-bit LINK pairs. */
#define PRIME_DICT_LINK8_MAX_ALPHABET 254u

#define PRIME_DICT_DA_FREE 0xffffffffu

/* prime_dict_header_t.kind */
#define PRIME_DICT_KIND_TABLE 1u    /* code -> text (Wubi, Cangjie...) */
#define PRIME_DICT_KIND_PHONETIC 2u /* syllables -> text (Pinyin...), has SYLL */
#define PRIME_DICT_KIND_JAPANESE 3u /* reading -> text, cost and POS IDs */

#define PRIME_DICT_FOURCC(a, b, c, d)                                                  \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define PRIME_DICT_SEC_INFO PRIME_DICT_FOURCC('I', 'N', 'F', 'O')
#define PRIME_DICT_SEC_ALPH PRIME_DICT_FOURCC('A', 'L', 'P', 'H')
#define PRIME_DICT_SEC_TRIE PRIME_DICT_FOURCC('T', 'R', 'I', 'E')
#define PRIME_DICT_SEC_LINK PRIME_DICT_FOURCC('L', 'I', 'N', 'K')
#define PRIME_DICT_SEC_KIDX PRIME_DICT_FOURCC('K', 'I', 'D', 'X')
#define PRIME_DICT_SEC_ENTR PRIME_DICT_FOURCC('E', 'N', 'T', 'R')
#define PRIME_DICT_SEC_STRS PRIME_DICT_FOURCC('S', 'T', 'R', 'S')
#define PRIME_DICT_SEC_SYLL PRIME_DICT_FOURCC('S', 'Y', 'L', 'L')

/* Japanese grammar. PCST has one pair of uint16 prefix/suffix costs per POS.
 * CONN is a row-major [rid][lid] square of uint16 costs or quantized bytes.
 * BNDY has one row per rid, one bit per lid (LSB first, byte-padded rows).
 * ROMA and HWID are UTF-8 TSV rules: key, replacement, optional carry suffix.
 * Each rule ends in LF. The carry must be a proper suffix of the key.
 * Japanese ENTR appends two uint16 POS IDs (lid, rid) to each entry. */
#define PRIME_DICT_SEC_PCST PRIME_DICT_FOURCC('P', 'C', 'S', 'T')
#define PRIME_DICT_SEC_CONN PRIME_DICT_FOURCC('C', 'O', 'N', 'N')
#define PRIME_DICT_SEC_BNDY PRIME_DICT_FOURCC('B', 'N', 'D', 'Y')
#define PRIME_DICT_SEC_ROMA PRIME_DICT_FOURCC('R', 'O', 'M', 'A')
#define PRIME_DICT_SEC_HWID PRIME_DICT_FOURCC('H', 'W', 'I', 'D')
#define PRIME_DICT_COST_STEP 128
#define PRIME_DICT_COST_INVALID 30000

typedef struct prime_dict_pos {
    uint16_t lid, rid;
} prime_dict_pos_t;

typedef struct prime_dict_header {
    char magic[PRIME_DICT_MAGIC_LEN]; /* "PRIMEDIC" */
    uint16_t version;                 /* PRIME_DICT_VERSION */
    uint16_t header_size;             /* PRIME_DICT_HEADER_SIZE */
    uint32_t byte_order;              /* PRIME_DICT_BYTE_ORDER as written */
    uint32_t file_size;
    uint32_t checksum;
    uint32_t kind;                    /* PRIME_DICT_KIND_* */
    uint32_t flags;                   /* reserved, 0 */
    uint32_t section_count;
    uint32_t section_offset;
    uint32_t key_count;
    uint32_t max_key_len;             /* longest key, in symbols */
    uint8_t reserved[16];
} prime_dict_header_t;

typedef struct prime_dict_section {
    uint32_t id;     /* PRIME_DICT_SEC_* */
    uint32_t offset; /* multiple of PRIME_DICT_ALIGN */
    uint32_t size;   /* bytes */
    uint32_t count;  /* elements (0 for INFO / STRS) */
} prime_dict_section_t;

typedef struct prime_dict_da_unit {
    int32_t base;
    uint32_t check;
} prime_dict_da_unit_t;

typedef struct prime_dict_link8 {
    uint8_t first; /* smallest child label + 1, 0 = no children */
    uint8_t next;  /* next sibling label + 1, 0 = last sibling */
} prime_dict_link8_t;

typedef struct prime_dict_link16 {
    uint16_t first;
    uint16_t next;
} prime_dict_link16_t;

typedef struct prime_dict_entry {
    uint32_t text;    /* offset into STRS */
    uint16_t cost;    /* lower is better; ~500 * -ln(p) */
    uint8_t text_len; /* bytes, 1..PRIME_DICT_MAX_TEXT_LEN */
    uint8_t flags;    /* reserved, 0 */
} prime_dict_entry_t;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(prime_dict_header_t) == PRIME_DICT_HEADER_SIZE, "header size");
_Static_assert(sizeof(prime_dict_section_t) == PRIME_DICT_SECTION_SIZE, "section size");
_Static_assert(sizeof(prime_dict_da_unit_t) == 8, "unit size");
_Static_assert(sizeof(prime_dict_entry_t) == 8, "entry size");
_Static_assert(sizeof(prime_dict_link8_t) == 2, "link8 size");
_Static_assert(sizeof(prime_dict_link16_t) == 4, "link16 size");
#endif

#endif
