# SPDX-License-Identifier: MPL-2.0
#
# MD4C's public callbacks do not expose block positions. Keep the submodule
# read-only and add the position hook to a generated copy of the pinned source.
set(_md4c_input "${PRIME_MD4C_DIR}/src/md4c.c")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_md4c_input}")
file(READ "${_md4c_input}" _md4c_source)
string(REPLACE "\r\n" "\n" _md4c_source "${_md4c_source}")

function(prime_md4c_replace before after)
  string(FIND "${_md4c_source}" "${before}" _match)
  if(_match EQUAL -1)
    message(FATAL_ERROR "MD4C changed at the block position hook: ${before}")
  endif()
  string(REPLACE "${before}" "${after}" _md4c_source "${_md4c_source}")
  set(_md4c_source "${_md4c_source}" PARENT_SCOPE)
endfunction()

prime_md4c_replace([=[#include "md4c.h"]=] [=[#include "md4c.h"

extern int prime_md4c_enter_block(MD_BLOCKTYPE, void*, void*, MD_OFFSET);
#define MD_ENTER_SOURCE_BLOCK(type, detail, off) \
    do { \
        ret = prime_md4c_enter_block((type), (detail), ctx->userdata, (off)); \
        if(ret != 0) goto abort; \
    } while(0)
]=])
prime_md4c_replace("    MD_BLOCK* current_block;" [=[    MD_BLOCK* current_block;
    OFF source_line;
]=])
prime_md4c_replace("    MD_SIZE n_lines;\n};\n\nstruct MD_CONTAINER_tag" [=[    MD_SIZE n_lines;
    OFF source_offset;
};

struct MD_CONTAINER_tag]=])
prime_md4c_replace("\n    line->indent = md_line_indentation(ctx, total_indent, off, &off);" [=[
    ctx->source_line = beg;
    line->indent = md_line_indentation(ctx, total_indent, off, &off);]=])
prime_md4c_replace("    block->data = line->data;\n    block->n_lines = 0;" [=[    block->data = line->data;
    block->n_lines = 0;
    block->source_offset = ctx->source_line;]=])
prime_md4c_replace("    block->n_lines = start;" [=[    block->n_lines = start;
    block->source_offset = ctx->source_line;]=])
prime_md4c_replace("        MD_ENTER_BLOCK(block->type, (void*) &det);"
                   "        MD_ENTER_SOURCE_BLOCK(block->type, (void*) &det, block->source_offset);")
prime_md4c_replace("                MD_ENTER_BLOCK(block->type, &det);"
                   "                MD_ENTER_SOURCE_BLOCK(block->type, &det, block->source_offset);")

# Reference definitions are removed before rendering. A thematic break
# extracted from their former paragraph also needs its own source offset.
prime_md4c_replace("    bool inject_hr = false;" [=[    bool inject_hr = false;
    OFF hr_source = 0;]=])
prime_md4c_replace("        inject_hr = true;\n        n++;" [=[        inject_hr = true;
        hr_source = lines[n].beg;
        n++;]=])
prime_md4c_replace("        ctx->current_block->n_lines -= n;" [=[        ctx->current_block->n_lines -= n;
        ctx->current_block->source_offset = lines[0].beg;]=])
prime_md4c_replace("        hr_block->type = MD_BLOCK_HR;" [=[        hr_block->type = MD_BLOCK_HR;
        hr_block->source_offset = hr_source;]=])

set(PRIME_MD4C_SOURCE "${CMAKE_CURRENT_BINARY_DIR}/md4c-source.c")
file(CONFIGURE OUTPUT "${PRIME_MD4C_SOURCE}" CONTENT "@_md4c_source@" @ONLY)
