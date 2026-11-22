#
# The board configuration of the Google Pixel 7: the devices and pins of
# each driver of the MüesliOS image
#
# 'pixel_platform_node' and 'pixel_pio_node' return the start nodes (HID)
# of the platform driver and of the pin driver 'gs201_pio' with the
# policies of the drivers named, of
#
#   exynos_fb ft3658_touch gs201_keys exynos_ufs pixel_modem pixel_audio
#   gs201_i2c exynos_usb_gadget
#
# 'gs201_i2c' is the bus of the PMIC's Type-C controller (hsi2c13), which
# the USB gadget driver 'exynos_usb_gadget' asks for the cable.
#
# The platform driver also serves the clock of the PMIC as Rtc service and
# sets the clocks of the CPU clusters ('cpufreq'), as 'cpu_placer' asks
# ('pixel_cpu_placer_node', with the report_rom policies of
# 'pixel_cpu_placer_report_policies' at a 'report_rom').
#

#
# The devices of each driver, and the GPIO banks its pins are on
#
set pixel_devices {
	exynos_fb    { dpu dsim0 }
	ft3658_touch { spi0 }
	exynos_ufs   { ufs }
	pixel_modem  { pcie0 sysmmu_hsi1 cp_shmem }
	pixel_audio  { gsa s2mpu_gsa aoc aoc_mbox0 aoc_mbox1 aoc_mbox2 spi7 }
	gs201_i2c    { hsi2c13 }
	exynos_usb_gadget { usb usb_phy }
}

set pixel_gpio_banks {
	exynos_fb    { gpio_alive }
	ft3658_touch { gpio_alive gpio_peric1 }
	gs201_keys   { gpio_alive gpio_far_alive }
	pixel_modem  { gpio_alive gpio_far_alive gpio_hsi1 }
	pixel_audio  { gpio_far_alive gpio_peric0 gpio_peric1 }
	gs201_i2c    { gpio_peric1 }
}

#
# The pins of each driver: the pin driver's declarations and its policies
#
set pixel_pins {
	exynos_fb {
    + out panel_reset  | bank: gpa7  | index: 1 | default: yes
	} ft3658_touch {
    + select spi0_clk  | bank: gpp20 | index: 0 | function: 3
    + select spi0_mosi | bank: gpp20 | index: 1 | function: 3
    + select spi0_miso | bank: gpp20 | index: 2 | function: 3
    + out touch_reset  | bank: gpp23 | index: 2 | default: yes
    + out spi0_cs      | bank: gpp20 | index: 3 | default: yes
    + in  touch_int    | bank: gpa7  | index: 0 | irq: falling
	} gs201_keys {
    + in  power        | bank: gpa10 | index: 0 | irq: edges | pull: up
    + in  vol_up       | bank: gpa8  | index: 5 | irq: edges
    + in  vol_down     | bank: gpa10 | index: 1 | irq: edges | pull: up
	} pixel_modem {
    + out    pcie0_perst     | bank: gph0 | index: 0 | default: no
    + select pcie0_clkreq    | bank: gph0 | index: 1 | function: 2 | pull: up
    + out    ap2cp_wakeup    | bank: gph0 | index: 2 | default: no
    + out    ap2cp_dump_noti | bank: gph0 | index: 3 | default: no
    + out    ap2cp_ap_active | bank: gph1 | index: 1 | default: no
    + out    ap2cp_cp_pwr    | bank: gph1 | index: 2 | default: no
    + out    ap2cp_nreset    | bank: gph1 | index: 3 | default: no
    + out    ap2cp_cp_wrst_n | bank: gph1 | index: 6 | default: no
    + out    ap2cp_pm_wrst_n | bank: gpa0 | index: 3 | default: no
    + in     cp2ap_cp_wrst_n | bank: gpa0 | index: 2 | pull: down | irq: edges
    + in     cp2ap_ps_hold   | bank: gpa8 | index: 2 | pull: down
    + in     cp2ap_wakeup    | bank: gpa8 | index: 3 | pull: down | irq: edges
    + in     cp2ap_active    | bank: gpa8 | index: 4 | pull: down | irq: edges
	} pixel_audio {
    + select spi7_clk    | bank: gpp14 | index: 0 | function: 3
    + select spi7_mosi   | bank: gpp14 | index: 1 | function: 3
    + select spi7_miso   | bank: gpp14 | index: 2 | function: 3 | pull: down
    + out    amp_l_cs    | bank: gpp14 | index: 3 | default: yes
    + out    amp_r_cs    | bank: gpp22 | index: 1 | default: yes
    + out    amp_l_reset | bank: gpp17 | index: 1 | default: no
    + out    amp_r_reset | bank: gpp25 | index: 2 | default: no
    + in     amp_l_int   | bank: gpa6  | index: 3 | irq: high
    + in     amp_r_int   | bank: gpa8  | index: 6 | irq: high
	} gs201_i2c {
    + select hsi2c13_scl | bank: gpp25 | index: 0 | function: 2
    + select hsi2c13_sda | bank: gpp25 | index: 1 | function: 2
	}
}

