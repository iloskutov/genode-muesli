#
# The image of SCULPT (from the environment, as 'make run/... SCULPT=...'):
# mueslios by default, or mueslios_dev for testing on the device, which is
# sculpt/mueslios-<board>.sculpt with the lines of
# sculpt/mueslios_dev-<board>.sculpt added, its 'deploy:' in place of the
# base's. sculpt.run reads the ingredients only once, into
# '_sculpt_ingredients', so the merged lines are given there.
#

if {![info exists ::env(SCULPT)]} { set ::env(SCULPT) mueslios }

proc mueslios_sculpt_lines { name } {
	set fh [open [select_from_repositories sculpt/$name-[board].sculpt] "RDONLY"]
	set lines [split [read $fh] "\n"]
	close $fh
	return $lines
}

if {$::env(SCULPT) == "mueslios_dev"} {
	set _sculpt_ingredients {}
	foreach line [mueslios_sculpt_lines mueslios] {
		if {![regexp {^deploy:} $line]} { lappend _sculpt_ingredients $line } }
	lappend _sculpt_ingredients {*}[mueslios_sculpt_lines mueslios_dev]
} elseif {$::env(SCULPT) != "mueslios"} {
	puts stderr "Error: SCULPT=$::env(SCULPT): mueslios or mueslios_dev"
	exit 1
}
