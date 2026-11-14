/*
 * \brief  Check of <hacl/hacl.h> against the headers of HACL*
 * \author Ivan Loskutov
 * \date   2026-11-14
 *
 * A declaration of <hacl/hacl.h> that differs from HACL*'s own is a
 * conflicting declaration here, so the build fails.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#include "Hacl_Hash_MD5.h"
#include "Hacl_Bignum32.h"
#include <hacl/hacl.h>
