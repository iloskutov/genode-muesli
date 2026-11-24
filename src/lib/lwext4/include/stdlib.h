/*
 * \brief  Minimal <stdlib.h> for the libc-free lwext4 build
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * lwext4 is built with CONFIG_USE_USER_MALLOC: it allocates through
 * ext4_user_malloc and friends, which the shim backs with a Genode
 * allocator. No 'malloc' is declared or defined, so the library does not
 * get in the way of a libc in the same component.
 */

#ifndef _LWEXT4__STDLIB_H_
#define _LWEXT4__STDLIB_H_

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void *ext4_user_malloc (size_t size);
void *ext4_user_calloc (size_t nmemb, size_t size);
void *ext4_user_realloc(void *ptr, size_t size);
void  ext4_user_free   (void *ptr);

void  qsort(void *base, size_t nmemb, size_t size,
            int (*compar)(void const *, void const *));

#ifdef __cplusplus
}
#endif

#endif /* _LWEXT4__STDLIB_H_ */
