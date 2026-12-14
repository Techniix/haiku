#!/bin/sh
# Builds the Debian root that harness images carry beside the Alpine one
# (roadmap F-27, Steam groundwork; docs/design/flatpak-and-steam-under-
# renguin.md, "Steam", items 2 and 3, 64-bit only):
#
#   build-debian-root.sh <output.tar.gz> <host cc> <pins file>
#       <download cache dir> <test source dir> <layers...>
#
# A glibc-based x86_64 root: Debian 13 "trixie" packages pinned by pool path
# and SHA-256 in debian.pins (update-debian-pins.py resolves them), unpacked
# without dpkg (no maintainer scripts run) by unpack-deb.py, which keeps
# every path inside the root. <layers> is "base" (glibc, libstdc++, dash and
# SDL2 with the libraries it links; 17.6 MB to download, 44 MB unpacked) or
# "base gl" (also Mesa's EGL, GLES and desktop GL through libglvnd with
# llvmpipe and LLVM; 47.7 MB more to download, 240 MB unpacked in all: the
# renga-* harness images only), and "debug" (batch 17, R7: gdb and strace,
# 25.6 MB to download; renga-* harness images). The "dev" layer (11.4 MB to download) is
# only used to build the test programs. Downloads are kept in the cache
# directory.
#
# Batch 18 (R14): a multiarch root, i386 beside amd64 as a Steam host has
# it. The "base-i386" layer (libc6, libgcc-s1, libstdc++6, SDL2 and libudev1
# from Debian's binary-i386 index, with their i386 dependencies; the "all"
# packages they need are the amd64 layers' own) is in every root, given
# after "base"; "dev-i386" builds the i386 test programs. The i386 layers
# are unpacked last, with unpack-deb.py --multiarch: a file both
# architectures ship (Multi-Arch: same packages' shared files) is written
# once, and one whose contents differ stops the build. The i386 libraries
# are in /usr/lib/i386-linux-gnu, the loader is /usr/lib/ld-linux.so.2
# (/lib/ld-linux.so.2 through the merged-/usr link); the root's own amd64
# ldconfig puts both architectures into one /etc/ld.so.cache (libc6:i386's
# /etc/ld.so.conf.d/i386-linux-gnu.conf). PR 5's separate i386 root is
# gone; its programs are in /opt/renguin-tests/i386.
#
# Batch 18 (R16 PR 4): the optional Wine layers, "wine" (Debian's wine and
# wine64) and "wine-i386" (wine32:i386), the classic multiarch Wine 10
# (no WoW64, no preloader in Debian's build), for renga-* harness images
# built with ce-test.py --wine; never in Renga's images. Debian's Wine
# PE files (x86_64-windows, i386-windows) carry their DWARF debug
# sections (1.3 GB of 1.6 GB); they are stripped here (strip
# --strip-debug with SOURCE_DATE_EPOCH=0, so the PE time stamp is fixed;
# the "Wine builtin DLL" marker and every loaded section stay), as
# Debian's other packages ship theirs in -dbgsym packages. Measured
# (2026-12-08): 310 MiB to download (257 packages), 789 MiB more
# extracted than the root without it.
#
# Measured on the 300 MiB minimum image: 129 MiB free without
# the base layer, 95 MiB with it, which is why harness minimum images are
# 512 MiB (3rdparty/ce/build/RengaBuildProfiles) and renguin_test checks
# the free space (renguin.boot_free). Nothing of it is kept in the git
# tree; the files exist only in harness images, which are never
# distributed.
#
# The image extracts the archive at /boot/system/non-packaged/compat/
# linux-roots/debian. Renguin's fixed Linux root stays Alpine's; a program
# runs in the Debian root through chroot() (batch 14), for example
#   /compat/linux/bin/busybox chroot <that directory> /opt/renguin-tests/x
#
# Besides the packages:
#  - merged /usr, as Debian 13 has it (/bin, /sbin, /lib and /lib64 are
#    relative links into /usr; the packages are unpacked through them);
#  - what dpkg's maintainer scripts would make: /etc/passwd, /etc/group
#    and /etc/shadow (root and the Renga user 1000), /etc/nsswitch.conf,
#    /etc/hosts, /etc/hostname; no /etc/ld.so.cache (renguin_test runs the
#    root's ldconfig and checks the loader with and without it);
#  - as in build-root.sh: absolute links become relative ones (as each
#    package is unpacked, so no later member can follow one out), /tmp and
#    /var/tmp are left out (Linux programs share Haiku's /tmp: the Wayland
#    socket), /etc/resolv.conf links to Haiku's network settings;
#  - no documentation, man pages or translations;
#  - the test programs from <test source dir> in /opt/renguin-tests, built
#    by the host compiler against the root's own glibc, libstdc++ and
#    libraries (a sysroot of the root plus the "dev" layer's headers and
#    link files, which are not installed). gl-check only with "gl". With
#    "base-i386", the i386 ones (<test source dir>/i386 and sdl-game.c)
#    in /opt/renguin-tests/i386, built with -m32 against the "dev-i386"
#    layer (the build host needs no 32-bit multilib).
set -e
umask 022

