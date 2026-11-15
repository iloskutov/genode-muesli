#
# Lock screen: the PIN pad of 'lock' above a desktop
#
# 'lock' covers the screen in the GUI server's top domain until the PIN 1234
# is entered; the desktop below ('testnit') gets no input meanwhile. The
# power key, a global key of the GUI server, locks again. 'lock' logs and
# reports its state:
#
#   lock: locked
#   lock: unlocked
#
# The run script sources the screen of its platform before this file
# (gui_linux.inc or gui_pixel.inc). The fonts are taken from the host
# (Liberation Sans and Mono).
#

source [genode_dir]/repos/muesli/run/fonts.inc

build [concat {core init lib/ld timer} [gui_build] {
	server/nitpicker
	server/report_rom
	server/vfs lib/vfs lib/vfs_ttf
	lib/libc lib/libm lib/libpng lib/zlib
	app/menu_view lib/dialog lib/sandbox
	app/lock
	test/nitpicker
}]

create_boot_directory

install_config [gui_config [subst {
config
+ parent-provides
  + service ROM
  + service PD
  + service RM
  + service CPU
  + service LOG[gui_parent_provides]

+ default | caps: 100 | ram: 1M

+ default-route
  + any-service
    + parent
    + any-child

+ start timer
  + provides | + service Timer
[gui_drivers]
+ start nitpicker | caps: 150 | ram: 8M
  + provides
    + service Gui
    + service Capture
    + service Event
  + config | focus: rom
    + capture
    + event
    + background | color: #000000
    + domain lock    | layer: 1 | content: client | label: no | hover: always | focus: transient
    + domain desktop | layer: 2 | content: client | label: no | hover: always | focus: transient
    + policy | label_prefix: lock | domain: lock
    + default-policy              | domain: desktop
    + global-key [power_key] | label: lock -> keys
  + route
    + service ROM | label: focus | + parent | label: focus
    + any-service
      + parent
      + any-child

+ start report_rom
  + provides
    + service Report
    + service ROM
  + config | verbose: yes
[gui_report_policies]
+ start fonts | caps: 300 | ram: 16M
  + binary vfs
  + provides | + service File_system
  + config
    + vfs
      + rom LiberationSans-Regular.ttf
      + rom LiberationMono-Regular.ttf
      + dir font
        + dir title      | + ttf regular | path: /LiberationSans-Regular.ttf | size_px: [font_px title] | cache: 1M
        + dir text       | + ttf regular | path: /LiberationSans-Regular.ttf | size_px: [font_px text] | cache: 512K
        + dir annotation | + ttf regular | path: /LiberationSans-Regular.ttf | size_px: [font_px annotation] | cache: 512K
        + dir monospace  | + ttf regular | path: /LiberationMono-Regular.ttf | size_px: [font_px monospace] | cache: 512K
    + default-policy | root: /font

+ start lock | caps: 400 | ram: 64M
  + config | pin: 1234 | width: [screen_width] | height: [screen_height] | lock_key: [power_key][gui_lock_attr]
  + route
[gui_lock_route]    + service File_system | label_prefix: font -> | + child fonts
    + service Gui                                 | + child nitpicker
    + service Report                              | + child report_rom
    + any-service
      + parent
      + any-child

+ start testnit
  . the desktop below the lock screen
  + route
    + service Gui | + child nitpicker
    + any-service
      + parent
      + any-child
-
}]]

set fd [open [run_dir]/genode/focus w]
puts $fd "focus | label: lock ->\n-"
close $fd

gui_install_files

foreach font { LiberationSans-Regular.ttf LiberationMono-Regular.ttf } {
	copy_file [host_font $font] [run_dir]/genode/$font }

build_boot_image [build_artifacts]

run_genode_until forever
