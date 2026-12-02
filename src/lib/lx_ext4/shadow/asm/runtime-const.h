/*
 * \brief  Runtime constants as plain variables (asm-generic)
 * \author Ivan Loskutov
 * \date   2026-12-02
 *
 * arm64 patches the dentry hash's shift and table address into the code
 * at boot (arch/arm64/include/asm/runtime-const.h), a component's code is
 * read-only. The generic version reads the variables.
 */

/*
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <asm-generic/runtime-const.h>
