#
# The fonts of the UI, taken from the host: Liberation Sans and Mono
#
# 'host_font <file>' returns the path of a font file of the host, wherever
# its distribution keeps the Liberation fonts.
#

proc host_font { file } {
	foreach dir { /usr/share/fonts/liberation-fonts
	              /usr/share/fonts/truetype/liberation
	              /usr/share/fonts/liberation
	              /usr/share/fonts/liberation-sans
	              /usr/share/fonts/liberation-mono
	              /usr/share/fonts/TTF } {
		if {[file exists $dir/$file]} { return $dir/$file } }

	puts stderr "Error: font '$file' not found, install the Liberation fonts"
	exit 1
}
