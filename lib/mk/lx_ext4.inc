#
# Linux's ext4 and jbd2 with the block layer and the VFS of Linux 6.18 as a
# library (dde_linux's lx_emul), on a Genode Block session
#
# The C interface for the VFS plug-in is include/lx_ext4/lx_ext4.h, the
# rest of the library is not exported (symbol.map).
#

LX_EXT4_DIR    := $(REP_DIR)/src/lib/lx_ext4
LIBS           := lx_ext4_lx_emul lx_ext4_linux_generated
SHARED_LIB     := yes

TARGET_LIB_DIR := $(LX_EXT4_DIR)
INC_DIR        += $(LX_EXT4_DIR)/shadow $(LX_EXT4_DIR) $(REP_DIR)/include

SRC_CC += random.cc
SRC_CC += init.cc
SRC_CC += block.cc
SRC_CC += time.cc

SRC_C  += lx_ext4.c
SRC_C  += lx_block.c
SRC_C  += dummies.c
SRC_C  += page_pool.c
SRC_C  += generated_dummies.c

#
# The page cache never maps a file into an address space: the page-table
# allocation of arm64 (asm/pgalloc.h, included through linux/dax.h) is not
# needed and needs functions the shadow asm/pgtable.h of lx_emul omits
#
CC_OPT_mm/filemap += -D__ASM_PGALLOC_H -include $(LX_EXT4_DIR)/filemap_pgtable.h

# see lockref_spinlock.h
CC_OPT_lib/lockref += -include $(LX_EXT4_DIR)/lockref_spinlock.h

#
# lx_emul's mod_node_page_state (shadow/mm/vmstat.c) only traces: the page
# cache's counters (dirty, writeback) would only grow and writeback would
# throttle every writer. Calls go to the counting one of dummies.c.
#
LD_OPT += --wrap=mod_node_page_state

# the kernel's clock from the counter, not a Timer RPC per read (time.cc)
LD_OPT += --wrap=lx_emul_time_counter
LD_OPT += --wrap=lx_emul_time_event --wrap=lx_emul_time_stop

# frees of page-cache folios return their pages to the pool (page_pool.c)
LD_OPT += --wrap=__folio_put

LD_OPT += --version-script=$(LX_EXT4_DIR)/symbol.map

# as lxip: calls from inline assembly with an unaligned stack
LD_OPT += -Bsymbolic-functions

vpath %    $(LX_EXT4_DIR)

# vi: set ft=make :
