/* SPDX-License-Identifier: MPL-2.0 */
/*
 * Markdown document model (plan.md §8.2): MD4C parses the source into a
 * tree of blocks with styled text runs. No LVGL dependency, so it is unit
 * tested on the host; prime_markdown.c turns the tree into LVGL widgets.
 *
 * Dialect: CommonMark + GitHub tables, strikethrough, task lists,
 * permissive autolinks, admonitions (> [!NOTE]) and footnotes. Raw HTML is
 * not supported and shows as text. Images show their alt text in brackets.
 *
 * Text is UTF-8. Entities are decoded, soft line breaks become a space
 * (none between two East Asian wide characters), hard breaks '\n', tabs in
 * code blocks are expanded to 4 columns.
 */
#ifndef PRIME_MD_H
#define PRIME_MD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "prime_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PRIME_MD_DOC,
    PRIME_MD_QUOTE,
    PRIME_MD_ADMONITION, /* info = type ("note", "warning", ...) */
    PRIME_MD_UL,         /* level = list nesting depth (0 = outermost) */
    PRIME_MD_OL,         /* level as UL, number = start */
    PRIME_MD_LI,         /* number = ordinal in an OL */
    PRIME_MD_HR,
    PRIME_MD_HEADING,    /* level = 1..6; text block */
    PRIME_MD_PARA,       /* text block */
    PRIME_MD_CODE,       /* text block (verbatim, no trailing '\n'); info = language */
    PRIME_MD_TABLE,      /* number = column count; children are rows */
    PRIME_MD_ROW,        /* flags: HEADER */
    PRIME_MD_CELL,       /* text block; align; flags: HEADER */
    PRIME_MD_FOOTNOTES,  /* the referenced footnote definitions, at the end */
    PRIME_MD_FOOTNOTE,   /* number = footnote id */
    PRIME_MD_KIND_COUNT
} prime_md_kind_t;

/* Node flags. */
#define PRIME_MD_F_TIGHT 0x01   /* UL / OL: no space between items */
#define PRIME_MD_F_TASK 0x02    /* LI: task list item */
#define PRIME_MD_F_CHECKED 0x04 /* LI: [x] */
#define PRIME_MD_F_HEADER 0x08  /* ROW / CELL in the table head */

/* Cell alignment. */
#define PRIME_MD_ALIGN_DEFAULT 0
#define PRIME_MD_ALIGN_LEFT 1
#define PRIME_MD_ALIGN_CENTER 2
#define PRIME_MD_ALIGN_RIGHT 3

/* Run styles (bits). */
#define PRIME_MD_S_EM 0x01
#define PRIME_MD_S_STRONG 0x02
#define PRIME_MD_S_CODE 0x04   /* code span */
#define PRIME_MD_S_LINK 0x08
#define PRIME_MD_S_DEL 0x10
#define PRIME_MD_S_IMAGE 0x20  /* image alt text and its brackets */
#define PRIME_MD_S_NOTE 0x40   /* footnote reference "[1]" */

/* Nodes deeper than this are attached to the deepest allowed container,
 * which keeps widget nesting (and recursion) bounded. */
#define PRIME_MD_MAX_DEPTH 16

#define PRIME_MD_NONE UINT32_MAX

typedef struct prime_md_run {
    uint32_t text; /* offset into doc->text */
    uint32_t len;
    uint32_t style;
} prime_md_run_t;

typedef struct prime_md_node {
    uint8_t kind;
    uint8_t level;
    uint8_t align;
    uint8_t flags;
    uint32_t number;
    uint32_t first_child, next; /* node indices, PRIME_MD_NONE = none */
    uint32_t run, nrun;         /* text blocks: runs[run .. run + nrun) */
    uint32_t info, info_len;    /* offset / length in doc->text */
    uint32_t src;               /* source offset of the first text, PRIME_MD_NONE if none */
} prime_md_node_t;

typedef struct prime_md_doc {
    prime_md_node_t *nodes; /* nodes[0] is the PRIME_MD_DOC root */
    uint32_t nnode, node_cap;
    prime_md_run_t *runs;
    uint32_t nrun, run_cap;
    char *text;
    uint32_t text_len, text_cap;
} prime_md_doc_t;

/*
 * Parse src[0..len) into doc (initialize it with {0} or prime_md_free()).
 * On failure (PRIME_E_NOMEM, PRIME_E_INVALID for > 4 GB) doc is empty.
 */
prime_status_t prime_md_parse(prime_md_doc_t *doc, const char *src, size_t len);
void prime_md_free(prime_md_doc_t *doc);

/* Same rendering (structure, attributes and text; source offsets ignored). */
bool prime_md_equal(const prime_md_doc_t *a, uint32_t na, const prime_md_doc_t *b, uint32_t nb);

/* Number of top-level blocks (children of the root). */
uint32_t prime_md_block_count(const prime_md_doc_t *doc);

/*
 * Text dump for tests and debugging, one node per line:
 *   "H1 Title|[b]bold" (runs separated by '|', style letters in brackets:
 *   i em, b strong, c code, a link, s strike, g image, n note).
 * Returns the full length; writes at most size - 1 bytes plus NUL.
 */
size_t prime_md_dump(const prime_md_doc_t *doc, char *buf, size_t size);

/* East Asian wide or fullwidth code point (UAX #11 W / F, approximated). */
bool prime_md_is_wide(uint32_t cp);

#ifdef __cplusplus
}
#endif

#endif
