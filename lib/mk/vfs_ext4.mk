#
# VFS plug-in 'ext4': ext2/3/4, read-write with journal if its config says
# 'writeable: yes', backed by the library lwext4
#

SRC_CC = vfs.cc

LIBS += lwext4

vpath %.cc $(REP_DIR)/src/lib/vfs/ext4

SHARED_LIB = yes