output=$1
hostCC=$2
pins=$3
cache=$4/debian
sources=$5
shift 5
layers="$*"
unpackDeb=$(dirname "$0")/unpack-deb.py

# The unpacker's containment test first (crafted packages): no root is made
# with an unpacker that lets a path or a link out.
sh "$(dirname "$0")/test-unpack-deb.sh" "$unpackDeb" > /dev/null || {
	sh "$(dirname "$0")/test-unpack-deb.sh" "$unpackDeb" >&2
	echo "build-debian-root.sh: unpack-deb.py fails its test" >&2
	exit 1
}

mirror=${RENGUIN_DEBIAN_MIRROR:-https://deb.debian.org/debian}
snapshot=$(sed -n 's/^snapshot //p' "$pins")
mkdir -p "$cache"

work=$(mktemp -d "${TMPDIR:-/tmp}/renguin-debian.XXXXXX")
trap 'rm -rf "$work"' EXIT
root=$work/root
sysroot=$work/sysroot

# fetch <pool path> <sha256>: a pinned file into the cache, checked. The
# mirror has a stable release's current packages only; after a point
# release replaced one, snapshot.debian.org still has the pinned file.
fetch()
{
	path=$1 sum=$2
	file=$cache/$(basename "$path")
	if [ ! -f "$file" ]; then
		if ! wget -q --timeout 60 -O "$file.part" "$mirror/$path"; then
			echo "build-debian-root.sh: $path is not on $mirror; trying" \
				"snapshot.debian.org ($snapshot; update debian.pins)" >&2
			wget -q --timeout 120 -O "$file.part" \
				"https://snapshot.debian.org/archive/debian/$snapshot/$path" \
				|| { rm -f "$file.part"; echo "cannot fetch $path" >&2;
					exit 1; }
		fi
		mv "$file.part" "$file"
	fi
	if [ "$(sha256sum "$file" | cut -d' ' -f1)" != "$sum" ]; then
		echo "build-debian-root.sh: $(basename "$path") does not match its" \
			"pinned SHA-256" >&2
		rm -f "$file"
		exit 1
	fi
	fetched=$file
}

# unpack <.deb> <directory>: the data member, through the merged-/usr
# links, every path kept inside <directory> (unpack-deb.py).
unpack()
{
	python3 -I "$unpackDeb" "$1" "$2"
}

# merged_usr <directory>
merged_usr()
{
	mkdir -p "$1/usr/bin" "$1/usr/sbin" "$1/usr/lib" "$1/usr/lib64"
	for link in bin sbin lib lib64; do
		ln -s "usr/$link" "$1/$link"
	done
}

# The amd64 layers first, then the i386 ones (R14), each over all of them.
amd64Layers= i386Layers=
for layer in $layers; do
	case $layer in
		*-i386) i386Layers="$i386Layers $layer" ;;
		*) amd64Layers="$amd64Layers $layer" ;;
	esac
done
i386=no
[ -n "$i386Layers" ] && i386=yes

merged_usr "$root"
for layer in $amd64Layers $i386Layers dev dev-i386; do
	grep "^$layer " "$pins" | while read -r _ path sum; do
		fetch "$path" "$sum"
		echo "$fetched"
	done > "$work/$layer.files"
	[ -s "$work/$layer.files" ] || {
		echo "build-debian-root.sh: no $layer lines in $pins" >&2
		exit 1
	}
	case $layer in
		dev|dev-i386) continue ;;
		*-i386)
			while read -r file; do
				python3 -I "$unpackDeb" --multiarch "$file" "$root"
			done < "$work/$layer.files" ;;
		*)
			while read -r file; do
				unpack "$file" "$root"
			done < "$work/$layer.files" ;;
	esac
