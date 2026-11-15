#
# The phone: Fänschterli, the apps, and telephony behind the lock screen
#
# The procs below return the parts of the scenario, which the run script of
# a platform combines (phone_linux.run, phone_pixel.run):
#
# 'phone_base_nodes', the trusted base: nitpicker with the lock screen
# 'lock' in the top layer (PIN 1234, the power key locks again) and the
# keyboard focus from the lock's state ('rom_filter': the lock while
# locked, the desktop otherwise); 'report_rom' of all reports. A touch
# focuses a window only while it lasts ('focus: transient'), so the keys
# of the on-screen keyboard reach the app that has the focus.
#
# 'phone_ui_nodes', the desktop: 'wm' with 'window_layouter' and
# 'borderless_decorator', the shell 'faenschterli' (status bar, button bar,
# launcher and running apps; a notification, the incoming call, and the
# volume control on top), its keyboard 'faenschterli_keyboard', the init
# 'runtime' of the apps, whose config the shell reports, and telephony:
# 'contacts_service' (the contacts in RAM), 'modem_link' (the
# modem's config), 'call_log', 'sms_store', and 'notifications'.
# The apps are Phone, Messages and Contacts, from the hand-written catalog.
#
# 'phone_stub_node': a modem without a modem (F6 rings, F7 delivers an
# SMS). A real modem takes its place under the same name, 'modem': a
# 'state' report and a 'config' ROM.
#
# The run script sources the screen of its platform before this file
# (gui_linux.inc or gui_pixel.inc) and defines the heights of the shell's
# rows ('shell_rows', attributes of the shell's config). Where the UI's
# ROMs come from, it may say by 'phone_rom_route' (a route line before the
# fallback of each UI component, default none) and 'phone_file' (the target
# of a file's route, default the parent), and where they run by
# 'phone_affinity' (default anywhere).
#
# The shell, the keyboard, the apps, telephony, and LVGL come from the depot
# of this tree. Build them with Goa, from 'goa-packages':
#
#   goa export -C lvgl
#   goa export -C telephony
#   goa export -C faenschterli
#   goa export -C phone
#   goa export -C messages
#   goa export -C contacts
#
# The fonts are taken from the host (Liberation Sans and Mono).
#

source [genode_dir]/repos/muesli/run/fonts.inc

if {[info procs phone_rom_route] eq ""} {
	proc phone_rom_route { } { return "" } }

#
# The CPU of a component by its role: 'input' (nitpicker, the lock screen),
# 'display' (the window manager and its helpers), 'shell', 'apps', or
# 'services' (telephony and the other servers): a '+ affinity' line on a
# board with several CPUs, else none
#
if {[info procs phone_affinity] eq ""} {
	proc phone_affinity { role } { return "" } }

#
# The idle timeout of the lock screen, as config attribute (default none)
#
if {[info procs phone_lock_idle] eq ""} {
	proc phone_lock_idle { } { return "" } }

if {[info procs phone_file] eq ""} {
	proc phone_file { name } { return "+ parent | label: $name" } }

#
# Further policies of 'report_rom', whole lines (default none)
#
if {[info procs phone_report_policies] eq ""} {
	proc phone_report_policies { } { return "" } }

#
# The VFS of 'contacts_service', whose file 'contacts/store' holds the
# contacts (default an empty RAM file system)
#
if {[info procs phone_contacts_vfs] eq ""} {
	proc phone_contacts_vfs { } { return "    + vfs | + ram\n" } }


proc phone_targets { } {
	return {
		server/nitpicker
		server/report_rom
		server/rom_filter
		server/wm
		app/window_layouter
		app/borderless_decorator
		server/vfs lib/vfs lib/vfs_ttf
		lib/libc lib/libm lib/libpng lib/zlib
		app/menu_view lib/dialog lib/sandbox
		app/lock
	}
}


proc phone_depot_archives { } {
	return {
		iloskutov_pixel7/src/lvgl/2026-11-11
		iloskutov_pixel7/src/faenschterli/2026-11-12
		iloskutov_pixel7/src/telephony/2026-11-13
		iloskutov_pixel7/src/phone/2026-11-13
		iloskutov_pixel7/src/messages/2026-11-13
		iloskutov_pixel7/src/contacts/2026-11-13
	}
}


