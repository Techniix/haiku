#!/bin/sh
# Builds the Linux Test Project's system call tests for harness images
# (batch 19, R19; docs/design/renguin-completion.md, R19: "renguin.ltp, a
# pinned LTP subset run in the harness, pass count recorded and never lower
# than the last batch"):
#
#   build-ltp-tests.sh <output.tar.gz> <host cc> <pins file> <list file>
#       <download cache dir>
#
# LTP's release tarball and Alpine's musl-dev and linux-headers, pinned in
# ltp.pins, are fetched into the cache and checked. LTP is configured and
# built by the build host's compiler against musl (static; musl keeps each
# program at about 210 KB, against 1.3 MB with glibc), with section garbage
# collection and stripped. Only the tests named in ltp.list are kept, with
# the helper programs of their directories (*_child, *_errno, *_helper).
# They are branded as Linux programs (EI_OSABI 3; see below).
# The archive holds one directory, ltp/, with the programs side by side and
# ltp.list; the image extracts it beside the other test programs
# (/boot/system/non-packaged/data/renguin-tests), and linux/ltp-run.c runs
# them (renguin_test, renguin.ltp). LTP is GPL-2.0-or-later: nothing of it
# is kept in the git tree, and the programs exist only in renga-* harness
# images, which are never distributed.
set -e
umask 022

output=$1
hostCC=$2
pins=$3
list=$4
cache=$5/ltp

mkdir -p "$cache"
release=$(sed -n 's/^release //p' "$pins")
branch=$(sed -n 's/^branch //p' "$pins")
alpine=${RENGUIN_ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine}
github=${RENGUIN_LTP_MIRROR:-https://github.com/linux-test-project/ltp/releases/download}

work=$(mktemp -d "${TMPDIR:-/tmp}/renguin-ltp.XXXXXX")
trap 'rm -rf "$work"' EXIT

# fetch <kind> <file> <sha256>: a pinned file into the cache, checked
fetch()
{
	kind=$1 file=$2 sum=$3
	case "$kind" in
		source)	url=$github/$release/$file ;;
		*)		url=$alpine/$branch/$kind/x86_64/$file ;;
	esac
	if [ ! -f "$cache/$file" ]; then
		if ! wget -q --timeout 60 -O "$cache/$file.part" "$url"; then
			rm -f "$cache/$file.part"
			echo "build-ltp-tests.sh: cannot fetch $url (update ltp.pins" \
				"if Alpine replaced the package)" >&2
			exit 1
		fi
		mv "$cache/$file.part" "$cache/$file"
	fi
	if [ "$(sha256sum "$cache/$file" | cut -d' ' -f1)" != "$sum" ]; then
		echo "build-ltp-tests.sh: $file does not match its pinned" \
			"SHA-256" >&2
		rm -f "$cache/$file"
		exit 1
	fi
}

sysroot=$work/sysroot
mkdir -p "$sysroot" "$work/bin"
grep -v '^#' "$pins" | grep -v '^release \|^branch ' \
		| while read -r kind file sum; do
	[ -n "$kind" ] || continue
	fetch "$kind" "$file" "$sum"
	case "$kind" in
		source)	tar -C "$work" -xJf "$cache/$file" ;;
		*)		tar -C "$sysroot" -xzf "$cache/$file" 2>/dev/null \
					|| tar -C "$sysroot" -xzf "$cache/$file" ;;
	esac
done
source=$work/ltp-full-$release
[ -d "$source" ] || { echo "build-ltp-tests.sh: no $source" >&2; exit 1; }

# The compiler: the host's, against the sysroot only (no host headers or
# libraries), static, unused sections dropped, stripped.
gccInclude=$($hostCC -print-file-name=include)
libgcc=$($hostCC -print-libgcc-file-name)
cat > "$work/bin/musl-cc" <<WRAPPER
#!/bin/sh
for a in "\$@"; do
	case "\$a" in
		-c|-E|-S|-M|-MM)
			exec $hostCC -nostdinc -isystem $sysroot/usr/include \\
				-isystem $gccInclude -ffunction-sections -fdata-sections \\
				-fno-stack-protector "\$@" ;;
	esac
done
exec $hostCC -nostdinc -isystem $sysroot/usr/include -isystem $gccInclude \\
	-fno-stack-protector -static -nostdlib -Wl,--gc-sections -s \\
	$sysroot/usr/lib/crt1.o $sysroot/usr/lib/crti.o "\$@" \\
	$sysroot/usr/lib/libc.a $libgcc $sysroot/usr/lib/libc.a \\
	$sysroot/usr/lib/crtn.o
WRAPPER
# LTP's configure needs pkg-config; only for optional libraries, which are
# all left out here: a stand-in that knows no package.
cat > "$work/bin/pkg-config" <<'WRAPPER'
#!/bin/sh
case "$1" in
	--version)	echo 0.29.2; exit 0 ;;
	--atleast-pkgconfig-version)	exit 0 ;;
esac
exit 1
WRAPPER
chmod +x "$work/bin/musl-cc" "$work/bin/pkg-config"
PATH=$work/bin:$PATH
export PATH

jobs=$(nproc 2>/dev/null || echo 4)
(cd "$source" && ./configure CC="$work/bin/musl-cc" CFLAGS=-O2 \
	--without-tirpc --without-numa --without-libaio --without-keyutils \
	--without-selinux --without-cap > "$work/configure.log" 2>&1) || {
	tail -20 "$work/configure.log" >&2; exit 1; }
make -s -j"$jobs" -C "$source/lib" > "$work/lib.log" 2>&1 || {
	tail -20 "$work/lib.log" >&2; exit 1; }

syscalls=$source/testcases/kernel/syscalls
out=$work/out/ltp
mkdir -p "$out"
grep -v '^#' "$list" | cut -d/ -f1 | sort -u > "$work/dirs"
while read -r dir; do
	# -k: a test the musl build cannot compile (glibc-only functions) does
	# not stop the others; a listed test that is missing fails below
	make -s -k -j"$jobs" -C "$syscalls/$dir" > "$work/make-$dir.log" 2>&1 \
		|| true
	for helper in "$syscalls/$dir"/*_child "$syscalls/$dir"/*_errno \
			"$syscalls/$dir"/*_helper; do
		[ -x "$helper" ] && cp "$helper" "$out/"
	done
done < "$work/dirs"
grep -v '^#' "$list" | while read -r test; do
	[ -n "$test" ] || continue
	if [ -x "$syscalls/$test" ]; then
		cp "$syscalls/$test" "$out/"
	else
		echo "build-ltp-tests.sh: $test was not built:" >&2
		grep -h "error" "$work/make-${test%%/*}.log" | head -3 >&2
		exit 1
	fi
done
# Branded as Linux programs (EI_OSABI 3, ELFOSABI_LINUX), as renguin-brand
# and FreeBSD's brandelf do: musl adds no GNU ABI note. Since A-17 an
# unmarked fully static program is Renguin's from any team (loader.cpp,
# probe_executable(), rule 4), but the brand keeps the archive independent
# of that rule; renguin_ltp_test is a Haiku program.
for program in "$out"/*; do
	printf '\003' | dd of="$program" bs=1 seek=7 count=1 conv=notrunc \
		2>/dev/null
done
cp "$list" "$out/ltp.list"
tar -C "$work/out" -czf "$output.part" ltp
mv "$output.part" "$output"
