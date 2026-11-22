#!/bin/bash
#
# Host test of tool/proprietary_bundle and proprietary_import: a bundle
# from a factory image (ELF closure by DT_NEEDED, bionic as a symlink into a
# compressed APEX, the RIL library by its property, globs, trees), the
# import, a re-import keeping files pushed by hand, rollback, refusals
# (another device, a damaged bundle, an unsafe path), an interrupted swap,
# an untested build
#
set -uo pipefail

imp=$(realpath "$1")
tool=$(realpath "$(dirname "$0")/../../../../tool/proprietary_bundle")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

checks=0 failures=0
check() {  # check <description> <command...>
	local what=$1; shift
	checks=$((checks + 1))
	if "$@"; then echo "ok   $what"; else echo "FAIL $what"; failures=$((failures + 1)); fi
}

#
# The phone's files, made into a factory image by 'factory' below
#
t=$work/tree
mkdir -p $t/vendor/bin $t/vendor/lib64 $t/vendor/etc/init $t/vendor/firmware/cc/sub \
         $t/system/lib64 $t/system/apex $work/apex_root/lib64/bionic

cat > $work/b.c <<'C'
int b(void) { return 2; }
C
cat > $work/a.c <<'C'
int b(void); int a(void) { return b(); }
C
cat > $work/d.c <<'C'
int a(void); int main(void) { return a(); }
C
cat > $work/c.c <<'C'
int c(void) { return 3; }
C
gcc -shared -fPIC -o $work/apex_root/lib64/bionic/libc.so $work/c.c -nostdlib
gcc -shared -fPIC -o $t/vendor/lib64/libb.so $work/b.c -nostdlib -L$work/apex_root/lib64/bionic -lc
gcc -shared -fPIC -o $t/vendor/lib64/libsitril.so $work/a.c -nostdlib -L$t/vendor/lib64 -lb
gcc -o $t/vendor/bin/cbd $work/d.c -nostdlib -Wl,--unresolved-symbols=ignore-all \
    -L$t/vendor/lib64 -lsitril
ln -s /apex/com.android.runtime/lib64/bionic/libc.so $t/system/lib64/libc.so

# the runtime APEX, compressed: capex(zip) -> original_apex(zip) -> ext4
mke2fs -q -t ext4 -b 4096 -d $work/apex_root $work/payload.img 1M
python3 -I - "$work" "$t/system/apex/com.android.runtime.capex" <<'P'
import io, sys, zipfile
work, out = sys.argv[1], sys.argv[2]
inner = io.BytesIO()
with zipfile.ZipFile(inner, 'w') as z:
	z.write(work + '/payload.img', 'apex_payload.img')
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
	z.writestr('original_apex', inner.getvalue())
P

echo "service cbd /vendor/bin/cbd" > $t/vendor/etc/init/cbd.rc
echo "fw"   > $t/vendor/firmware/fw.bin
echo "cal1" > $t/vendor/firmware/cal_A
echo "cal2" > $t/vendor/firmware/cal_B
echo "cc a" > $t/vendor/firmware/cc/a.pb
echo "cc b" > $t/vendor/firmware/cc/sub/b.pb
fp=test/panther/panther:17/T1/1:user/release-keys
cat > $t/vendor/build.prop <<P
ro.product.vendor.device=panther
ro.vendor.build.fingerprint=$fp
vendor.rild.libpath=libsitril.so
P

cat > $work/recipe <<R
device panther
tested $fp
init /vendor/etc/init/cbd.rc
prop vendor.rild.libpath
file /vendor/firmware/fw.bin
file /vendor/firmware/cal_*
tree /vendor/firmware/cc
by_hand vendor/etc/voice_tuning
R

