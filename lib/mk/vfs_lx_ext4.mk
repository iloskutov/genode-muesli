#
# VFS plug-in 'lx_ext4': ext2/3/4 with Linux's ext4 (library lx_ext4)
#

SRC_CC = vfs.cc

LIBS += lx_ext4

vpath %.cc $(REP_DIR)/src/lib/vfs/lx_ext4

SHARED_LIB = yes
