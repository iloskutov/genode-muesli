#
# Host test of the f2fs reader against images of mkfs.f2fs and sload.f2fs
# (f2fs-tools): make -C repos/muesli/src/lib/vfs/f2fs/test
#
# Each image gets the tree of 'make_tree': inline files and directories,
# files in the inode, in direct nodes and in the first indirect node, a
# directory of several blocks, symbolic links, and empty files; with the
# features of mkfs.f2fs's default and those Android formats with.
#

BUILD ?= /tmp/f2fs_test.$(USER)

FEATURES_default :=
FEATURES_android := -O extra_attr,inode_checksum,sb_checksum,flexible_inline_xattr,inode_crtime,verity,project_quota

SHELL := /bin/bash

all: $(BUILD)/f2fs_test
	@./make_tree $(BUILD)/tree
	@for v in default android; do \
		truncate -s 0 $(BUILD)/$$v.img; truncate -s 128M $(BUILD)/$$v.img; \
		f=FEATURES_$$v; \
		mkfs.f2fs -q -f $${!f} $(BUILD)/$$v.img >/dev/null || exit 1; \
		sload.f2fs -f $(BUILD)/tree -t / $(BUILD)/$$v.img >/dev/null || exit 1; \
		printf '%-8s ' $$v; $(BUILD)/f2fs_test $(BUILD)/$$v.img $(BUILD)/tree || exit 1; \
	done

$(BUILD)/f2fs_test: f2fs_test.cc ../f2fs.h ../../../../../include/mueslios/crc.h
	mkdir -p $(BUILD)
	g++ -std=c++20 -DF2FS_HOST_TEST -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
	    -I../../../../../include $< -o $@

.PHONY: all