#
# The head of the config, up to the timer
#
proc phone_config_head { } {
	return [subst {config
+ parent-provides
  + service ROM
  + service PD
  + service RM
  + service CPU
  + service LOG[gui_parent_provides]

+ default | caps: 100 | ram: 1M
[gui_affinity_space]
+ default-route
  + any-service
    + parent
    + any-child

+ start timer
  + provides | + service Timer
}]
}


proc phone_base_nodes { } {
	return [subst {
+ start nitpicker | caps: 150 | ram: 8M
[phone_affinity input]  + provides
    + service Gui
    + service Capture
    + service Event
  + config | focus: rom
    + capture
    + event
    + report | touch: yes | keystate: yes
    + background | color: #000000
    + domain lock    | layer: 1 | content: client | label: no | hover: always | focus: transient
    + domain desktop | layer: 2 | content: client | label: no | hover: always | focus: transient
    + policy | label_prefix: lock | domain: lock
    + default-policy              | domain: desktop
    + global-key [power_key] | label: lock -> keys
    + global-key [volume_up_key] | label: faenschterli -> keys
    + global-key [volume_down_key] | label: faenschterli -> keys
    + global-key KEY_F6 | label: modem -> input
    + global-key KEY_F7 | label: modem -> input
  + route
    + service ROM    | label: focus | + child focus
    + service Report                | + child report_rom
    + any-service
      + parent
      + any-child

+ start report_rom | caps: 400 | ram: 4M
[phone_affinity services]  + provides
    + service Report
    + service ROM
  + config | verbose: no
    + policy | label: focus -> lock_state             | report: lock -> state
    + policy | label: exynos_fb -> config             | report: lock -> display
    + policy | label: lock -> touch                   | report: nitpicker -> touch
    + policy | label: lock -> keystate                | report: nitpicker -> keystate
    + policy | label: lock -> notifications           | report: notifications -> notifications
    + policy | label: lock -> call_state              | report: modem_link -> call_state
    + policy | label: layouter -> window_list         | report: wm -> window_list
    + policy | label: layouter -> focus_request       | report: faenschterli -> focus_request
    + policy | label: layouter -> rules               | report: faenschterli -> rules
    + policy | label: layouter -> hover               | report: decorator -> hover
    + policy | label: layouter -> decorator_margins   | report: decorator -> decorator_margins
    + policy | label: decorator -> window_layout      | report: layouter -> window_layout
    + policy | label: wm -> resize_request            | report: layouter -> resize_request
    + policy | label: wm -> focus                     | report: layouter -> focus
    + policy | label: faenschterli -> window_list     | report: wm -> window_list
    + policy | label: runtime -> config               | report: faenschterli -> apps
    + policy | label: faenschterli -> notifications   | report: notifications -> notifications
    + policy | label: faenschterli -> call_state      | report: modem_link -> call_state
    + policy | label: faenschterli -> network_state   | report: modem_link -> network_state
    + policy | label: runtime -> phone -> call_state  | report: modem_link -> call_state
    + policy | label: runtime -> phone -> call_log    | report: call_log -> call_log
    + policy | label: runtime -> messages -> messages | report: sms_store -> messages
    + policy | label: modem_link -> modem_state       | report: modem -> state
    + policy | label: modem_link -> call_request      | report: runtime -> phone -> call_request
    + policy | label: modem_link -> call_action       | report: faenschterli -> call_action
    + policy | label: modem_link -> data_request      | report: settings -> data_request
      . mobile data: no component asks for it yet, the ROM stays empty
    + policy | label: modem_link -> sms_config        | report: sms_store -> sms_config
    + policy | label: call_log -> modem_state         | report: modem -> state
    + policy | label: call_log -> phone_view          | report: runtime -> phone -> phone_view
    + policy | label: call_log -> ui_state            | report: faenschterli -> ui_state
    + policy | label: call_log -> call_request        | report: runtime -> phone -> call_request
    + policy | label: call_log -> call_action         | report: faenschterli -> call_action
    + policy | label: sms_store -> modem_state        | report: modem -> state
    + policy | label: sms_store -> sms_request        | report: runtime -> messages -> sms_request
    + policy | label: sms_store -> messages_view      | report: runtime -> messages -> messages_view
    + policy | label: sms_store -> ui_state           | report: faenschterli -> ui_state
    + policy | label: notifications -> call_log       | report: call_log -> call_log
    + policy | label: notifications -> messages       | report: sms_store -> messages
    + policy | label: modem -> config                 | report: modem_link -> modem_config
    + policy | label: modem -> stub_control           | report: test -> stub_control
      . for a test that drives the modem stub, none in these scenarios
[phone_report_policies][gui_report_policies]
+ start focus | caps: 100 | ram: 2M
[phone_affinity services]  . the keyboard focus of nitpicker: the lock screen while locked
  + binary rom_filter
  + provides | + service ROM
  + config
    + input locked | rom: lock_state | node: state | default: yes
      + attribute locked
    + output | node: focus
      + if
        + has_value | input: locked | value: no
        + then | + attribute label | value: focus
        + else | + attribute label | value: lock ->
  + route
    + service ROM | label: lock_state | + child report_rom
    + any-service
      + parent
      + any-child

+ start fonts | caps: 300 | ram: 16M
[phone_affinity display]  + binary vfs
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
[phone_affinity input]  + config | pin: 1234 | width: [screen_width] | height: [screen_height] | lock_key: [power_key]
           | notifications: yes[phone_lock_idle][gui_lock_attr]
  + route
[gui_lock_route]    + service ROM | label: touch         | + child report_rom
    + service ROM | label: keystate      | + child report_rom
    + service ROM | label: notifications | + child report_rom
    + service ROM | label: call_state    | + child report_rom
    + service File_system | label_prefix: font -> | + child fonts
    + service Gui                                 | + child nitpicker
    + service Report                              | + child report_rom
    + any-service
      + parent
      + any-child
}]
}


