#
# Read-only f2fs VFS plug-in '<f2fs/>'
#

SRC_CC = vfs.cc

vpath %.cc $(REP_DIR)/src/lib/vfs/f2fs

SHARED_LIB = yes
