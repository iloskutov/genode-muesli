#
# The parts of HACL* (port 'hacl') that MüesliOS uses, the declarations in
# <hacl/hacl.h>: MD5, SHA-256 and the bignum arithmetic
#
# The code is C99 that needs only memcpy and memset from the C library, which
# ld.lib.so provides. The headers of 'include' stand in for the C library's
# ones, so the library links into components with and without libc;
# 'hacl_host.h' gives KaRaMeL's code its host functions.
#

HACL_DIR := $(call select_from_ports,hacl)/src/lib/hacl

SRC_C := Hacl_Hash_MD5.c Hacl_Hash_SHA2.c Hacl_Bignum.c Hacl_Bignum32.c check.c

INC_DIR += $(REP_DIR)/src/lib/hacl/include
INC_DIR += $(HACL_DIR) $(HACL_DIR)/karamel/include $(HACL_DIR)/karamel/krmllib/dist/minimal

CC_OPT += -include $(REP_DIR)/src/lib/hacl/include/hacl_host.h

vpath %.c       $(HACL_DIR)
vpath check.c   $(REP_DIR)/src/lib/hacl

CC_CXX_WARN_STRICT =
