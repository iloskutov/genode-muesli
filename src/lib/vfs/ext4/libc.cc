/*
 * \brief  C-library functions lwext4 calls
 * \author Ivan Loskutov
 * \date   2026-05-30
 *
 * The plug-in keeps the C library out of the VFS server (a plug-in may link
 * it, 'vfs_legacy_oss' does, but it brings its own initialisation along).
 * lwext4 is compiled with its calls renamed to 'lwext4_<name>'
 * (lib/mk/vfs_ext4.mk), so these definitions never clash with a C library
 * another plug-in of the same VFS brings.
 * memcpy and memset come from the base library.
 */

/*
 * SPDX-License-Identifier: MIT
 */

/* Genode includes */
#include <base/allocator.h>
#include <base/log.h>
#include <util/string.h>

/* local includes */
#include "lwext4.h"

using Genode::size_t;

static Genode::Allocator *_alloc = nullptr;

void Lwext4::libc_alloc(Genode::Allocator &alloc) { _alloc = &alloc; }


/*
 * Each allocation starts with a header of 16 bytes, which keeps the payload
 * aligned to 16 bytes and holds the size Genode's 'free' needs.
 */
namespace { enum { HEADER = 16 }; }


extern "C" void *lwext4_malloc(size_t size)
{
	if (!_alloc || !size) return nullptr;

	size_t const total = size + HEADER;

	return _alloc->try_alloc(total).convert<void *>(
		[&] (auto &a) {
			a.deallocate = false;
			*(size_t *)a.ptr = total;
			return (void *)((char *)a.ptr + HEADER); },
		[&] (auto) -> void * { return nullptr; });
}


extern "C" void lwext4_free(void *ptr)
{
	if (!_alloc || !ptr) return;

	void * const base = (char *)ptr - HEADER;
	_alloc->free(base, *(size_t *)base);
}


extern "C" void *lwext4_calloc(size_t nmemb, size_t size)
{
	size_t const n = nmemb * size;
	if (size && n / size != nmemb) return nullptr;

	void * const p = lwext4_malloc(n);
	if (p) Genode::bzero(p, n);
	return p;
}


extern "C" void *lwext4_realloc(void *ptr, size_t size)
{
	if (!ptr)  return lwext4_malloc(size);
	if (!size) { lwext4_free(ptr); return nullptr; }

	size_t const old = *(size_t *)((char *)ptr - HEADER) - HEADER;

	void * const p = lwext4_malloc(size);
	if (p) {
		Genode::memcpy(p, ptr, Genode::min(old, size));
		lwext4_free(ptr);
	}
	return p;
}


extern "C" void *lwext4_memmove(void *dst, void const *src, size_t n)
{
	return Genode::memmove(dst, src, n);
}


extern "C" int lwext4_memcmp(void const *a, void const *b, size_t n)
{
	unsigned char const *x = (unsigned char const *)a;
	unsigned char const *y = (unsigned char const *)b;
	for (size_t i = 0; i < n; i++)
		if (x[i] != y[i]) return (int)x[i] - (int)y[i];
	return 0;
}


extern "C" size_t lwext4_strlen(char const *s)
{
	return Genode::strlen(s);
}


extern "C" int lwext4_strcmp(char const *a, char const *b)
{
	while (*a && *a == *b) { a++; b++; }
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}


extern "C" int lwext4_strncmp(char const *a, char const *b, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (a[i] != b[i] || !a[i])
			return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
	return 0;
}


extern "C" char *lwext4_strcpy(char *dst, char const *src)
{
	char *d = dst;
	while ((*d++ = *src++)) { }
	return dst;
}


extern "C" char *lwext4_strncpy(char *dst, char const *src, size_t n)
{
	size_t i = 0;
	for (; i < n && src[i]; i++) dst[i] = src[i];
	for (; i < n; i++)           dst[i] = 0;
	return dst;
}


/* insertion sort, lwext4 sorts only a few small elements */
extern "C" void lwext4_qsort(void *base, size_t nmemb, size_t size,
                             int (*compar)(void const *, void const *))
{
	char * const a = (char *)base;
	char         tmp[256];

	if (size > sizeof(tmp)) {
		Genode::error("lwext4: qsort of elements larger than ", sizeof(tmp), " bytes");
		return;
	}

	for (size_t i = 1; i < nmemb; i++) {
		Genode::memcpy(tmp, a + i*size, size);
		size_t j = i;
		for (; j > 0 && compar(a + (j-1)*size, tmp) > 0; j--)
			Genode::memcpy(a + j*size, a + (j-1)*size, size);
		Genode::memcpy(a + j*size, tmp, size);
	}
}
