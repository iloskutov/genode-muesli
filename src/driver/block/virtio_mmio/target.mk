#
# VirtIO MMIO block driver for the Qemu scenarios of MüesliOS
# (run/mueslios_qemu). Sessions, policies and the confinement of a session
# to a partition are those of the UFS driver of the phone: both use
# genode_c_api/block.cc, with the announce of a device's block size
# (genode_block.cc, as in pixel's driver/ufs/exynos).
#
TARGET   = virtio_mmio_block
REQUIRES = arm_v8
SRC_CC   = main.cc genode_block.cc
LIBS     = base

# the C-API of Genode, compiled as part of genode_block.cc
CC_OPT_genode_block += -I$(call select_from_repositories,src/lib/genode_c_api)
CC_OPT_genode_block += -Wno-subobject-linkage
