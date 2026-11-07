/*
 * \brief  <stdlib.h> for lwext4, which is built without a C library
 * \author Ivan Loskutov
 * \date   2026-05-30
 *
 * The functions come from libc.cc.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#ifndef _LWEXT4__STDLIB_H_
#define _LWEXT4__STDLIB_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *malloc (size_t size);
void *calloc (size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void  free   (void *ptr);

void  qsort(void *base, size_t nmemb, size_t size,
            int (*compar)(void const *, void const *));

#ifdef __cplusplus
}
#endif

#endif /* _LWEXT4__STDLIB_H_ */
