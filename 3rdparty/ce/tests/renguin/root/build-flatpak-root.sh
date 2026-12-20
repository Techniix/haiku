#!/bin/sh
# Builds the Flatpak layer of the harness's Linux root (batch 14, Flatpak
# step 1; docs/design/flatpak-and-steam-under-renguin.md, steps 3 and 4):
#
#   build-flatpak-root.sh <output.tar.gz> <flatpak pins> <base pins>
#       <download cache dir> <test app source dir> <host cc>
#
# The layer is extracted on top of the regular Linux root (build-root.sh)
# in every harness image (about 12 MB to download once, 30 MB in the image).
# It has:
#  - Alpine's flatpak and ostree with the libraries they load (flatpak.pins,
#    pinned by version and SHA-256 like alpine.pins), and bubblewrap (R5:
#    Flatpak's sandbox; with the setting "flatpak_sandbox" off the "linux"
#    command puts Renga's shim at /usr/bin/bwrap instead). /var/lib/flatpak/repo/config is written as the package's
#    post-install script does (apk does not run here).
#  - Flathub's flathub.flatpakrepo at /opt/renguin-data/flatpak (R5 PR B),
#    pinned by SHA-256, for the offline Flathub remote check.
#  - A local Flatpak repository at /opt/renguin-data/flatpak/repo, built here
#    on the build host because the harness has no network:
#      runtime/org.renga.TestPlatform/x86_64/1  a hand-made runtime: Alpine's
#        static busybox as /usr/bin/sh and a few applets, and an ldconfig
#        that writes the empty ld.so.cache "flatpak run" asks for (the
#        runtime's programs are static);
#      app/org.renga.Hello/x86_64/1  ../flatpak/hello.c, a static program
#        built with <host cc> (the build host's glibc, like the libc test
#        programs; harness images are never distributed).
#    The repository is made with the pinned flatpak itself, run on the build
#    host through Alpine's musl loader from a scratch copy of the root
#    (minirootfs, <base pins> and <flatpak pins>), so the build host needs
#    no flatpak or ostree of its own; it must be Linux x86-64, as for the
#    other Linux test programs. The commits carry a fixed timestamp and are
#    not signed (the tests add the remote with --no-gpg-verify).
#    busybox is branded Linux (EI_OSABI 3) like the raw test programs:
#    Alpine builds it static-pie, which Renguin's fallback brand does not
#    take.
#
# As in build-chromium-root.sh: absolute symbolic links become relative
# ones (here after each package, checked with unpack-deb.py --check), /tmp
# and /var/tmp are left out, and documentation, man pages and translations
# other than English are dropped.
set -e

output=$1
pins=$2
basePins=$3
cache=$4
appSources=$5
hostCC=$6

