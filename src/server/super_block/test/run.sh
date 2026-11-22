#!/bin/bash
#
# Host test of the super partition parser (include/mueslios/lp_metadata.h)
#
#   make -C repos/muesli/src/server/super_block/test
#
# Builds super images with lpmake (version 10.0 and, with --virtual-ab,
# 10.2) from two ext4 images: a real Android logical partition when
# REAL_IMG names one (e.g., a vendor_dlkm image of the phone) and a small
# one made here. The parser must find both, and the
# bytes it maps for each must equal the source image.
#
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

real=${REAL_IMG:-}

for t in lpmake simg2img mkfs.ext4; do
	command -v $t >/dev/null || { echo "missing host tool: $t"; exit 1; }
done

mkdir -p "$work/root/bin"
echo "fake cbd" > "$work/root/bin/cbd"
mkfs.ext4 -q -F -L system -b 4096 -d "$work/root" "$work/system.img" 8M

images=(system_a="$work/system.img")
if [ -n "$real" ] && [ -f "$real" ]; then
	images+=(vendor_dlkm_a="$real")
else
	echo "note: no REAL_IMG, testing with the made one only"
fi

status=0
for variant in v10.0 v10.2; do
	args=(--metadata-size 65536 --super-name super --metadata-slots 3
	      --device-size auto --group main_a:0 --group main_b:0 --sparse
	      --output "$work/super.simg")
	[ $variant = v10.2 ] && args+=(--virtual-ab)

	for i in "${images[@]}"; do
		name=${i%%=*}; file=${i#*=}
		size=$(stat -c %s "$file")
		args+=(--partition "$name:readonly:$size:main_a" --image "$name=$file")
		args+=(--partition "${name%_a}_b:readonly:0:main_b")
	done

	lpmake "${args[@]}" >/dev/null
	simg2img "$work/super.simg" "$work/super.img"
	rm -f "$work/super.simg"

	mkdir -p "$work/out.$variant"
	echo "== $variant"
	"$here/test_lp_metadata" "$work/super.img" "$work/out.$variant" || status=1

	for i in "${images[@]}"; do
		name=${i%%=*}; file=${i#*=}
		size=$(stat -c %s "$file")
		if cmp -n "$size" "$file" "$work/out.$variant/$name.img"; then
			echo "ok $variant $name: $size bytes equal"
		else
			echo "FAIL $variant $name differs"; status=1
		fi
	done
	rm -f "$work/super.img"
done
exit $status