#
# The sessions of each driver at the pin driver: a pin by its bank and
# index, an interrupt session of a pin by its GIC interrupt
#
set pixel_pin_policies {
	exynos_fb {
    + policy | label: exynos_fb -> gpa7-1     | pin: panel_reset
	} ft3658_touch {
    + policy | label: ft3658_touch -> gpp23-2 | pin: touch_reset
    + policy | label: ft3658_touch -> gpp20-3 | pin: spi0_cs
    + policy | label: ft3658_touch -> 84      | pin: touch_int
	} gs201_keys {
    + policy | label: gs201_keys -> power     | pin: power
    + policy | label: gs201_keys -> vol_up    | pin: vol_up
    + policy | label: gs201_keys -> vol_down  | pin: vol_down
	} pixel_modem {
    + policy | label: pixel_modem -> gph0-0 | pin: pcie0_perst
    + policy | label: pixel_modem -> gph0-2 | pin: ap2cp_wakeup
    + policy | label: pixel_modem -> gph0-3 | pin: ap2cp_dump_noti
    + policy | label: pixel_modem -> gph1-1 | pin: ap2cp_ap_active
    + policy | label: pixel_modem -> gph1-2 | pin: ap2cp_cp_pwr
    + policy | label: pixel_modem -> gph1-3 | pin: ap2cp_nreset
    + policy | label: pixel_modem -> gph1-6 | pin: ap2cp_cp_wrst_n
    + policy | label: pixel_modem -> gpa0-3 | pin: ap2cp_pm_wrst_n
    + policy | label: pixel_modem -> gpa0-2 | pin: cp2ap_cp_wrst_n
    + policy | label: pixel_modem -> gpa8-2 | pin: cp2ap_ps_hold
    + policy | label: pixel_modem -> gpa8-3 | pin: cp2ap_wakeup
    + policy | label: pixel_modem -> gpa8-4 | pin: cp2ap_active
    + policy | label: pixel_modem -> 34     | pin: cp2ap_cp_wrst_n
    + policy | label: pixel_modem -> 91     | pin: cp2ap_wakeup
    + policy | label: pixel_modem -> 92     | pin: cp2ap_active
	} pixel_audio {
    + policy | label: pixel_audio -> gpp14-3 | pin: amp_l_cs
    + policy | label: pixel_audio -> gpp22-1 | pin: amp_r_cs
    + policy | label: pixel_audio -> gpp17-1 | pin: amp_l_reset
    + policy | label: pixel_audio -> gpp25-2 | pin: amp_r_reset
    + policy | label: pixel_audio -> 79      | pin: amp_l_int
    + policy | label: pixel_audio -> 94      | pin: amp_r_int
	}
}


#
# The lines of a dict entry, without the leading and trailing blank lines
#
proc pixel_lines { dict driver } {
	if {![dict exists $dict $driver]} { return "" }
	set out ""
	foreach line [split [dict get $dict $driver] "\n"] {
		if {[string trim $line] ne ""} { append out "$line\n" } }
	return $out
}


proc pixel_platform_node { drivers } {

	set banks {}
	foreach driver $drivers {
		if {[dict exists $::pixel_gpio_banks $driver]} {
			foreach bank [dict get $::pixel_gpio_banks $driver] {
				if {[lsearch $banks $bank] < 0} { lappend banks $bank } } } }

	set policies "    + policy | label_prefix: gs201_pio | info: yes\n"
	foreach bank [lsort $banks] { append policies "      + device $bank\n" }

	foreach driver $drivers {
		if {![dict exists $::pixel_devices $driver]} { continue }
		append policies "    + policy | label_prefix: $driver | info: yes\n"
		foreach device [dict get $::pixel_devices $driver] {
			append policies "      + device $device\n" } }

	return [string cat {
+ start platform | caps: 200 | ram: 2M | managing_system: yes
  + binary gs201_platform
  + provides
    + service Platform
    + service Dma
    + service Rtc
  + config | rtc: yes | cpufreq: yes
} $policies {  + route
    + service ROM    | label: cpufreq_request | + child report_rom
    + service Report | + child report_rom
    + service Timer  | + child timer
    + any-service    | + parent
}]
}


#
# Thread placement and clocks: the classes with the capacities measured on
# the phone (run/cpu_capacity_pixel of the WIP tree, 2026-10-17), the
# clusters of the platform driver; without a temperature, mid and big stay
# below their highest clocks. Threads start on CPU 0, cpu_placer moves them
# by their load. It needs the parent's TRACE and Cpu_control services.
#
proc pixel_cpu_placer_node { } {
	return {
+ start cpu_placer | caps: 200 | ram: 4M
  + config | period_ms: 20 | placement_periods: 5 | cpufreq: yes | load_log_ms: 10000
    + class | name: little | cpus: 0-3 | capacity: 367  | max_khz: 1803000
    + class | name: mid    | cpus: 4-5 | capacity: 846  | max_khz: 2348000
    + class | name: big    | cpus: 6-7 | capacity: 1024 | max_khz: 2850000
    + cluster | id: 2 | floor_khz: 300000 | ceiling_khz: 1803000
    + cluster | id: 3 | floor_khz: 400000 | ceiling_khz: 2348000 | blind_ceiling_khz: 1999000
    + cluster | id: 4 | floor_khz: 500000 | ceiling_khz: 2850000 | blind_ceiling_khz: 2048000
    + component | label_prefix: | policy: performance
  + route
    + service TRACE  | + parent | label:
    + service Cpu_control | + parent
    + service ROM    | label: cpufreq | + child report_rom
    + service Report | + child report_rom
    + service Timer  | + child timer
    + any-service    | + parent
} }

proc pixel_cpu_placer_report_policies { } {
	return [join {
		"    + policy | label: cpu_placer -> cpufreq       | report: platform -> cpufreq"
		"    + policy | label: platform -> cpufreq_request | report: cpu_placer -> cpufreq_request"
		""} "\n"] }


proc pixel_pio_node { drivers } {

	set pins ""
	set policies ""
	foreach driver $drivers {
		append pins     [pixel_lines $::pixel_pins          $driver]
		append policies [pixel_lines $::pixel_pin_policies $driver] }

	return [string cat {
+ start gs201_pio | caps: 150 | ram: 2M
  + provides
    + service Pin_state
    + service Pin_control
    + service IRQ
  + config
} $pins $policies {  + route
    + service Platform | + child platform
    + any-service      | + parent
}]
}
