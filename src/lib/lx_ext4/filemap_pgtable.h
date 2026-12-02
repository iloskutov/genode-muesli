/*
 * \brief  Page-table helpers that mm/filemap.c needs and lx_emul's shadow
 *         linux/pgtable.h omits (the generic ones of linux/pgtable.h)
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * Forced into mm/filemap.c only (lib/mk/lx_ext4.inc). The page cache of the
 * port never maps a file into an address space, the paths that use these
 * are not reached.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#ifndef _LX_EXT4__FILEMAP_PGTABLE_H_
#define _LX_EXT4__FILEMAP_PGTABLE_H_

#include <linux/pgtable.h>

static inline unsigned int exec_folio_order(void) { return 0; }

static inline pte_t ptep_get_lockless(pte_t *ptep) { return __ptep_get(ptep); }

#endif /* _LX_EXT4__FILEMAP_PGTABLE_H_ */