mirror=${RENGUIN_ALPINE_MIRROR:-https://dl-cdn.alpinelinux.org/alpine}
unpackDeb=$(dirname "$0")/unpack-deb.py
mkdir -p "$cache"

work=$(mktemp -d "${TMPDIR:-/tmp}/renguin-flatpak.XXXXXX")
trap 'rm -rf "$work"' EXIT
root=$work/root
host=$work/host
mkdir -p "$root" "$host"

# fetch <pins file> <kind> <file> <sha256>: a pinned file into the cache,
# checked; $fetched is its path. A base root package (alpine.pins) that
# Alpine replaced is taken in the branch's current version, as
# build-root.sh does, so this host copy matches the root it built: before,
# only build-root.sh did that, and a fresh cache failed here once Alpine
# moved a base package (libffi 3.5.2-r1, 2026-12). Files from flatpak.pins
# stay strict.
fetch()
{
	fetchBranch=$(sed -n 's/^branch //p' "$1")
	if [ "$2" = release ]; then
		url=$mirror/$fetchBranch/releases/x86_64/$3
	else
		url=$mirror/$fetchBranch/$2/x86_64/$3
	fi
	fetched=$cache/$3
	if [ ! -f "$cache/$3" ]; then
		wget -q --timeout 60 -O "$cache/$3.part" "$url" || {
			rm -f "$cache/$3.part"
			if [ "$1" = "$basePins" ] && [ "$2" != release ]; then
				fetch_current "$fetchBranch" "$2" "$3"
				return
			fi
			echo "build-flatpak-root.sh: cannot fetch $3 (Alpine replaced" \
				"it? root/update-pins.py $(basename "$1"))" >&2
			exit 1
		}
		mv "$cache/$3.part" "$cache/$3"
	fi
	if [ "$(sha256sum "$cache/$3" | cut -d' ' -f1)" != "$4" ]; then
		echo "build-flatpak-root.sh: $3 does not match its pinned SHA-256" >&2
		rm -f "$cache/$3"
		exit 1
	fi
}

# fetch_current <branch> <kind> <file>: the branch's current version of
# <file>'s package (build-root.sh's rule, same cache files); sets $fetched
fetch_current()
{
	name=$(echo "$3" | sed 's/-[0-9][^-]*-r[0-9]*\.apk$//')
	[ -f "$cache/APKINDEX-$2" ] || {
		wget -q --timeout 60 -O "$cache/APKINDEX-$2.tar.gz" \
			"$mirror/$1/$2/x86_64/APKINDEX.tar.gz" || exit 1
		tar -xzf "$cache/APKINDEX-$2.tar.gz" -O APKINDEX \
			> "$cache/APKINDEX-$2"
	}
	version=$(awk -v p="$name" 'BEGIN { RS = ""; FS = "\n" }
		{ n = ""; v = ""; for (i = 1; i <= NF; i++) {
			if ($i ~ /^P:/) n = substr($i, 3);
			if ($i ~ /^V:/) v = substr($i, 3) }
		  if (n == p) print v }' "$cache/APKINDEX-$2")
	[ -n "$version" ] || {
		echo "build-flatpak-root.sh: no $name in Alpine $1" >&2
		exit 1
	}
	echo "build-flatpak-root.sh: $3 is gone from Alpine $1;" \
		"using $name-$version (update alpine.pins)" >&2
	fetched=$cache/$name-$version.apk
	[ -f "$fetched" ] || wget -q --timeout 60 -O "$fetched" \
		"$mirror/$1/$2/x86_64/$name-$version.apk" || {
		rm -f "$fetched"
		exit 1
	}
}

# relative_links <directory>: absolute symbolic links become relative ones
relative_links()
{
	python3 -I -c '
import os, sys
root = sys.argv[1]
for directory, dirs, files in os.walk(root):
    for name in dirs + files:
        path = os.path.join(directory, name)
        if not os.path.islink(path):
            continue
        target = os.readlink(path)
        if not target.startswith("/"):
            continue
        linkDir = "/" + os.path.relpath(directory, root)
        os.unlink(path)
        os.symlink(os.path.relpath(target, os.path.normpath(linkDir)), path)
' "$1"
}

# unpack <archive> <directory>: an Alpine package or the minirootfs. After
# each one, its absolute links are made relative and every link must stay
# inside <directory> by the build host's rules (unpack-deb.py --check), so
# that a package's link to a directory cannot send a later package's files
# elsewhere on the build host.
unpack()
{
	tar -C "$2" -xzf "$1" --warning=no-unknown-keyword 2>/dev/null \
		|| tar -C "$2" -xzf "$1"
	rm -f "$2"/.PKGINFO "$2"/.SIGN.* "$2"/.pre-* "$2"/.post-* "$2"/.trigger
	relative_links "$2"
	python3 -I "$unpackDeb" --check "$2" || {
		echo "build-flatpak-root.sh: $(basename "$1") leaves" \
			"$2 through a link" >&2
		exit 1
	}
}

# The build host's copy: the base root's files, then the Flatpak packages.
grep -v '^#' "$basePins" | grep -v '^branch ' | while read -r kind file sum; do
	[ -n "$kind" ] || continue
	fetch "$basePins" "$kind" "$file" "$sum"
	unpack "$fetched" "$host"
done

mkdir -p "$work/busybox"
grep -v '^#' "$pins" | grep -v '^branch ' | while read -r kind file sum; do
	[ -n "$kind" ] || continue
	fetch "$pins" "$kind" "$file" "$sum"
	case "$file" in
		busybox-static-*) unpack "$cache/$file" "$work/busybox" ;;
		*)
			unpack "$cache/$file" "$root"
			unpack "$cache/$file" "$host"
			;;
	esac
done

# R5 PR B: Flathub's .flatpakrepo (its URL and public key), so that the
# harness can add the Flathub remote without a network (installing from it
# needs one); pinned by SHA-256 like the packages.
flathubUrl=https://dl.flathub.org/repo/flathub.flatpakrepo
flathubSum=3371dd250e61d9e1633630073fefda153cd4426f72f4afa0c3373ae2e8fea03a
if [ ! -f "$cache/flathub.flatpakrepo" ]; then
	wget -q --timeout 60 -O "$cache/flathub.flatpakrepo.part" "$flathubUrl" || {
		rm -f "$cache/flathub.flatpakrepo.part"
		echo "build-flatpak-root.sh: cannot fetch $flathubUrl" >&2
		exit 1
	}
	mv "$cache/flathub.flatpakrepo.part" "$cache/flathub.flatpakrepo"
