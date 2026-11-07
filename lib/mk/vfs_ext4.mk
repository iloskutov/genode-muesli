#
# Read-only ext2/3/4 VFS plug-in '<ext4/>', backed by lwext4
#

LWEXT4_DIR := $(call select_from_ports,lwext4)/src/lib/lwext4

SRC_CC = vfs.cc block.cc libc.cc
SRC_C  = $(notdir $(wildcard $(LWEXT4_DIR)/src/*.c))

# the declarations of libc.cc come before the lwext4 headers
INC_DIR += $(REP_DIR)/src/lib/vfs/ext4/libc
INC_DIR += $(LWEXT4_DIR)/include

CC_OPT += -DCONFIG_USE_DEFAULT_CFG=1 -DCONFIG_DEBUG_PRINTF=0 \
          -DCONFIG_DEBUG_ASSERT=0 -DCONFIG_HAVE_OWN_ERRNO=1

# the libc functions of lwext4 under names that clash with no other library
LWEXT4_LIBC := malloc calloc realloc free memmove memcmp strlen strcmp \
               strncmp strcpy strncpy qsort
CC_C_OPT += $(foreach f,$(LWEXT4_LIBC),-D$(f)=lwext4_$(f))

CC_WARN_lwext4 = -Wno-unused-variable -Wno-unused-but-set-variable \
                 -Wno-maybe-uninitialized -Wno-sign-compare -Wno-unused-function -Wno-address
CC_C_OPT += $(CC_WARN_lwext4)

vpath %.c  $(LWEXT4_DIR)/src
vpath %.cc $(REP_DIR)/src/lib/vfs/ext4

SHARED_LIB = yes
