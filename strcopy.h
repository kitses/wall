/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from curl, copyright Daniel Stenberg.
 * Original File: https://github.com/curl/curl/blob/master/lib/curlx/strcopy.c
 */

#ifndef STRCOPY_H
#define STRCOPY_H

#include <stddef.h>
#include <string.h>

static inline void strCopy(char *Dest, size_t DSize, const char *Src, size_t SLen)
{
    if (SLen < DSize)
    {
        memcpy(Dest, Src, SLen);
        Dest[SLen] = 0;
    }
    else if (DSize != 0)
    {
        Dest[0] = 0;
    }
}

#endif // STRCOPY_H