done

# Every link resolves inside the root (unpack-deb.py checked it after each
# package; once more, after the i386 layers too, before the steps below
# write through the root).
python3 -I "$unpackDeb" --check "$root"
if [ $i386 = yes ]; then
	for path in usr/lib/ld-linux.so.2 lib/ld-linux.so.2 \
			usr/lib/i386-linux-gnu/libc.so.6 \
			usr/lib/i386-linux-gnu/libSDL2-2.0.so.0 \
			etc/ld.so.conf.d/i386-linux-gnu.conf; do
		[ -e "$root/$path" ] || {
			echo "build-debian-root.sh: no /$path in the multiarch root" >&2
			exit 1
		}
	done
fi

# R16 PR 4: the Wine layers' PE files without their debug sections (see
# the top), and Wine's two loaders present
case " $layers " in
	*" wine "*)
		for path in usr/lib/wine/wine64 usr/lib/wine/wineserver64 \
				usr/lib/x86_64-linux-gnu/wine/x86_64-windows/ntdll.dll; do
			[ -e "$root/$path" ] || {
				echo "build-debian-root.sh: no /$path in the Wine layer" >&2
				exit 1
			}
		done
		find "$root/usr/lib/x86_64-linux-gnu/wine" \
			"$root/usr/lib/i386-linux-gnu/wine" -path '*-windows/*' -type f \
			2>/dev/null | while read -r file; do
			SOURCE_DATE_EPOCH=0 strip --strip-debug "$file" || {
				echo "build-debian-root.sh: cannot strip $file" >&2
				exit 1
			}
		done
		# What libwine's postinst (amd64 and i386) would have made: Debian
		# builds Wine against libz-mingw-w64's PE zlib1.dll, and the
		# postinst copies it into each multiarch Wine's i386-windows and
		# x86_64-windows directories with the "Wine builtin DLL" marker at
		# offset 64 (bytes 65-96 replaced), so Wine's loader takes it as
		# a builtin. Without it user32.dll and shell32.dll do not load
		# (zlib1.dll not found) and wineboot aborts.
		for multiarch in x86_64-linux-gnu i386-linux-gnu; do
			[ -d "$root/usr/lib/$multiarch/wine" ] || continue
			for mingw_arch in i686 x86_64; do
				wine_arch=$mingw_arch
				[ "$mingw_arch" = i686 ] && wine_arch=i386
				in="$root/usr/$mingw_arch-w64-mingw32/lib/zlib1.dll"
				outdir="$root/usr/lib/$multiarch/wine/$wine_arch-windows"
				[ -f "$in" ] || {
					echo "build-debian-root.sh: no $in (libz-mingw-w64)" >&2
					exit 1
				}
				mkdir -p "$outdir"
				{
					head -c 64 "$in"
					printf 'Wine builtin DLL'
					head -c 16 /dev/zero
					tail -c +97 "$in"
				} > "$outdir/zlib1.dll"
				chmod 644 "$outdir/zlib1.dll"
			done
		done ;;
esac
case " $layers " in
	*" wine-i386 "*)
		[ -e "$root/usr/lib/wine/wine" ] \
			&& [ -e "$root/usr/lib/i386-linux-gnu/wine/i386-windows/ntdll.dll" ] \
			|| {
			echo "build-debian-root.sh: no i386 Wine in the Wine layer" >&2
			exit 1
		} ;;
esac

# batch 17 (R9): Renguin plays udevd's part: it sends udevd's monitor
# messages (netlink group 2, "libudev" format, sysfs.cpp). systemd's
# libudev (libudev1, which Debian's SDL2 loads) listens for them only when
# this name exists, which udevd creates on Linux; nothing listens on it.
mkdir -p "$root/run/udev"
: > "$root/run/udev/control"

