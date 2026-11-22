#
# Müesli's storage: extent_block, mke2fs on its store, the ext4 plug-in
#
# Start nodes shared by run/extent_block_linux, run/store_linux and
# run/store_pixel.
#

#
# extent_block 'name' on the Block session 'partition' of 'server'
#
proc extent_block_start { name partition server } {
	return [subst {
+ start $name | caps: 150 | ram: 8M
  + binary extent_block
  + provides | + service Block
  + config | partition: $partition
    + default-policy | writeable: yes
  + route
    + service Block | + child $server
    + any-service
      + parent
      + any-child
}]
}

#
# test-extent_block 'name' on the store of extent_block 'server'
#
# 'blocks' 0: all blocks of the store
#
proc extent_block_test_start { name server blocks } {
	return [subst {
+ start $name | caps: 100 | ram: 4M
  + binary test-extent_block
  + config | blocks: $blocks
  + route
    + service Block | + child $server
    + any-service
      + parent
      + any-child
}]
}

#
# report_rom that logs the 'partitions' reports
#
proc extent_block_report_start { } {
	return {
+ start report_rom | caps: 100 | ram: 2M
  + provides
    + service Report
    + service ROM
  + config | verbose: yes
}
}

#
# mke2fs on the store of extent_block 'server'
#
# The features of '-t ext4' without metadata_csum, which the ext4
# plug-in does not write (include/ext4_probe.h). Inode tables and journal
# are written in full: the file holds whatever Android left in its blocks,
# and lwext4 initializes nothing later.
#
proc store_mke2fs_start { server } {
	return [subst {
+ start mke2fs | caps: 500 | ram: 100M
  + config
    + libc | stdout: /dev/log | stderr: /dev/log | stdin: /dev/null | rtc: /dev/rtc
    + vfs
      + dir dev
        + block block | label: default
        + inline rtc | : 2026-11-18 12:00
        + device | + log
        + device | + null
    + arg | value: mkfs.ext4
    + arg | value: -F
    + arg | value: -L
    + arg | value: MUESLI
    + arg | value: -b
    + arg | value: 4096
    + arg | value: -I
    + arg | value: 256
    + arg | value: -O
    + arg | value: ^metadata_csum
    + arg | value: -E
    + arg | value: nodiscard,lazy_itable_init=0,lazy_journal_init=0
    + arg | value: /dev/block
  + route
    + service Block | + child $server
    + any-service
      + parent
      + any-child
}]
}

#
# test-fs_ops on the ext4 plug-in over the store of extent_block 'server'
#
# 'config' the attributes of its config node, e.g. "mode: inspect"
#
proc store_fs_ops_start { server config } {
	return [subst {
+ start fs_ops | caps: 200 | ram: 32M
  + binary test-fs_ops
  + config | $config
    + vfs
      + dir dev | + block | name: store
      + ext4 | block: /dev/store | writeable: yes
  + route
    + service Block | + child $server
    + any-service
      + parent
      + any-child
}]
}

#
# What a store scenario builds besides its platform
#
proc store_build_components { } {
	return {
		server/extent_block server/report_rom
		lib/vfs lib/libc lib/libm lib/posix app/mke2fs
		lib/vfs_ext4 test/fs_ops
	}
}
