/*
 * \brief  Minimal <string.h> for the libc-free lwext4 build
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * Only what lwext4 uses. memcpy and memset come from the base library, the
 * rest from the shim (src/lib/lwext4/shim.cc).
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
