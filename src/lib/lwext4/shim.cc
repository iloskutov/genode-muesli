/*
 * \brief  C runtime of the libc-free lwext4 build (port lwext4)
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * lwext4 allocates through ext4_user_malloc and friends
 * (CONFIG_USE_USER_MALLOC), backed here by the allocator set with
 * 'Lwext4::heap'. The string functions and qsort are the shim's own;
 * memcpy and memset come from the base library. A failed assertion of lwext4 is logged and
 * the component stops.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include <base/log.h>
#include <base/sleep.h>
#include <lwext4/blockdev.h>

#include <string.h>
#include <stdlib.h>
#include <assert.h>

using Genode::size_t;

static Genode::Allocator *_heap;

void Lwext4::heap(Genode::Allocator &alloc) { _heap = &alloc; }


/*
 * An allocation carries a 16-byte header with its total size: Genode's
 * allocator wants the size on 'free', the C interface does not pass it.
 */
namespace {
	struct Header { size_t total; };
	enum { OFFSET = 16 };
}


extern "C" void *ext4_user_malloc(size_t size)
{
	if (!_heap || !size) return nullptr;

	size_t const total = size + OFFSET;

	return _heap->try_alloc(total).convert<void *>(
		[&] (auto &a) {
			a.deallocate = false;
			Header *h = (Header *)a.ptr;
			h->total = total;
			return (void *)((Genode::addr_t)a.ptr + OFFSET); },
		[&] (auto) -> void * { return nullptr; });
}


extern "C" void ext4_user_free(void *ptr)
{
	if (!_heap || !ptr) return;

	void   * const base  = (void *)((Genode::addr_t)ptr - OFFSET);
	size_t   const total = ((Header *)base)->total;
	_heap->free(base, total);
}


extern "C" void *ext4_user_calloc(size_t nmemb, size_t size)
{
	size_t const n = nmemb * size;
	void * const p = ext4_user_malloc(n);
	if (p) memset(p, 0, n);
	return p;
}


extern "C" void *ext4_user_realloc(void *ptr, size_t size)
{
	if (!ptr)  return ext4_user_malloc(size);
	if (!size) { ext4_user_free(ptr); return nullptr; }

	void   * const base = (void *)((Genode::addr_t)ptr - OFFSET);
	size_t   const old  = ((Header *)base)->total - OFFSET;

	void * const np = ext4_user_malloc(size);
	if (np) {
		memcpy(np, ptr, old < size ? old : size);
		ext4_user_free(ptr);
	}
	return np;
}


extern "C" void lwext4_assert_failed(char const *file, int line)
{
	Genode::error("lwext4: assertion failed at ", file, ":", line,
	              " -- file system stopped, nothing more is written");
	Genode::sleep_forever();
}


extern "C" void *memmove(void *dst, void const *src, size_t n)
{
	char       *d = (char *)dst;
	char const *s = (char const *)src;

	if (d == s || n == 0) return dst;

	if (d < s) for (size_t i = 0; i < n; i++) d[i] = s[i];
	else       for (size_t i = n; i-- > 0; )  d[i] = s[i];

	return dst;
}


extern "C" int memcmp(void const *a, void const *b, size_t n)
{
	unsigned char const *x = (unsigned char const *)a;
	unsigned char const *y = (unsigned char const *)b;
	for (size_t i = 0; i < n; i++)
		if (x[i] != y[i]) return (int)x[i] - (int)y[i];
	return 0;
}


extern "C" size_t strlen(char const *s)
{
	size_t n = 0;
	while (s[n]) n++;
	return n;
}


extern "C" int strcmp(char const *a, char const *b)
{
	while (*a && (*a == *b)) { a++; b++; }
	return (int)(unsigned char)*a - (int)(unsigned char)*b;
}


extern "C" int strncmp(char const *a, char const *b, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		if (a[i] != b[i] || a[i] == 0)
			return (int)(unsigned char)a[i] - (int)(unsigned char)b[i];
	}
	return 0;
}


extern "C" char *strcpy(char *dst, char const *src)
{
	char *d = dst;
	while ((*d++ = *src++)) { }
	return dst;
}


extern "C" char *strncpy(char *dst, char const *src, size_t n)
{
	size_t i = 0;
	for (; i < n && src[i]; i++) dst[i] = src[i];
	for (; i < n; i++)           dst[i] = 0;
	return dst;
}


/*
 * Insertion sort without recursion. lwext4 sorts the entries of one
 * directory block when it splits it (at most a few hundred elements of
 * 8 or 12 bytes).
 */
extern "C" void qsort(void *base, size_t nmemb, size_t size,
                      int (*compar)(void const *, void const *))
{
	char *a = (char *)base;
	char  tmp[256];

	if (size > sizeof(tmp)) {
		Genode::error("lwext4: qsort element of ", size, " bytes");
		return;
	}

	for (size_t i = 1; i < nmemb; i++) {
		memcpy(tmp, a + i*size, size);
		size_t j = i;
		while (j > 0 && compar(a + (j-1)*size, tmp) > 0) {
			memcpy(a + j*size, a + (j-1)*size, size);
			j--;
		}
		memcpy(a + j*size, tmp, size);
	}
}
