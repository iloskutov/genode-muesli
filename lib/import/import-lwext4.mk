LWEXT4_PORT_DIR := $(call select_from_ports,lwext4)

# stub libc headers (<string.h>, <stdlib.h>, <inttypes.h>, <assert.h>) must
# precede the lwext4 headers and the toolchain search path
INC_DIR += $(REP_DIR)/src/lib/lwext4/include
INC_DIR += $(LWEXT4_PORT_DIR)/src/lib/lwext4/include
INC_DIR += $(REP_DIR)/include

#
# lwext4 without libc: its own errno values and open flags, memory from the
# shim (ext4_user_malloc, no global 'malloc'), no debug output. Assertions
# stay enabled and end in the shim, which reports them and stops the
# component: a file system that found itself inconsistent must not go on
# writing.
#
CC_OPT += -DCONFIG_USE_DEFAULT_CFG=1 \
          -DCONFIG_DEBUG_PRINTF=0 \
          -DCONFIG_DEBUG_ASSERT=1 \
          -DCONFIG_HAVE_OWN_ASSERT=0 \
          -DCONFIG_HAVE_OWN_ERRNO=1 \
          -DCONFIG_USE_USER_MALLOC=1

#
# A block cache of 4 MiB instead of lwext4's 32 KiB: with 8 blocks every
# path lookup read its directory and inode blocks from the device again
# (a stat on the phone's store took 30 ms). The cache stays write-through,
# so durability does not change.
#
CC_OPT += -DCONFIG_BLOCK_DEV_CACHE_SIZE=1024