proc phone_ui_nodes { } {
	return [subst {
+ start wm | caps: 200 | ram: 8M
[phone_affinity display]  + provides
    + service Gui
    + service Report
    + service ROM
  + config
    + policy | label_prefix: layouter  | role: layouter
    + policy | label_prefix: decorator | role: decorator
    + default-policy
  + route
    + service ROM    | label: resize_request | + child report_rom
    + service ROM    | label: focus          | + child report_rom
    + service Report                         | + child report_rom
    + service Gui    | label:                | + child nitpicker | label: focus
    + service Gui                            | + child nitpicker
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start layouter | caps: 200 | ram: 4M
[phone_affinity display]  + binary window_layouter
  + config | rules: rom
  + route
    + service ROM    | label: window_list       | + child report_rom
    + service ROM    | label: focus_request     | + child report_rom
    + service ROM    | label: hover             | + child report_rom
    + service ROM    | label: decorator_margins | + child report_rom
    + service ROM    | label: rules             | + child report_rom
    + service Report                            | + child report_rom
    + service Gui                               | + child wm
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start decorator
[phone_affinity display]  + binary borderless_decorator
  + route
    + service ROM | label: window_layout | + child report_rom
    + service Gui                        | + child wm
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start faenschterli | caps: 400 | ram: 160M
[phone_affinity shell]  + config | [shell_rows]
           | volume_up_key: [volume_up_key] | volume_down_key: [volume_down_key]
    + libc    | stdout: /dev/log | stderr: /dev/log
    + pthread | placement: all-cpus
    + vfs     | + dir dev | + log
  + route
    + service ROM    | label: catalog     | [phone_file catalog]
    + service ROM    | label: window_list  | + child report_rom
    + service ROM    | label: notifications | + child report_rom
    + service ROM    | label: call_state   | + child report_rom
    + service ROM    | label: network_state | + child report_rom
    + service Report                       | + child report_rom
    + service Gui    | label: keys         | + child nitpicker
    + service Contacts                     | + child contacts
    + service Gui                          | + child wm
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start keyboard | caps: 300 | ram: 48M
[phone_affinity shell]  + binary faenschterli_keyboard
  + config
    + libc    | stdout: /dev/log | stderr: /dev/log
    + pthread | placement: all-cpus
    + vfs     | + dir dev | + log
  + route
    + service Gui   | + child wm
    + service Event | + child nitpicker
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start runtime | caps: 1000 | ram: 200M
[phone_affinity apps]  . the running apps, started and stopped by the shell
  + binary init
  + route
    + service ROM      | label: config               | + child report_rom
    + service ROM      | label: phone -> call_state  | + child report_rom
    + service ROM      | label: phone -> call_log    | + child report_rom
    + service ROM      | label: messages -> messages | + child report_rom
    + service Report                                 | + child report_rom
    + service Gui                                    | + child wm
    + service Contacts                               | + child contacts
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start contacts | caps: 200 | ram: 4M
[phone_affinity services]  . the contacts, in RAM until the next start
  + binary contacts_service
  + provides | + service Contacts
  + config
[phone_contacts_vfs]    + policy | label_prefix: faenschterli
    + policy | label_prefix: runtime -> phone    | read: yes
    + policy | label_prefix: runtime -> messages | read: yes
    + policy | label_prefix: runtime -> contacts | manage: yes
  + route
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start modem_link | caps: 200 | ram: 4M
[phone_affinity services]  + config | attach_apn: internet
  + route
    + service ROM    | label: modem_state  | + child report_rom
    + service ROM    | label: call_request | + child report_rom
    + service ROM    | label: call_action  | + child report_rom
    + service ROM    | label: data_request | + child report_rom
    + service ROM    | label: sms_config   | + child report_rom
    + service Report                       | + child report_rom
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start call_log | caps: 200 | ram: 4M
[phone_affinity services]  + config
    + vfs | + ram
  + route
    + service ROM    | label: modem_state | + child report_rom
    + service ROM    | label: phone_view  | + child report_rom
    + service ROM    | label: call_request | + child report_rom
    + service ROM    | label: call_action  | + child report_rom
    + service ROM    | label: ui_state    | + child report_rom
    + service Report                      | + child report_rom
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start sms_store | caps: 200 | ram: 8M
[phone_affinity services]  + config
    + vfs | + ram
  + route
    + service ROM    | label: modem_state   | + child report_rom
    + service ROM    | label: sms_request   | + child report_rom
    + service ROM    | label: messages_view | + child report_rom
    + service ROM    | label: ui_state      | + child report_rom
    + service Report                        | + child report_rom
[phone_rom_route]    + any-service
      + parent
      + any-child

+ start notifications | caps: 100 | ram: 2M
[phone_affinity services]  + route
    + service ROM    | label: call_log | + child report_rom
    + service ROM    | label: messages | + child report_rom
    + service Report                   | + child report_rom
[phone_rom_route]    + any-service
      + parent
      + any-child
}]
}


