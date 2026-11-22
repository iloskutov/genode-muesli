#
# Start nodes of extent_block and its test for run/extent_block_linux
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
