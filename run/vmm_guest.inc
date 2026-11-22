#
# Bare-metal test guests in the VMM of goa-packages
#
# The guest images are built from src/test/vm_guest, the same file runs on
# Qemu's virt machine (tool/vm_guest_qemu) for the comparison. The VMM is the
# Goa project 'vmm' of goa-packages, taken from the depot of this tree:
#
#   goa export -C ../goa-packages/vmm
#
# A run script sets 'vmm_guest_test' and calls the procs below.
#

proc vmm_version { } {
	set fd [open [genode_dir]/../goa-packages/vmm/version r]
	set version [string trim [read $fd]]
	close $fd
	return $version
}

# build bin/vm_guest_<test>
proc vmm_guest_build { test } {
	exec make -s -C [genode_dir]/repos/muesli/src/test/vm_guest \
	     OUT=[pwd]/bin $test >@ stdout 2>@ stderr
}

proc goa_version { project } {
	set fd [open [genode_dir]/../goa-packages/$project/version r]
	set version [string trim [read $fd]]
	close $fd
	return $version
}

# the VMM and the libraries it links (Mesa, virglrenderer) from the depot
proc vmm_guest_import { } {
	import_from_depot iloskutov_pixel7/src/vmm/[vmm_version] \
	                  iloskutov_pixel7/src/mesa26/[goa_version mesa26] \
	                  iloskutov_pixel7/src/virglrenderer/[goa_version virglrenderer]
	# the Mesa driver is a tar of its own in the archive (not in the API)
	exec tar xf [run_dir]/genode/mesa26_gpu-softpipe.tar -C [run_dir]/genode }

# the libraries of the tree the VMM needs
proc vmm_libs { } {
	return { lib/libc lib/libm lib/vfs lib/posix lib/stdcxx lib/zlib lib/vfs_gpu
	         lib/vfs_jitterentropy } }

# the parent's services for the VMM
proc vmm_guest_parent_provides { } {
	return {
  + service ROM
  + service IRQ
  + service IO_MEM
  + service PD
  + service RM
  + service CPU
  + service LOG
  + service VM}
}

#
# The start node of the VMM, 'devices' are its 'virtio_device' nodes,
# 'attrs' more attributes of its config ("| rtc: yes")
#
proc vmm_guest_start { test devices routes {attrs ""} {ram 100M} } {
	return [string cat {
+ start vmm | caps: 4000 | ram: } $ram {
  + config | kernel_rom: vm_guest_} $test { | ram_size: 64M | cpu_count: 1
  |          cpu_type: arm,cortex-a53 | gic_version: 3 | bootargs: } $attrs {
    + vfs
      + dir dev
        + log
        + jitterentropy random
    + libc | stdout: /dev/log | stderr: /dev/log | rng: /dev/random
} $devices {
  + route
    + service Terminal | + child log_terminal
    + service Timer    | + child timer
    + service ROM      | label: mesa26_gpu.lib.so | + parent | label: mesa26_gpu-softpipe.lib.so
} $routes {
    + any-service      | + parent
}]
}

#
# Run until the guest switched itself off (PSCI SYSTEM_OFF), fail unless it
# passed. 'seen' is the output of an earlier 'run_genode_until' of this run:
# then the run continues.
#
proc vmm_guest_check { test timeout {seen ""} } {
	set off {\[init -> vmm\] guest: system off}
	if {$seen eq ""} {
		run_genode_until $off $timeout
	} else {
		run_genode_until $off $timeout [output_spawn_id] }
	if {![regexp "vm_guest $test: PASS" "$seen$::output"]} {
		puts stderr "Error: vm_guest $test did not pass"
		exit 1 }
}