# What the maintainer scripts would have made.
cat > "$root/etc/passwd" <<'EOF'
root:x:0:0:root:/root:/bin/sh
user:x:1000:1000:Renga user:/home/user:/bin/sh
nobody:x:65534:65534:nobody:/nonexistent:/usr/sbin/nologin
EOF
cat > "$root/etc/group" <<'EOF'
root:x:0:
users:x:100:user
user:x:1000:
nogroup:x:65534:
EOF
printf 'root:*:20000:0:99999:7:::\nuser:*:20000:0:99999:7:::\n' \
	> "$root/etc/shadow"
chmod 640 "$root/etc/shadow"
cat > "$root/etc/nsswitch.conf" <<'EOF'
passwd:         files
group:          files
shadow:         files
hosts:          files dns
networks:       files
protocols:      files
services:       files
EOF
printf '127.0.0.1\tlocalhost\n::1\t\tlocalhost ip6-localhost\n' \
	> "$root/etc/hosts"
echo renga > "$root/etc/hostname"
mkdir -p "$root/root" "$root/home/user"

rm -rf "$root/usr/share/doc" "$root/usr/share/man" "$root/usr/share/info" \
	"$root/usr/share/lintian" "$root/usr/share/locale" "$root/tmp" \
	"$root/var/tmp"
rm -f "$root/etc/resolv.conf"
ln -s /boot/system/settings/network/resolv.conf "$root/etc/resolv.conf"

# The sysroot for the test programs: the root, plus the dev layers.
cp -a "$root" "$sysroot"
while read -r file; do
	unpack "$file" "$sysroot"
done < "$work/dev.files"
if [ $i386 = yes ]; then
	while read -r file; do
		python3 -I "$unpackDeb" --multiarch "$file" "$sysroot"
	done < "$work/dev-i386.files"
fi
python3 -I "$unpackDeb" --check "$sysroot"

tests=$root/opt/renguin-tests
mkdir -p "$tests"
gccVersion=$(ls "$sysroot/usr/include/c++" | sort -n | tail -1)
# The host compiler with the root's headers and libraries only: its own
# headers (stddef.h and friends) and crtbegin/crtend, the root's glibc,
# libgcc_s and libstdc++ (GCC $gccVersion's headers), Debian's loader path.
# ($hostCC may carry options of its own, so it is not quoted.)
cc()
{
	$hostCC --sysroot="$sysroot" -O2 -Wall -Wno-unused-result \
		-L"$sysroot/usr/lib/gcc/x86_64-linux-gnu/$gccVersion" \
		-L"$sysroot/usr/lib/x86_64-linux-gnu" -Wl,--build-id=none \
		-Wl,-rpath-link,"$sysroot/usr/lib/x86_64-linux-gnu" "$@"
}
cc -pthread -o "$tests/glibc-check" "$sources/glibc-check.c" -ldl
cc -x c++ -std=gnu++17 -nostdinc++ \
	-isystem "$sysroot/usr/include/c++/$gccVersion" \
	-isystem "$sysroot/usr/include/x86_64-linux-gnu/c++/$gccVersion" \
	-pthread -o "$tests/cxx-check" "$sources/cxx-check.cpp" -x none \
	-lstdc++ -lm
cc -o "$tests/sdl-game" "$sources/sdl-game.c" -lSDL2
cc -o "$tests/sdl-gamepad" "$sources/sdl-gamepad.c" -lSDL2
case " $layers " in
	*" gl "*)
		cc -o "$tests/gl-check" "$sources/gl-check.c" -lEGL -lGLESv2 ;;
esac
# batch 17 (R7): the programs gdb and strace work on (renguin_test's
# ladder.gdb and ladder.strace); gdb's static and not PIE (see the source)
case " $layers " in
	*" debug "*)
		cc -O0 -g -static -no-pie -o "$tests/gdb-target" \
			"$sources/gdb-target.c"
		cc -o "$tests/strace-target" "$sources/strace-target.c" ;;
esac

