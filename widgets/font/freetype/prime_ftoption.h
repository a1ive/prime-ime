/* SPDX-License-Identifier: MPL-2.0 */
/*
 * FreeType options for PRIME (FT_CONFIG_OPTIONS_H, set by cmake/freetype.cmake).
 * Upstream defaults, minus everything that needs a hosted C library or
 * modules we do not build: no zlib / LZW (so no WOFF or compressed fonts),
 * no Mac resource forks, no environment variables, no SVG glyphs.
 */
#ifndef PRIME_FTOPTION_H
#define PRIME_FTOPTION_H

#include <freetype/config/ftoption.h>

#undef FT_CONFIG_OPTION_ENVIRONMENT_PROPERTIES
#undef FT_CONFIG_OPTION_USE_LZW
#undef FT_CONFIG_OPTION_USE_ZLIB
#undef FT_CONFIG_OPTION_MAC_FONTS
#undef FT_CONFIG_OPTION_GUESSING_EMBEDDED_RFORK
#undef FT_CONFIG_OPTION_INCREMENTAL
#undef FT_CONFIG_OPTION_SVG
#undef FT_CONFIG_OPTION_ADOBE_GLYPH_LIST

#endif
