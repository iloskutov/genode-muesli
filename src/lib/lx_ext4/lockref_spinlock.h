/*
 * \brief  lib/lockref.c with its spinlock path, not arm64's cmpxchg one
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * The cmpxchg path needs arch_spin_value_unlocked, which the spinlocks of
 * lx_emul lack. With lx_kit's cooperative scheduler the lock is never
 * contended, the spinlock path is as fast. The layout of struct lockref is
 * the same (lock and count), only its alignment differs, which lockref.c
 * does not see.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#undef CONFIG_ARCH_USE_CMPXCHG_LOCKREF