fi
if [ "$(sha256sum "$cache/flathub.flatpakrepo" | cut -d' ' -f1)" \
		!= "$flathubSum" ]; then
	echo "build-flatpak-root.sh: flathub.flatpakrepo does not match its" \
		"pinned SHA-256 (Flathub changed it? update flathubSum)" >&2
	rm -f "$cache/flathub.flatpakrepo"
	exit 1
fi
mkdir -p "$root/opt/renguin-data/flatpak"
cp "$cache/flathub.flatpakrepo" "$root/opt/renguin-data/flatpak/"

# What flatpak's post-install script does (Alpine issue 16912).
mkdir -p "$root/var/lib/flatpak/repo"
cat > "$root/var/lib/flatpak/repo/config" <<EOF
[core]
repo_version=1
mode=bare-user-only
min-free-space-size=500MB
EOF

# flatpak on the build host: Alpine's loader and libraries only, a clean
# environment, no GIO modules of the host's, a private home.
mkdir -p "$work/home" "$work/gio-modules"
flatpak()
{
	env -i PATH=/usr/bin:/bin HOME="$work/home" \
		XDG_DATA_HOME="$work/home/data" XDG_CACHE_HOME="$work/home/cache" \
		XDG_CONFIG_HOME="$work/home/config" GIO_USE_VFS=local \
		GIO_MODULE_DIR="$work/gio-modules" \
		"$host/lib/ld-musl-x86_64.so.1" \
		--library-path "$host/lib:$host/usr/lib" "$host/usr/bin/flatpak" "$@"
}
flatpak --version > /dev/null || {
	echo "build-flatpak-root.sh: Alpine's flatpak does not run on this" \
		"build host (Linux x86-64 needed)" >&2
	exit 1
}

# The runtime.
runtime=$work/runtime
mkdir -p "$runtime/files/bin"
cp "$appSources/org.renga.TestPlatform.metadata" "$runtime/metadata"
cp "$work/busybox/bin/busybox.static" "$runtime/files/bin/busybox"
printf '\003' | dd of="$runtime/files/bin/busybox" bs=1 seek=7 conv=notrunc \
	status=none
for applet in sh cat echo env ls mkdir rm test true; do
	ln -s busybox "$runtime/files/bin/$applet"
done
cp "$appSources/ldconfig" "$runtime/files/bin/ldconfig"
chmod 755 "$runtime/files/bin/busybox" "$runtime/files/bin/ldconfig"

# The application.
app=$work/app
mkdir -p "$app/files/bin"
cp "$appSources/org.renga.Hello.metadata" "$app/metadata"
$hostCC -O2 -static -o "$app/files/bin/renga-hello" "$appSources/hello.c"

repo=$root/opt/renguin-data/flatpak/repo
mkdir -p "$(dirname "$repo")"
stamp=2026-11-27T00:00:00Z
flatpak build-export --runtime --files=files --timestamp=$stamp \
	--subject="Renga test runtime" "$repo" "$runtime" 1 > /dev/null
flatpak build-finish --command=renga-hello "$app" > /dev/null
flatpak build-export --timestamp=$stamp --subject="Renga test app" \
	"$repo" "$app" 1 > /dev/null
flatpak build-update-repo "$repo" > /dev/null
for ref in runtime/org.renga.TestPlatform/x86_64/1 app/org.renga.Hello/x86_64/1
do
	[ -f "$repo/refs/heads/$ref" ] || {
		echo "build-flatpak-root.sh: $ref is missing from the repository" >&2
		exit 1
	}
done
rm -rf "$repo/tmp"/* "$repo/.lock"

# No documentation, only English translations.
rm -rf "$root/usr/share/doc" "$root/usr/share/man" "$root/usr/share/info" \
	"$root/usr/share/gtk-doc" "$root/usr/share/gir-1.0"
if [ -d "$root/usr/share/locale" ]; then
	find "$root/usr/share/locale" -mindepth 1 -maxdepth 1 ! -name 'en*' \
		-exec rm -rf {} +
fi

relative_links "$root"

rm -rf "$root/tmp" "$root/var/tmp"

tar -C "$root" --owner=0 --group=0 --numeric-owner -czf "$output.tmp" .
mv "$output.tmp" "$output"
