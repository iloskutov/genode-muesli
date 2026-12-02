#
# Linux kernel configuration of the ext4 port (lib/vfs_lx_ext4)
#
# The fundamentals of dde_linux's 'virt_linux' configuration, then the block
# layer, ext4 and its journal, and nothing that a file system on a Genode
# Block session does not use.
#

LX_NR_CPUS = 64

# kernel fundamentals (as virt_linux)
LX_ENABLE  += MMU PRINTK HAS_IOMEM SMP NO_HZ_IDLE
LX_DISABLE += SLOB SLUB_DEBUG
LX_ENABLE  += SLUB

# block layer, without I/O schedulers and extras
LX_ENABLE  += BLOCK
LX_DISABLE += MQ_IOSCHED_DEADLINE MQ_IOSCHED_KYBER IOSCHED_BFQ
LX_DISABLE += BLK_DEV_INTEGRITY BLK_DEV_ZONED BLK_DEV_THROTTLING BLK_WBT
LX_DISABLE += BLK_CGROUP BLK_DEBUG_FS BLK_DEV_BSG BLK_INLINE_ENCRYPTION
LX_DISABLE += PARTITION_ADVANCED MSDOS_PARTITION EFI_PARTITION
LX_DISABLE += BLK_DEV_LOOP BLK_DEV

# ext4 with its journal (jbd2), ext2/3 volumes through ext4
LX_ENABLE  += EXT4_FS EXT4_USE_FOR_EXT2 JBD2
LX_DISABLE += EXT4_FS_POSIX_ACL EXT4_FS_SECURITY EXT4_DEBUG JBD2_DEBUG
LX_DISABLE += FS_ENCRYPTION FS_VERITY QUOTA FS_DAX
LX_DISABLE += EXT2_FS EXT3_FS

# no swap, no user space, no file systems for user space
LX_DISABLE += SWAP SYSFS PROC_FS TMPFS SHMEM INOTIFY_USER FANOTIFY DNOTIFY
LX_DISABLE += AIO IO_URING FILE_LOCKING POSIX_TIMERS

# disable cpu frequency scaling (as virt_linux)
LX_DISABLE += SCHED_MC CPU_FREQ

# disable optimization not possible in PIC code under Genode (as virt_linux)
LX_DISABLE += CC_HAS_ASM_GOTO

LX_DISABLE += VGA_CONSOLE DUMMY_CONSOLE VGA_ARB DEBUG_LIST
