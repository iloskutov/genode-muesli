#
# Parts of the fxt_trace tests (Linux and Qemu)
#
# Two 'dummy' components, dummy_a and dummy_b, sleep 100 ms twenty times
# (Timer RPCs and signals) and log "done". fxt_trace traces dummy_a and
# the timer ('processes', the timer with its parent).
#

set fxt_sleeps ""
for {set i 0} {$i < 20} {incr i} { append fxt_sleeps "    + sleep | ms: 100\n" }

proc fxt_dummy { name { cpu 0 } } {
	global fxt_sleeps
	return [string cat "
+ start $name
  + affinity | xpos: $cpu
  + binary dummy
  + config
" $fxt_sleeps "    + log | string: done
    + sleep_forever
  + route
    + service Timer | + child timer
    + any-service   | + parent
"] }

#
# Check the trace file with tool/fxt_check, the arguments as there
#
proc fxt_check { file args } {
	if {![file exists $file]} {
		puts stderr "Error: no trace file $file"
		exit 1 }

	if {[catch { exec [genode_dir]/repos/muesli/tool/fxt_check $file {*}$args } result]} {
		puts stderr "Error: $result"
		exit 1 }

	puts $result
	return $result
}
