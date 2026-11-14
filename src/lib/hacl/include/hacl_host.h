/*
 * \brief  What KaRaMeL's generated code takes from its host, for HACL*
 * \author Ivan Loskutov
 * \date   2026-11-14
 *
 * Included before every file of the library (see lib/mk/hacl.mk). The
 * functions MüesliOS uses neither allocate nor print: the allocating ones of
 * HACL* get NULL, output is dropped, an abort traps.
 */

/*
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stddef.h>
#include <stdint.h>

static inline void *hacl_no_malloc(size_t s)           { (void)s; return 0; }
static inline void *hacl_no_calloc(size_t n, size_t s) { (void)n; (void)s; return 0; }
static inline void  hacl_no_free(void *p)              { (void)p; }
static inline int   hacl_no_printf(char const *f, ...) { (void)f; return 0; }
static inline int32_t hacl_no_time(void)               { return 0; }

#define KRML_HOST_MALLOC   hacl_no_malloc
#define KRML_HOST_CALLOC   hacl_no_calloc
#define KRML_HOST_FREE     hacl_no_free
#define KRML_HOST_PRINTF   hacl_no_printf
#define KRML_HOST_EPRINTF  hacl_no_printf
#define KRML_HOST_TIME     hacl_no_time
#define KRML_HOST_EXIT(c)  __builtin_trap()
