/*
 * \brief  Minimal <inttypes.h> for the libc-free lwext4 build
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * Format macros of the debug strings, which are compiled out. AArch64 is
 * LP64.
 */

#ifndef _LWEXT4__INTTYPES_H_
#define _LWEXT4__INTTYPES_H_

#include <stdint.h>

#define PRId8  "d"
#define PRIu8  "u"
#define PRIx8  "x"
#define PRId16 "d"
#define PRIu16 "u"
#define PRIx16 "x"
#define PRId32 "d"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRId64 "ld"
#define PRIu64 "lu"
#define PRIx64 "lx"

#endif /* _LWEXT4__INTTYPES_H_ */
