/*
 * \brief  <assert.h> for the libc-free lwext4 build
 * \author Ivan Loskutov
 * \date   2026-10-01
 *
 * A failed assertion of lwext4 is reported and stops the component (shim).
 */

#ifndef _LWEXT4__ASSERT_H_
#define _LWEXT4__ASSERT_H_

#ifdef __cplusplus
extern "C" {
#endif

void lwext4_assert_failed(char const *file, int line) __attribute__((noreturn));

#ifdef __cplusplus
}
#endif

#define assert(v) ((v) ? (void)0 : lwext4_assert_failed(__FILE__, __LINE__))

#endif /* _LWEXT4__ASSERT_H_ */
