#
# The screen of the GUI scenarios on the Google Pixel 7
#
# The panel (exynos_fb, 1080x2400), the touchscreen (ft3658_touch), and the
# keys (gs201_keys) with the platform driver and the pins they need
# (pixel_board.inc); the platform driver also serves the clock of the PMIC
# as Rtc service. The
# touchscreen and the keys are merged by 'event_filter' into nitpicker's
# Event service, the panel captures nitpicker. 'cpu_placer' places the
# threads on the CPUs and sets their clocks (pixel_board.inc). The log goes
# to 'adb logcat', only the errors to the UART (adb_log.inc, ADB_LOG=no for
# the UART).
#
# The scenario puts the procs below into its build list and its config.
#

proc gui_build { } {
	return [concat {
		driver/platform/gs201
		driver/pin/gs201
		driver/framebuffer/exynos
		driver/touch/ft3658
		driver/keys/gs201
		server/event_filter
		app/cpu_placer
	} [adb_log_build]]
}


proc gui_parent_provides { } {
	return {
  + service IRQ
  + service IO_MEM
  + service TRACE
  + service Cpu_control}
}


proc gui_affinity_space { } {
	return {
+ affinity-space | width: 8 | height: 1
}
}


source [genode_dir]/repos/muesli/run/pixel_board.inc
source [genode_dir]/repos/muesli/run/adb_log.inc

#
# The drivers of the board in the scenario, the GUI's at least: a scenario
# with more drivers sets 'pixel_drivers' before it sources this file
#
if {![info exists pixel_drivers]} {
	set pixel_drivers { exynos_fb ft3658_touch gs201_keys } }

lappend pixel_drivers {*}[adb_log_drivers]


proc gui_drivers { } {
	return [string cat [pixel_platform_node $::pixel_drivers] \
	                   [pixel_pio_node      $::pixel_drivers] {
+ start event_filter | caps: 90 | ram: 1280K
  + provides | + service Event
  + config
    + output
      + merge
        + input touch
        + input keys
    + policy | label: touch | input: touch
    + policy | label: keys  | input: keys
  + route
    + service Event | + child nitpicker
    + service Timer | + child timer
    + any-service   | + parent

+ start exynos_fb | caps: 500 | ram: 96M
  + config | display: on
  + route
    + service ROM | label: dtb | + parent | label: exynos_fb-google_pixel7.dtb
    + service Platform    | + child platform
    + service Dma         | + child platform
    + service Pin_state   | + child gs201_pio
    + service Pin_control | + child gs201_pio
    + service Capture     | + child nitpicker
    + service Timer       | + child timer
    + any-service         | + parent

+ start ft3658_touch | caps: 300 | ram: 32M
  + route
    + service ROM | label: dtb | + parent | label: ft3658_touch-google_pixel7.dtb
    + service Platform    | + child platform
    + service Dma         | + child platform
    + service Pin_state   | + child gs201_pio
    + service Pin_control | + child gs201_pio
    + service IRQ         | + child gs201_pio
    + service Event       | + child event_filter | label: touch
    + service Timer       | + child timer
    + any-service         | + parent

+ start gs201_keys
  + config
    + key | name: KEY_POWER      | pin: power
    + key | name: KEY_VOLUMEUP   | pin: vol_up
    + key | name: KEY_VOLUMEDOWN | pin: vol_down
  + route
    + service Pin_state | + child gs201_pio
    + service IRQ       | + child gs201_pio
    + service Event     | + child event_filter | label: keys
    + any-service       | + parent
} [pixel_cpu_placer_node] [adb_log_nodes]]
}


proc gui_install_files { } {
	copy_file [file join [repository_contains board/google_pixel7/devices] \
	                     board google_pixel7 devices] [run_dir]/genode/devices
	adb_log_install_files
}

proc gui_lock_attr       { } { return [adb_lock_attr] }
proc gui_lock_route      { } { return [adb_lock_route] }
proc gui_report_policies { } {
	return [string cat [pixel_cpu_placer_report_policies] [adb_report_policies]] }
proc gui_config { config } { return [adb_config $config] }


proc screen_width    { } { return 1080 }
proc screen_height   { } { return 2400 }
proc power_key       { } { return KEY_POWER }
proc volume_up_key   { } { return KEY_VOLUMEUP }
proc volume_down_key { } { return KEY_VOLUMEDOWN }


#
# Font sizes in pixels, for 416 dpi
#
proc font_px { font } {
	return [dict get { title 80 text 48 annotation 36 monospace 44 } $font] }