# factory <zip>: the tree as Google's factory image, the images ext4, system
# as root
factory() {
	local d=$work/factory r=$work/factory/sysroot
	rm -rf $d && mkdir -p $d/panther-t/img $r/vendor $r/system_ext $r/apex $work/empty
	cp -a $t/system $r/
	mke2fs -q -t ext4 -b 4096 -d $r          $d/panther-t/img/system.img 8M
	mke2fs -q -t ext4 -b 4096 -d $t/vendor   $d/panther-t/img/vendor.img 8M
	mke2fs -q -t ext4 -b 4096 -d $work/empty $d/panther-t/img/system_ext.img 1M
	python3 -I - $d/panther-t "$1" <<'Z'
import os, sys, zipfile
d, out = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(d + '/image-panther-t.zip', 'w') as z:
	for n in sorted(os.listdir(d + '/img')):
		z.write(d + '/img/' + n, n)
with zipfile.ZipFile(out, 'w') as z:
	z.write(d + '/image-panther-t.zip', 'panther-t/image-panther-t.zip')
Z
}

bundle=$work/data/b1.mpb target=$work/data/proprietary
mkdir -p $work/data

# 1: the bundle
factory $work/f1.zip
out=$("$tool" build $work/f1.zip --recipe $work/recipe --out $bundle 2>&1); rc=$?
echo "$out"
list=$(tar tf $bundle 2>/dev/null)
check "bundle built"                   [ $rc -eq 0 ]
check "MANIFEST first"                 [ "$(head -1 <<<"$list")" = MANIFEST ]
check "daemon of the init file"        grep -qx vendor/bin/cbd <<<"$list"
check "closure: libsitril, libb"       bash -c "grep -qx vendor/lib64/libsitril.so <<<'$list' && grep -qx vendor/lib64/libb.so <<<'$list'"
check "bionic through the symlink"     grep -qx system/lib64/libc.so <<<"$list"
check "bionic is the APEX's file"      cmp -s <(tar xOf $bundle system/lib64/libc.so) $work/apex_root/lib64/bionic/libc.so
check "glob and tree"                  bash -c "grep -qx vendor/firmware/cal_B <<<'$list' && grep -qx vendor/firmware/cc/sub/b.pb <<<'$list'"
check "manifest: tested"               bash -c "tar xOf $bundle MANIFEST | grep -qx 'tested yes'"
check "check passes"                   "$tool" check $bundle
python3 -I -c "import sys, zipfile; zipfile.ZipFile(sys.argv[1], 'w').writestr('x', 'y')" $work/other.zip
"$tool" build $work/other.zip --recipe $work/recipe --out $work/data/x.mpb > $work/out 2>&1; rc=$?
check "other zip refused"              bash -c "[ $rc -ne 0 ] && grep -q 'not a factory image' $work/out && [ ! -e $work/data/x.mpb ]"

# 2: first import
out=$("$imp" $bundle $target panther); rc=$?
echo "$out"
check "first import exit 0"            [ $rc -eq 0 ]
check "cbd copied, executable"         bash -c "cmp -s $t/vendor/bin/cbd $target/vendor/bin/cbd && [ -x $target/vendor/bin/cbd ]"
check "libc copied"                    cmp -s $work/apex_root/lib64/bionic/libc.so $target/system/lib64/libc.so
check "SOURCE fingerprint"             grep -qx "vendor_fingerprint $fp" $target/SOURCE
check "SOURCE lists fw, size, hash"    grep -qx "file vendor/firmware/fw.bin 3 $(sha256sum < $t/vendor/firmware/fw.bin | cut -d' ' -f1)" $target/SOURCE
check "SOURCE lists by_hand"           grep -qx "by_hand vendor/etc/voice_tuning" $target/SOURCE
check "no warning on tested build"     bash -c "! grep -q warning <<<'$out'"
check "no .new left"                   [ ! -e $target.new ]

# 3: files pushed by hand, a new build: re-import keeps them
mkdir -p $target/nv/efs $target/vendor/etc/voice_tuning
echo "nv"     > $target/nv/efs/nv_normal.bin
echo "tuning" > $target/vendor/etc/voice_tuning/t.bin
echo "fw v2"  > $t/vendor/firmware/fw.bin
factory $work/f2.zip
"$tool" build $work/f2.zip --recipe $work/recipe --out $work/data/b2.mpb > /dev/null
out=$("$imp" $work/data/b2.mpb $target panther); rc=$?
echo "$out"
check "re-import exit 0"               [ $rc -eq 0 ]
check "new firmware"                   grep -qx "fw v2" $target/vendor/firmware/fw.bin
check "NV pushed by hand kept"         grep -qx nv $target/nv/efs/nv_normal.bin
check "voice tuning kept"              grep -qx tuning $target/vendor/etc/voice_tuning/t.bin
check "2 files kept"                    grep -q "2 files kept" <<<"$out"
check "former set is .old"             grep -qx fw $target.old/vendor/firmware/fw.bin

