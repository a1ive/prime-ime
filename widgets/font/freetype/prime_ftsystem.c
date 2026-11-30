/* SPDX-License-Identifier: MPL-2.0 */
/*
 * FreeType system interface for PRIME, in place of src/base/ftsystem.c
 * (which needs stdio). PRIME opens faces only from streams it provides
 * (FT_OPEN_STREAM, widgets/font/prime_ftfont.c) and creates the library
 * with its own FT_Memory, so:
 *
 *   - FT_New_Memory() / FT_Done_Memory() are only reached through
 *     FT_Init_FreeType() and use the C library heap;
 *   - FT_Stream_Open() (file path names) is not supported.
 */
#include <ft2build.h>
#include FT_CONFIG_CONFIG_H
#include <freetype/internal/ftdebug.h>
#include <freetype/internal/ftstream.h>
#include <freetype/ftsystem.h>
#include <freetype/fterrors.h>
#include <freetype/fttypes.h>

#include <stdlib.h>

static void *ft_alloc(FT_Memory memory, long size)
{
    (void)memory;
    return malloc((size_t)size);
}

static void *ft_realloc(FT_Memory memory, long cur_size, long new_size, void *block)
{
    (void)memory;
    (void)cur_size;
    return realloc(block, (size_t)new_size);
}

static void ft_free(FT_Memory memory, void *block)
{
    (void)memory;
    free(block);
}

FT_BASE_DEF(FT_Error)
FT_Stream_Open(FT_Stream stream, const char *filepathname)
{
    (void)filepathname;
    if (!stream)
        return FT_THROW(Invalid_Stream_Handle);
    return FT_THROW(Cannot_Open_Resource);
}

FT_BASE_DEF(FT_Memory)
FT_New_Memory(void)
{
    FT_Memory memory = malloc(sizeof(*memory));
    if (memory) {
        memory->user = NULL;
        memory->alloc = ft_alloc;
        memory->realloc = ft_realloc;
        memory->free = ft_free;
    }
    return memory;
}

FT_BASE_DEF(void)
FT_Done_Memory(FT_Memory memory)
{
    free(memory);
}