# batch 18 (R14): the i386 programs, with -m32 against the dev-i386 layer
# (its crt files, libgcc and libstdc++ link files through -B and -L, the
# i386 headers in /usr/include/i386-linux-gnu), asking for Debian's
# /lib/ld-linux.so.2. sdl-game.c is the amd64 one's source (debian.i386_sdl
# mirrors debian.sdl_game).
if [ $i386 = yes ]; then
	tests32=$tests/i386
	mkdir -p "$tests32"
	gccDir32=$sysroot/usr/lib/gcc/i686-linux-gnu/$gccVersion
	# GCC $gccVersion's i386 crt files through -B, from a directory of
	# their own: -B on its directory would also put GCC $gccVersion's
	# include directory (intrinsics) before the host compiler's own
	mkdir -p "$work/crt32"
	for file in "$gccDir32"/crt*.o; do
		ln -s "$file" "$work/crt32/"
	done
	cc32()
	{
		$hostCC -m32 --sysroot="$sysroot" -O2 -Wall -Wno-unused-result \
			-B"$sysroot/usr/lib/i386-linux-gnu" -B"$work/crt32/" -L"$gccDir32" \
			-L"$sysroot/usr/lib/i386-linux-gnu" -Wl,--build-id=none \
			-Wl,-rpath-link,"$sysroot/usr/lib/i386-linux-gnu" \
			-Wl,--dynamic-linker=/lib/ld-linux.so.2 "$@"
	}
	cc32 -fPIC -shared -o "$tests32/libplugin32.so" "$sources/i386/plugin.c"
	cc32 -fPIE -pie -pthread -o "$tests32/dynamic" "$sources/i386/dynamic.c" \
		-ldl
	cc32 -x c++ -std=gnu++17 -nostdinc++ \
		-isystem "$sysroot/usr/include/c++/$gccVersion" \
		-isystem "$sysroot/usr/include/i386-linux-gnu/c++/$gccVersion" \
		-pthread -o "$tests32/hello" "$sources/i386/hello.cpp" -x none \
		-lstdc++ -lm
	cc32 -o "$tests32/sdl-game" "$sources/sdl-game.c" -lSDL2
	# each is i386; the programs ask for Debian's loader
	for program in "$tests32"/*; do
		readelf -h "$program" | grep -q "Machine: *Intel 80386" || {
			echo "build-debian-root.sh: $program is not i386" >&2
			exit 1
		}
	done
	for program in dynamic hello sdl-game; do
		readelf -l "$tests32/$program" \
			| grep -q "interpreter: /lib/ld-linux.so.2" || {
			echo "build-debian-root.sh: $program does not use" \
				"/lib/ld-linux.so.2" >&2
			exit 1
		}
	done
fi

# Nothing may need a newer glibc or libstdc++ than the root's: each
# GLIBC_/GLIBCXX_/CXXABI_ version a program needs, compared as numbers with
# the newest the root's libc, libm and libstdc++ of its architecture
# define.
check_versions()
{
python3 -I -c '
import re, subprocess, sys
root, multiarch, programs = sys.argv[1], sys.argv[2], sys.argv[3:]
def versions(path, section):
    text = subprocess.run(["readelf", "-V", "--wide", path],
        stdout=subprocess.PIPE, text=True, check=True).stdout
    part = text.split(section, 1)[1] if section in text else ""
    part = re.split(r"\n(?=Version (needs|definition|symbols) section)", part)[0]
    found = re.findall(r"\b(GLIBC|GLIBCXX|CXXABI)_([0-9.]+)\b", part)
    return [(name, tuple(int(n) for n in number.split("."))) for name, number in found]
newest = {}
for lib in ("libc.so.6", "libm.so.6", "libstdc++.so.6"):
    for name, number in versions(root + "/usr/lib/" + multiarch + "/" + lib,
            "Version definition section"):
        newest[name] = max(newest.get(name, ()), number)
bad = []
for program in programs:
    for name, number in versions(program, "Version needs section"):
        if name not in newest or number > newest[name]:
            bad.append("%s needs %s_%s" % (program, name,
                ".".join(map(str, number))))
if bad:
    sys.exit("build-debian-root.sh: newer than the root has: " + "; ".join(bad))
' "$@"
}
check_versions "$root" x86_64-linux-gnu $(find "$tests" -maxdepth 1 -type f)
[ $i386 = no ] || check_versions "$root" i386-linux-gnu "$tests32"/*

python3 -I "$unpackDeb" --check "$root"

# Owned by root, as on Linux; the archive keeps modes (set from the
# packages by unpack-deb.py, from umask 022 for the files above, none group
# or world writable) and links, in a fixed order and with fixed times.
tar -C "$root" --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner \
	--mode=go-w -czf "$output.tmp" .
mv "$output.tmp" "$output"
