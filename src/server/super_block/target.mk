#
# super_block: the logical partitions of an Android super partition as
# Block sessions (forwarded like part_block's, read-only); uses
# part_block's synchronous read (block.h, types.h) by include path
#
TARGET  = super_block
LIBS    = base hacl
SRC_CC  = main.cc
INC_DIR += $(call select_from_repositories,src/server/part_block)