proc phone_stub_node { } {
	return [subst {
+ start modem | caps: 100 | ram: 2M
[phone_affinity services]  . a modem without a modem: F6 rings, F7 delivers an SMS
  + binary modem_stub
  + route
    + service ROM | label: config        | + child report_rom
    + service ROM | label: stub_control  | + child report_rom
    + service ROM | label: stub_settings | [phone_file stub_settings]
    + service Gui | label: input         | + child nitpicker
    + service Report                     | + child report_rom
[phone_rom_route]    + any-service
      + parent
      + any-child
}]
}


#
# The files of the phone, into the directory 'dir': the catalog of the
# installed apps (hand-written until 'lf' installs them), the stub's
# settings, the fonts
#
proc phone_files { dir } {

	set fd [open $dir/catalog w]
	puts $fd {catalog
+ app phone    | title: Phone    | binary: phone    | ram: 64M | caps: 300 | color: #43a047
+ app messages | title: Messages | binary: messages | ram: 64M | caps: 300 | color: #1e88e5
+ app contacts | title: Contacts | binary: contacts | ram: 64M | caps: 300 | color: #fb8c00
-}
	close $fd

	set fd [open $dir/stub_settings w]
	puts $fd "stub_settings | hotkeys: yes\n-"
	close $fd

	foreach font { LiberationSans-Regular.ttf LiberationMono-Regular.ttf } {
		copy_file [host_font $font] $dir/$font }
}
