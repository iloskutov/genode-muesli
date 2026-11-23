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
#include "Hacl_Hash_SHA2.h"
#include "Hacl_Bignum32.h"
#include "internal/Hacl_Streaming_Types.h"
#include <hacl/hacl.h>
#include <stddef.h>

/* the state of the streaming hash is laid out as <hacl/hacl.h> says */
_Static_assert(offsetof(Hacl_Streaming_MD_state_32, block_state) == 0
            && offsetof(Hacl_Streaming_MD_state_32, buf)         == sizeof(void *)
            && offsetof(Hacl_Streaming_MD_state_32, total_len)   == 2*sizeof(void *)
            && sizeof(Hacl_Streaming_MD_state_32) == 2*sizeof(void *) + 8,
               "Hacl_Streaming_MD_state_32 differs from <hacl/hacl.h>");
