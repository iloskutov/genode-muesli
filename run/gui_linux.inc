#
# The screen of the GUI scenarios on Linux
#
# An SDL window of 540x1200, a phone at half size, its input to nitpicker;
# the host's clock as Rtc service.
# F12 stands in for the phone's power key, F10 and F9 for its volume keys.
#
# The scenario puts the procs below into its build list and its config.
#

proc gui_build           { } { return { driver/framebuffer/sdl driver/rtc } }
proc gui_parent_provides { } { return {} }
proc gui_affinity_space  { } { return {} }


proc gui_drivers { } {
	return {
+ start fb_sdl | ram: 32M | ld: no
  + config | width: 540 | height: 1200
  + route
    + service Capture | + child nitpicker
    + service Event   | + child nitpicker
    + any-service
      + parent
      + any-child

+ start rtc | ld: no
  + binary linux_rtc
  + provides | + service Rtc
}
}


proc gui_install_files { } { }

#
# The debugging access of the board (gui_pixel.inc: adb), none here: the
# attribute and route of the lock screen, report_rom's policies, and the
# whole config adapted
#
proc gui_lock_attr       { } { return "" }
proc gui_lock_route      { } { return "" }
proc gui_report_policies { } { return "" }
proc gui_config { config } { return $config }

proc screen_width    { } { return 540 }
proc screen_height   { } { return 1200 }
proc power_key       { } { return KEY_F12 }
proc volume_up_key   { } { return KEY_F10 }
proc volume_down_key { } { return KEY_F9 }


#
# Font sizes in pixels, half of the phone's
#
proc font_px { font } {
	return [dict get { title 40 text 24 annotation 18 monospace 22 } $font] }
