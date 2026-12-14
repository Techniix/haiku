#!/bin/sh
# Builds the static i386 libc test programs (batch 18, roadmap R13b PR 4):
#
#   build-i386-libc-tests.sh <output.tar.gz> <host cc> <pins file>
#       <download cache dir> <test source dir> <program...>
#
# Each linux/<program>.c is built with -m32 -static against Debian 13's
# i386 glibc (the "dev-i386" layer of debian.pins since R14: libc6-dev,
# libgcc-14-dev, linux-libc-dev and the rest, pinned by pool path and
# SHA-256; update-debian-pins.py resolves them) as i386.<program>; the archive holds them, and the image extracts
# it beside the other test programs, where renguin_test runs them with
# linux/expected.txt's i386.<program> lines. The build host needs no 32-bit
# multilib: the packages are unpacked (by unpack-deb.py, no maintainer
# scripts) into a sysroot used only for the build. Downloads (5 MB) are
# kept in the cache directory, shared with build-debian-root.sh. Nothing of it is kept in the git tree; the
# programs exist only in harness images, which are never distributed.
set -e
umask 022

output=$1
hostCC=$2
pins=$3
cache=$4/debian
sources=$5
shift 5
unpackDeb=$(dirname "$0")/unpack-deb.py

mirror=${RENGUIN_DEBIAN_MIRROR:-https://deb.debian.org/debian}
snapshot=$(sed -n 's/^snapshot //p' "$pins")
mkdir -p "$cache"

work=$(mktemp -d "${TMPDIR:-/tmp}/renguin-i386.XXXXXX")
trap 'rm -rf "$work"' EXIT
sysroot=$work/sysroot
out=$work/out
mkdir -p "$sysroot" "$out"

[ -n "$(grep "^dev-i386 " "$pins")" ] || {
	echo "build-i386-libc-tests.sh: no dev-i386 lines in $pins" >&2
	exit 1
}
grep "^dev-i386 " "$pins" | while read -r _ path sum; do
	file=$cache/$(basename "$path")
	if [ ! -f "$file" ]; then
		if ! wget -q --timeout 60 -O "$file.part" "$mirror/$path"; then
			echo "build-i386-libc-tests.sh: $path is not on $mirror;" \
				"trying snapshot.debian.org ($snapshot)" >&2
			wget -q --timeout 120 -O "$file.part" \
				"https://snapshot.debian.org/archive/debian/$snapshot/$path" \
				|| { rm -f "$file.part"; echo "cannot fetch $path" >&2;
					exit 1; }
		fi
		mv "$file.part" "$file"
	fi
	if [ "$(sha256sum "$file" | cut -d' ' -f1)" != "$sum" ]; then
		echo "build-i386-libc-tests.sh: $(basename "$path") does not match" \
			"its pinned SHA-256" >&2
		rm -f "$file"
		exit 1
	fi
	python3 -I "$unpackDeb" "$file" "$sysroot"
done
python3 -I "$unpackDeb" --check "$sysroot"

gccDir=$(ls -d "$sysroot"/usr/lib/gcc/i686-linux-gnu/* | sort | tail -1)
for program in "$@"; do
	# R16 PR 4: wine_layout is linked where Wine's i386 wine-preloader is
	# (0x7d400000), outside the ranges the preloader reserves
	extra=
	[ "$program" = wine_layout ] && extra=-Wl,-Ttext-segment=0x7d400000
	$hostCC -m32 --sysroot="$sysroot" -static -O2 -pthread \
		-B"$sysroot/usr/lib/i386-linux-gnu" -B"$gccDir" -L"$gccDir" \
		-L"$sysroot/usr/lib/i386-linux-gnu" -Wl,--build-id=none $extra \
		-o "$out/i386.$program" "$sources/$program.c"
done

tar -C "$out" -czf "$output.part" .
mv "$output.part" "$output"
