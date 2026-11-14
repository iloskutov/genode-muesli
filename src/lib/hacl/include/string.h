/*
 * \brief  Stand-in for the C library's <string.h>, for HACL* (see lib/mk/hacl.mk)
 * \author Ivan Loskutov
 * \date   2026-11-14
 */

/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stddef.h>

void *memcpy(void *dst, void const *src, size_t n);
void *memset(void *dst, int c, size_t n);
