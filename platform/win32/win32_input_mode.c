/* SPDX-License-Identifier: MPL-2.0 */
#include "win32_input_mode.h"

uint32_t prime_win32_conversion(const prime_state_t *state, bool japanese, uint32_t previous)
{
    /* Clear the previous profile's script, width and punctuation indicators.
     * Japanese F6-F10 convert the preedit only; typing resumes in Hiragana. */
    uint32_t mode = previous & ~(PRIME_MODE_NATIVE | PRIME_MODE_KATAKANA | PRIME_MODE_FULLSHAPE |
                                 PRIME_MODE_ROMAN | PRIME_MODE_SYMBOL);
    if (!state->enabled)
        return mode;
    mode |= PRIME_MODE_NATIVE;
    if (japanese)
        mode |= PRIME_MODE_FULLSHAPE | PRIME_MODE_ROMAN;
    if (state->has_punct && !state->ascii_punct)
        mode |= PRIME_MODE_SYMBOL;
    return mode;
}

bool prime_win32_ascii_punct(const prime_state_t *state, uint32_t conversion)
{
    if (!state->has_punct || !(conversion & PRIME_MODE_NATIVE))
        return state->ascii_punct;
    return !(conversion & PRIME_MODE_SYMBOL);
}

uint32_t prime_win32_preferred_method(prime_engine_t *engine, const char *id)
{
    uint32_t preferred = prime_engine_find_method(engine, id);
    if (preferred != PRIME_METHOD_NONE && prime_engine_open_method(engine, preferred) == PRIME_OK)
        return preferred;
    for (uint32_t i = 0; i < prime_engine_method_count(engine); ++i) {
        if (i != preferred && prime_engine_open_method(engine, i) == PRIME_OK)
            return i;
    }
    return PRIME_METHOD_NONE;
}

bool prime_win32_private_scope(int scope)
{
    return scope == 31 || scope == 61 || (scope >= 63 && scope <= 66);
}
