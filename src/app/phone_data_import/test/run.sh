#!/bin/bash
#
# Cases of the host test of phone_data_import
#
#   run.sh <phone_data_import> <build dir>
#
# Each run uses a new directory below <build dir>; nothing is removed.
#
set -uo pipefail

tool=$1
base=$2/run.$(date +%s%N)
src=$base/src
target=$base/data/device
mkdir -p "$src"/efs "$src"/modem_userdata/replay "$src"/persist/modem "$base"/data

fails=0
pass() { echo "PASS $1"; }
fail() { echo "FAIL $1"; fails=$((fails + 1)); }

gen() { python3 -I -c "import random,sys; random.seed($2); sys.stdout.buffer.write(random.randbytes($1))"; }
gen 524288 1 > "$src"/efs/nv_normal.bin
gen 524288 2 > "$src"/efs/nv_protected.bin
gen 64     3 > "$src"/persist/modem/cpsha
gen 65536  4 > "$src"/modem_userdata/replay/dds.bin

cat > "$base"/dt.dts <<'EOF'
/dts-v1/;
/ {
	model = "test";
	chosen {
		bootargs = "earlycon=exynos4210,0x10a00000 androidboot.serialno=TEST";
		plat { rfid = <0x01020304>; };
		config {
			imei1 = "351234567890123";
			imei2 = "351234567890124";
		};
	};
	soc@0 { chosen { bootargs = "not this one"; }; };
};
EOF
dtc -q -I dts -O dtb -o "$src"/boot_dtb "$base"/dt.dts
# the ROMs of core are a multiple of 4 KiB
truncate -s 8192 "$src"/boot_dtb
# as the boot loader pads it: nulls, then a last character
{ printf 'androidboot.hardware = "panther"\nandroidboot.revision = "MP1.0"\n'
  head -c 3000 /dev/zero; printf '\n'; } > "$src"/boot_config
truncate -s 4096 "$src"/boot_config

# missing source: nothing is written
mv "$src"/persist/modem/cpsha "$src"/cpsha.away
out=$("$tool" import "$src" "$target"); rc=$?
mv "$src"/cpsha.away "$src"/persist/modem/cpsha
[ $rc -ne 0 ] && grep -q "phone_data_import: cannot read persist/modem/cpsha" <<<"$out" && [ ! -e "$target" ] \
	&& pass "missing source refused, nothing written" || fail "missing source: $out"

# import
out=$("$tool" import "$src" "$target"); rc=$?
[ $rc -eq 0 ] && grep -q "phone_data_import: imported 11 files" <<<"$out" \
	&& pass "import: $out" || fail "import: $out"

same() { cmp -s "$1" "$2" && pass "$3" || fail "$3"; }
same "$src"/efs/nv_normal.bin             "$target"/efs/nv_normal.bin             "nv_normal.bin"
same "$src"/efs/nv_protected.bin          "$target"/efs/nv_protected.bin          "nv_protected.bin"
same "$src"/persist/modem/cpsha           "$target"/persist/cpsha                 "cpsha"
same "$src"/modem_userdata/replay/dds.bin "$target"/modem_userdata/replay/dds.bin "dds.bin"

for f in nv_normal.bin nv_protected.bin; do
	want=$({ cat "$src"/efs/$f; printf Samsung_SIT_RIL; } | md5sum | cut -d' ' -f1)
	[ "$(cat "$target"/efs/$f.md5)" = "$want" ] && pass "$f.md5" || fail "$f.md5"
done

[ "$(cat "$target"/cmdline)" = "earlycon=exynos4210,0x10a00000 androidboot.serialno=TEST" ] \
 && [ "$(tail -c1 "$target"/cmdline | od -An -c | tr -d ' ')" = '\n' ] \
	&& pass "cmdline with a newline" || fail "cmdline"
printf '351234567890123\0' | cmp -s - "$target"/devicetree/imei1 && pass "imei1 with its null" || fail "imei1"
printf '351234567890124\0' | cmp -s - "$target"/devicetree/imei2 && pass "imei2" || fail "imei2"
printf '\1\2\3\4' | cmp -s - "$target"/devicetree/rfid && pass "rfid" || fail "rfid"
printf 'androidboot.hardware = "panther"\nandroidboot.revision = "MP1.0"\n' | cmp -s - "$target"/bootconfig \
	&& pass "bootconfig without the nulls" || fail "bootconfig"
[ "$(head -1 "$target"/MANIFEST)" = "format 1" ] && [ "$(grep -c '^file ' "$target"/MANIFEST)" = 11 ] \
	&& pass "MANIFEST" || fail "MANIFEST"
grep -q "351234567890123" <<<"$out" && fail "IMEI in the output" || pass "no IMEI in the output"

# check
out=$("$tool" check "$src" "$target"); rc=$?
[ $rc -eq 0 ] && grep -q "phone_data_import: all as imported (11 files)" <<<"$out" \
	&& pass "check: $out" || fail "check: $out"

# a changed byte on the phone
printf 'X' | dd of="$src"/efs/nv_normal.bin bs=1 seek=1000 conv=notrunc status=none
out=$("$tool" check "$src" "$target"); rc=$?
[ $rc -eq 1 ] && grep -q "phone_data_import: differs from the phone: efs/nv_normal.bin, efs/nv_normal.bin.md5" <<<"$out" \
	&& pass "check after a change: $out" || fail "check after a change: $out"

# import again replaces the former data
out=$("$tool" import "$src" "$target"); rc=$?
out2=$("$tool" check "$src" "$target"); rc2=$?
[ $rc -eq 0 ] && [ $rc2 -eq 0 ] && [ ! -e "$target.new" ] \
	&& pass "import again, check" || fail "import again: $out / $out2"

# the sensors' calibration: the tree persist/sensors, when the phone has it
mkdir -p "$src"/persist/sensors/registry/sub
gen 300 5 > "$src"/persist/sensors/registry/sensors_cal.reg
gen 20  6 > "$src"/persist/sensors/registry/sub/als.json
: > "$src"/persist/sensors/empty
out=$("$tool" import "$src" "$target"); rc=$?
[ $rc -eq 0 ] && grep -q "phone_data_import: imported 14 files" <<<"$out" \
	&& pass "import with sensors: $out" || fail "import with sensors: $out"
same "$src"/persist/sensors/registry/sensors_cal.reg "$target"/persist/sensors/registry/sensors_cal.reg "sensors_cal.reg"
same "$src"/persist/sensors/registry/sub/als.json    "$target"/persist/sensors/registry/sub/als.json    "nested sensor file"
same "$src"/persist/sensors/empty                    "$target"/persist/sensors/empty                    "empty sensor file"
out=$("$tool" check "$src" "$target"); rc=$?
[ $rc -eq 0 ] && grep -q "all as imported (14 files)" <<<"$out" \
	&& pass "check with sensors" || fail "check with sensors: $out"
printf 'Y' | dd of="$src"/persist/sensors/registry/sub/als.json bs=1 seek=3 conv=notrunc status=none
out=$("$tool" check "$src" "$target"); rc=$?
[ $rc -eq 1 ] && grep -q "differs from the phone: persist/sensors/registry/sub/als.json" <<<"$out" \
	&& pass "check after a sensor change" || fail "check after a sensor change: $out"

# no phone data
out=$("$tool" check "$src" "$base"/data/none); rc=$?
[ $rc -eq 1 ] && grep -q "no phone data" <<<"$out" && pass "check without data" || fail "check without data: $out"

echo "$([ $fails -eq 0 ] && echo PASS || echo FAIL): $fails failed"
exit $((fails > 0))
