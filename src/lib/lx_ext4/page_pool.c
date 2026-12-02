/*
 * \brief  Pool of the pages of the page cache
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * lx_emul allocates each page with Lx_kit's allocator: an AVL allocation,
 * cleared, and, every 256 KiB, a new RAM dataspace with its page structs.
 * The page cache allocates and frees a page for every 4 KiB read or written
 * first, so a pool serves the folios of order 0: it takes chunks of 4 MiB
 * from lx_emul, keeps freed pages in a list, and clears a page only for
 * __GFP_ZERO. Its memory is not given back, the reclaim of lx_ext4.c keeps
 * the page cache below half of the RAM.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/mm.h>
#include <linux/highmem.h>
#include <lx_emul/alloc.h>
#include <lx_emul/page_virt.h>

#include "lx_ext4_internal.h"

enum { CHUNK_PAGES = 1024, MAX_CHUNKS = 1024 };

static LIST_HEAD(free_list);
static unsigned long chunks[MAX_CHUNKS];
static unsigned      nr_chunks;


static bool pool_page(struct page *page)
{
	unsigned long const addr = (unsigned long)page_address(page);
	unsigned i;

	for (i = 0; i < nr_chunks; i++)
		if (addr - chunks[i] < CHUNK_PAGES*PAGE_SIZE)
			return true;
	return false;
}


static bool refill(void)
{
	char    *chunk;
	unsigned i;

	if (nr_chunks == MAX_CHUNKS)
		return false;

	chunk = lx_emul_mem_alloc_aligned(CHUNK_PAGES*PAGE_SIZE, PAGE_SIZE);
	if (!chunk)
		return false;

	chunks[nr_chunks++] = (unsigned long)chunk;

	for (i = 0; i < CHUNK_PAGES; i++)
		list_add_tail(&lx_emul_virt_to_page(chunk + i*PAGE_SIZE)->lru, &free_list);

	return true;
}


struct page *lx_ext4_pool_alloc(gfp_t gfp)
{
	struct page *page;

	if (list_empty(&free_list) && !refill())
		return NULL;

	page = list_first_entry(&free_list, struct page, lru);
	list_del(&page->lru);

	/* 'lru' shares its first word with 'compound_head' */
	page->lru.next = NULL;
	page->lru.prev = NULL;
	init_page_count(page);

	if (gfp & __GFP_ZERO)
		clear_page(page_address(page));

	return page;
}


/*
 * Every free of a page-cache folio ends here (folio_put)
 */
void __real___folio_put(struct folio *folio);

void __wrap___folio_put(struct folio *folio)
{
	struct page *page = &folio->page;

	if (folio_test_large(folio) || !pool_page(page)) {
		__real___folio_put(folio);
		return;
	}

	set_page_count(page, 0);
	list_add(&page->lru, &free_list);
}
