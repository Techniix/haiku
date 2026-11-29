#!/bin/sh
# Builds libseccomp's own "live" tests for harness images (batch 17, R1c;
# docs/design/renguin-security-model.md section 8: libseccomp's test suite
# runs, and its pass count is recorded and never goes down):
#
#   build-libseccomp-tests.sh <output.tar.gz> <host cc> <pins file>
#       <download cache dir> <unpack-deb.py>
#
# The tests of libseccomp's release (tests/*-live-*.c with tests/util.c,
# and tools/scmp_api_level.c), from Debian 13's source tarball, built by the
# build host's compiler as static programs (the host's libc.a, as the other
# Renguin test programs) against Debian's libseccomp.a from libseccomp-dev,
# both pinned in libseccomp.pins. The archive holds one directory,
# libseccomp/: the programs, their *.tests files and scmp_api_level. The
# image extracts it beside the other test programs
# (/boot/system/non-packaged/data/renguin-tests); linux/libseccomp-live.c
# runs them as libseccomp's tests/regression does for live tests, and
# renguin_test reports the count (renguin.libseccomp_live). The bpf-sim
# tests are left out: they test libseccomp's generator against its own
# simulator, without the kernel, and need bash. Nothing of it is kept in
# the git tree; the files exist only in harness images, which are never
# distributed (libseccomp is LGPL-2.1).
set -e
umask 022

output=$1
hostCC=$2
pins=$3
cache=$4/libseccomp
unpackDeb=$5

mirror=${RENGUIN_DEBIAN_MIRROR:-https://deb.debian.org/debian}
snapshot=$(sed -n 's/^snapshot //p' "$pins")
mkdir -p "$cache"

work=$(mktemp -d "${TMPDIR:-/tmp}/renguin-libseccomp.XXXXXX")
trap 'rm -rf "$work"' EXIT

# fetch <kind>: the pinned file of that kind into the cache, checked
# (snapshot.debian.org when the mirror no longer has it)
fetch()
{
	line=$(grep "^$1 " "$pins")
	path=$(echo "$line" | cut -d' ' -f2)
	sum=$(echo "$line" | cut -d' ' -f3)
	file=$cache/$(basename "$path")
	if [ ! -f "$file" ]; then
		if ! wget -q --timeout 60 -O "$file.part" "$mirror/$path"; then
			echo "build-libseccomp-tests.sh: $path is not on $mirror;" \
				"trying snapshot.debian.org ($snapshot)" >&2
			wget -q --timeout 120 -O "$file.part" \
				"https://snapshot.debian.org/archive/debian/$snapshot/$path" \
				|| { rm -f "$file.part"; echo "cannot fetch $path" >&2;
					exit 1; }
		fi
		mv "$file.part" "$file"
	fi
	if [ "$(sha256sum "$file" | cut -d' ' -f1)" != "$sum" ]; then
		echo "build-libseccomp-tests.sh: $(basename "$path") does not" \
			"match its pinned SHA-256" >&2
		rm -f "$file"
		exit 1
	fi
	fetched=$file
}

fetch source
mkdir "$work/source"
tar -xzf "$fetched" -C "$work/source" --no-same-owner
source=$(echo "$work"/source/libseccomp-*)
[ -d "$source/tests" ] || { echo "no tests/ in $fetched" >&2; exit 1; }

fetch dev
mkdir "$work/dev"
python3 -I "$unpackDeb" "$fetched" "$work/dev"
library=$work/dev/usr/lib/x86_64-linux-gnu/libseccomp.a
include=$work/dev/usr/include

out=$work/out/libseccomp
mkdir -p "$out"
for test in "$source"/tests/*-live-*.c; do
	name=$(basename "$test" .c)
	# ($hostCC may carry options of its own, so it is not quoted.)
	$hostCC -O2 -static -pthread -I"$include" -I"$source/tests" \
		-Wl,--build-id=none -o "$out/$name" "$test" "$source/tests/util.c" \
		"$library"
	cp "$source/tests/$name.tests" "$out/"
done
$hostCC -O2 -static -I"$include" -Wl,--build-id=none \
	-o "$out/scmp_api_level" "$source/tools/scmp_api_level.c" "$library"
cp "$source/LICENSE" "$out/LICENSE" 2>/dev/null || true

tar -czf "$output.part" -C "$work/out" --owner=0 --group=0 libseccomp
mv "$output.part" "$output"
