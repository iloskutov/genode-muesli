#
# lwext4 (upstream master of 2022 + src/lib/lwext4/*.patch) with a block
# device that is whatever the user of the library hands in, and the pieces
# of a C runtime the library needs.
#
# The library defines the C string functions it needs under their usual
# names. One volume per component.
#

include $(REP_DIR)/lib/import/import-lwext4.mk

LWEXT4_SRC_DIR := $(LWEXT4_PORT_DIR)/src/lib/lwext4/src

SRC_C  = $(notdir $(wildcard $(LWEXT4_SRC_DIR)/*.c))
SRC_CC = shim.cc blockdev.cc

# third-party C, relax warnings
CC_OPT += -Wno-unused-variable -Wno-unused-but-set-variable \
          -Wno-maybe-uninitialized -Wno-sign-compare -Wno-unused-function

vpath %.c  $(LWEXT4_SRC_DIR)
vpath %.cc $(REP_DIR)/src/lib/lwext4

CC_CXX_WARN_STRICT =
