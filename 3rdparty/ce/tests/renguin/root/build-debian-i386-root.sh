#!/bin/sh
# Builds the i386 test root (batch 18, roadmap R13b PR 5): dynamically
# linked i386 programs under Renguin.
#
#   build-debian-i386-root.sh <output.tar.gz> <host cc> <pins file>
#       <download cache dir> <test source dir>
#
# A minimal glibc root for i386 programs, nothing else: Debian 13's
# libc6:i386 and libgcc-s1:i386 (the "base" lines of debian-i386.pins,
# pinned by pool path and SHA-256; update-debian-pins.py resolves them),
# unpacked without dpkg by unpack-deb.py through merged-/usr links, so that
# the programs' interpreter /lib/ld-linux.so.2 and the multiarch directory
# /usr/lib/i386-linux-gnu are where Debian has them. No shell, no /etc
# beyond the packages' own files: renguin_test runs the programs in it
# through busybox's chroot from the Alpine root (as the Debian root's).
# The full multiarch root (i386 beside amd64) is R14.
#
# The test programs from <test source dir> (debian-i386/) go to
# /opt/renguin-tests: dynamic (the checks) and libplugin32.so (the library
# it loads with dlopen()), built by the host compiler with -m32 against
# the root's glibc and the "dev" lines' headers and link files (the same
# packages build-i386-libc-tests.sh uses; not installed). The build host
# needs no 32-bit multilib. Downloads (3 MB more) are kept in the cache
# directory, shared with build-i386-libc-tests.sh. Nothing of it is kept in
# the git tree; the files exist only in harness images, which are never
# distributed. The image extracts the archive at
# /boot/system/non-packaged/compat/linux-roots/debian-i386.
set -e
umask 022

output=$1
hostCC=$2
pins=$3
cache=$4/debian-i386
sources=$5
unpackDeb=$(dirname "$0")/unpack-deb.py

# The unpacker's containment test first, as build-debian-root.sh does.
sh "$(dirname "$0")/test-unpack-deb.sh" "$unpackDeb" > /dev/null || {
	sh "$(dirname "$0")/test-unpack-deb.sh" "$unpackDeb" >&2
	echo "build-debian-i386-root.sh: unpack-deb.py fails its test" >&2
	exit 1
}

mirror=${RENGUIN_DEBIAN_MIRROR:-https://deb.debian.org/debian}
snapshot=$(sed -n 's/^snapshot //p' "$pins")
mkdir -p "$cache"

work=$(mktemp -d "${TMPDIR:-/tmp}/renguin-i386-root.XXXXXX")
trap 'rm -rf "$work"' EXIT
root=$work/root
sysroot=$work/sysroot

# fetch <pool path> <sha256>: a pinned file into the cache, checked
fetch()
{
	path=$1 sum=$2
	file=$cache/$(basename "$path")
	if [ ! -f "$file" ]; then
		if ! wget -q --timeout 60 -O "$file.part" "$mirror/$path"; then
			echo "build-debian-i386-root.sh: $path is not on $mirror;" \
				"trying snapshot.debian.org ($snapshot)" >&2
			wget -q --timeout 120 -O "$file.part" \
				"https://snapshot.debian.org/archive/debian/$snapshot/$path" \
				|| { rm -f "$file.part"; echo "cannot fetch $path" >&2;
					exit 1; }
		fi
		mv "$file.part" "$file"
	fi
	if [ "$(sha256sum "$file" | cut -d' ' -f1)" != "$sum" ]; then
		echo "build-debian-i386-root.sh: $(basename "$path") does not" \
			"match its pinned SHA-256" >&2
		rm -f "$file"
		exit 1
	fi
	fetched=$file
}

# merged /usr, as Debian 13 has it
mkdir -p "$root/usr/bin" "$root/usr/sbin" "$root/usr/lib"
for link in bin sbin lib; do
	ln -s "usr/$link" "$root/$link"
done

for layer in base dev; do
	grep "^$layer " "$pins" | while read -r _ path sum; do
		fetch "$path" "$sum"
		echo "$fetched"
	done > "$work/$layer.files"
	[ -s "$work/$layer.files" ] || {
		echo "build-debian-i386-root.sh: no $layer lines in $pins" >&2
		exit 1
	}
done
while read -r file; do
	python3 -I "$unpackDeb" "$file" "$root"
done < "$work/base.files"
python3 -I "$unpackDeb" --check "$root"
[ -e "$root/lib/ld-linux.so.2" ] || {
	echo "build-debian-i386-root.sh: no /lib/ld-linux.so.2 in the root" >&2
	exit 1
}
rm -rf "$root/usr/share/doc" "$root/usr/share/lintian" \
	"$root/usr/share/locale"

# The sysroot for the test programs: the root, plus the dev layer.
cp -a "$root" "$sysroot"
while read -r file; do
	python3 -I "$unpackDeb" "$file" "$sysroot"
done < "$work/dev.files"
python3 -I "$unpackDeb" --check "$sysroot"

tests=$root/opt/renguin-tests
mkdir -p "$tests"
gccDir=$(ls -d "$sysroot"/usr/lib/gcc/i686-linux-gnu/* | sort | tail -1)
# ($hostCC may carry options of its own, so it is not quoted.)
compile()
{
	$hostCC -m32 --sysroot="$sysroot" -O2 -Wall -Wno-unused-result \
		-B"$sysroot/usr/lib/i386-linux-gnu" -B"$gccDir" -L"$gccDir" \
		-L"$sysroot/usr/lib/i386-linux-gnu" -Wl,--build-id=none \
		-Wl,-rpath-link,"$sysroot/usr/lib/i386-linux-gnu" \
		-Wl,--dynamic-linker=/lib/ld-linux.so.2 "$@"
}
compile -fPIC -shared -o "$tests/libplugin32.so" "$sources/plugin.c"
compile -fPIE -pie -pthread -o "$tests/dynamic" "$sources/dynamic.c" -ldl

# Each program is i386 and asks for Debian's loader.
for program in "$tests/dynamic" "$tests/libplugin32.so"; do
	readelf -h "$program" | grep -q "Machine: *Intel 80386" || {
		echo "build-debian-i386-root.sh: $program is not i386" >&2
		exit 1
	}
done
readelf -l "$tests/dynamic" | grep -q "interpreter: /lib/ld-linux.so.2" || {
	echo "build-debian-i386-root.sh: dynamic does not use" \
		"/lib/ld-linux.so.2" >&2
	exit 1
}

python3 -I "$unpackDeb" --check "$root"
tar -C "$root" --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
	--mode=go-w -czf "$output.tmp" .
mv "$output.tmp" "$output"
