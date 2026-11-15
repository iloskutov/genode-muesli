#
# The log of the demos on the Google Pixel 7 via 'adb logcat'
#
# Every component's LOG goes to 'log_ring' (in RAM), which writes only the
# errors to the UART. A line on the UART makes its writer and every other
# client of core's LOG wait (about 9 ms per 100 bytes at 115200 baud). The
# PC reads the whole log with 'adb logcat' from 'usb_adb' on the USB port
# (serial number "G-genode"). Core, the kernel and init itself still write
# to the UART.
#
# A host gets in with a key of 'adb_keys', the PC's ~/.android/adbkey.pub
# at build time (ADB_KEY names another file), or when the user allows it at
# the unlocked lock screen ('lock' with 'adb: yes'). The keys are a ROM, so
# "always allow" is not stored.
#
# Environment:
#
#   ADB_LOG=no     leave all of it out, the log goes to the UART as before
#   LOG_UART=yes   write every line to the UART as well, for a system that
#                  may hang or reset (the ring is lost then)
#
# The PC's adb 35 needs its native USB back end:
#
#   adb kill-server
#   export ADB_LIBUSB=0
#   adb logcat
#
# The scenario sources pixel_board.inc before this file, adds
# 'adb_log_drivers' to the board's drivers, and puts the procs below into its
# build list, its config, the lock screen and report_rom.
#

proc adb_log_env { name default } {
	if {[info exists ::env($name)]} { return $::env($name) }
	return $default }

set adb_log [expr {[adb_log_env ADB_LOG yes] eq "yes"}]


proc adb_log_drivers { } {
	if {!$::adb_log} { return "" }
	return { gs201_i2c exynos_usb_gadget } }


proc adb_log_build { } {
	if {!$::adb_log} { return "" }
	return {
		server/log_ring
		driver/i2c/gs201
		driver/usb_gadget/exynos
		app/usb_adb
		lib/vfs lib/vfs_jitterentropy
	}
}


proc adb_log_nodes { } {
	if {!$::adb_log} { return "" }
	set uart [expr {[adb_log_env LOG_UART no] eq "yes" ? "yes" : "errors"}]
	return [string cat {
+ start log_ring | ram: 4M
  + provides
    + service LOG
    + service Terminal
  + config | uart: } $uart { | size: 2M
  + route | + any-service | + parent

+ start gs201_i2c | ram: 2M
  + provides | + service I2c
  + config | bus_speed_hz: 400000
    + allow  | bus_address: 0x25
      . the Type-C controller of the MAX77759
    + policy | label_prefix: exynos_usb_gadget | bus_address: 0x25 | max_write: 2
  + route
    + service Platform | + child platform
    + service Timer    | + child timer
    + any-service      | + parent

+ start exynos_usb_gadget | caps: 300 | ram: 32M
  + provides | + service Usb_gadget
  + config | vendor_id:    0x18d1
           | product_id:   0x4ee7
           | manufacturer: Genode
           | product:      Pixel 7
           | serial:       G-genode
           | max_power_ma: 100
    + function | label: adb
  + route
    + service ROM | label: dtb | + parent | label: exynos_usb_gadget-google_pixel7.dtb
    + service Platform | + child platform
    + service Dma      | + child platform
    + service I2c      | + child gs201_i2c
    + service Timer    | + child timer
    + any-service      | + parent

+ start usb_adb | caps: 300 | ram: 64M
  + config | name: panther | model: Pixel 7 | device: panther
    + vfs | + dir data | + ram
    + auth | keys: /keys/adb_keys
      + vfs
        + dir dev  | + jitterentropy random
        + dir keys | + rom adb_keys
  + route
    + service Terminal   | + child log_ring
    + service Usb_gadget | + child exynos_usb_gadget
    + service ROM | label: auth_answer | + child report_rom
    + service Report     | + child report_rom
    + service Timer      | + child timer
    + any-service        | + parent
}]
}


#
# The lock screen asks the user about a host with an unknown key
#
proc adb_lock_attr { } {
	if {!$::adb_log} { return "" }
	return " | adb: yes" }

proc adb_lock_route { } {
	if {!$::adb_log} { return "" }
	return "    + service ROM | label: adb_request | + child report_rom\n" }

proc adb_report_policies { } {
	if {!$::adb_log} { return "" }
	return [join {
		"    + policy | label: lock -> adb_request    | report: usb_adb -> auth_request"
		"    + policy | label: usb_adb -> auth_answer | report: lock -> adb_answer"
		""} "\n"] }


#
# The LOG of every start node to log_ring: a route line in each route of a
# start node that has none for LOG, and in the default route
#
proc adb_config { config } {
	if {!$::adb_log} { return $config }

	set line "    + service LOG | + child log_ring\n"
	set out  ""
	set pos  0
	foreach {match} [regexp -all -indices -inline {\n\+ start [a-z0-9_]+} $config] {
		set start [lindex $match 0]
		set name  [lindex [string range $config $start [lindex $match 1]] 2]
		if {$name eq "log_ring"} { continue }
		set next  [string first "\n+ start " $config [expr $start + 1]]
		if {$next < 0} { set next [string length $config] }
		set route [string first "\n  + route\n" $config $start]
		if {$route < 0 || $route > $next} { continue }
		if {[string first "+ service LOG " [string range $config $route $next]] >= 0} { continue }
		set at [expr $route + [string length "\n  + route\n"]]
		append out [string range $config $pos [expr $at - 1]] $line
		set pos $at
	}
	append out [string range $config $pos end]

	set default "\n+ default-route\n"
	set at [string first $default $out]
	if {$at < 0} {
		puts stderr "Error: no default route for the LOG to log_ring"; exit 1 }
	set at [expr $at + [string length $default]]
	return [string cat [string range $out 0 [expr $at - 1]] \
	                   "  + service LOG | + child log_ring\n" \
	                   [string range $out $at end]]
}


#
# The trusted key of the PC, to 'adb_keys' of the boot directory
#
proc adb_log_install_files { } {
	if {!$::adb_log} { return }
	set key [adb_log_env ADB_KEY [file join $::env(HOME) .android adbkey.pub]]
	set fd [open [run_dir]/genode/adb_keys w]
	if {[file exists $key]} {
		set in [open $key r]
		puts $fd [string trim [read $in]]
		close $in
	} else {
		puts stderr "Warning: no adb key '$key', a host must be allowed at the lock screen" }
	close $fd
}