# 4: rollback and back
"$imp" --rollback $target > /dev/null
check "rollback: old firmware"         grep -qx fw $target/vendor/firmware/fw.bin
"$imp" --rollback $target > /dev/null
check "rollback again: new firmware"   grep -qx "fw v2" $target/vendor/firmware/fw.bin

# 5: refusals leave everything as it was
tree_sum() { (cd "$1" && find . -type f | sort | xargs -d '\n' sha256sum) | sha256sum; }
before=$(tree_sum $target)

"$imp" $bundle $target sunfish > $work/out 2>&1; rc=$?
check "other device refused"           bash -c "[ $rc -ne 0 ] && grep -q \"device 'panther', this is 'sunfish'\" $work/out"

cp $bundle $work/data/bad.mpb
python3 -I - $work/data/bad.mpb <<'P'
import sys, tarfile
path = sys.argv[1]
with tarfile.open(path) as t:
	m = t.getmember('vendor/firmware/fw.bin')
with open(path, 'r+b') as f:
	f.seek(m.offset_data); b = f.read(1); f.seek(m.offset_data); f.write(bytes([b[0] ^ 1]))
P
"$imp" $work/data/bad.mpb $target panther > $work/out 2>&1; rc=$?
check "damaged file refused"           bash -c "[ $rc -ne 0 ] && grep -q 'wrong hash: vendor/firmware/fw.bin' $work/out"
check "tool check finds it"            bash -c "! '$tool' check $work/data/bad.mpb > /dev/null"

python3 -I - $work/data/evil.mpb <<'P'
import io, sys, tarfile
m = b'format 1\ndevice panther\ntested yes\nfile ' + b'0' * 64 + b' 1 644 ../escape\n'
with tarfile.open(sys.argv[1], 'w', format=tarfile.USTAR_FORMAT) as t:
	ti = tarfile.TarInfo('MANIFEST'); ti.size = len(m); t.addfile(ti, io.BytesIO(m))
P
"$imp" $work/data/evil.mpb $target panther > $work/out 2>&1; rc=$?
check "unsafe path refused"            bash -c "[ $rc -ne 0 ] && grep -q 'MANIFEST line' $work/out && [ ! -e $work/data/escape ]"

check "target unchanged by refusals"   [ "$(tree_sum $target)" = "$before" ]
check "no .new left by refusals"       [ ! -e $target.new ]

# 6: a swap interrupted after the target moved away
mv $target $target.old.tmp && rm -rf $target.old && mv $target.old.tmp $target.old
"$imp" $work/data/b2.mpb $target panther > $work/out 2>&1; rc=$?
check "interrupted swap recovered"     bash -c "[ $rc -eq 0 ] && grep -q 'restoring' $work/out"
check "hand files survived it"         grep -qx nv $target/nv/efs/nv_normal.bin

# 7: an untested build
sed -i "s|^ro.vendor.build.fingerprint=.*|ro.vendor.build.fingerprint=test/panther/panther:17/T2/2:user/release-keys|" $t/vendor/build.prop
factory $work/f3.zip
"$tool" build $work/f3.zip --recipe $work/recipe --out $work/data/b3.mpb > $work/out 2>&1
check "tool says untested"             grep -q UNTESTED $work/out
out=$("$imp" $work/data/b3.mpb $target panther); rc=$?
check "untested imported with warning" bash -c "[ $rc -eq 0 ] && grep -q 'warning: build .* is untested' <<<'$out'"

echo "$checks checks, $failures failed"
[ $failures -eq 0 ]
