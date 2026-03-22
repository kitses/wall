/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Adapted from curl, copyright Daniel Stenberg.
 * Original File: https://github.com/curl/curl/blob/master/lib/curlx/strcopy.c
 */

#ifndef STRCOPY_H
#define STRCOPY_H

#include <stddef.h>
#include <string.h>

static inline void str_copy(char *dest, size_t dest_size, const char *src,
                            size_t src_len) {
  if (src_len < dest_size) {
    memcpy(dest, src, src_len);
    dest[src_len] = 0;
  } else if (dest_size != 0) {
    dest[0] = 0;
  }
}

#endif // STRCOPY_H
