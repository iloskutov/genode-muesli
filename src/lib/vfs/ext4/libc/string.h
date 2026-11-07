/*
 * \brief  <string.h> for lwext4, which is built without a C library
 * \author Ivan Loskutov
 * \date   2026-05-30
 *
 * memcpy and memset come from the base library, the others from libc.cc.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _LWEXT4__STRING_H_
#define _LWEXT4__STRING_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void  *memcpy (void *dst, void const *src, size_t n);
void  *memset (void *dst, int c, size_t n);
void  *memmove(void *dst, void const *src, size_t n);
int    memcmp (void const *a, void const *b, size_t n);
size_t strlen (char const *s);
int    strcmp (char const *a, char const *b);
int    strncmp(char const *a, char const *b, size_t n);
char  *strcpy (char *dst, char const *src);
char  *strncpy(char *dst, char const *src, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* _LWEXT4__STRING_H_ */
