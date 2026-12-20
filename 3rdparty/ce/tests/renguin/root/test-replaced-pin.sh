#!/bin/sh
# Regression test for a pinned Alpine package that the branch replaced
# (2026-12: libffi-3.5.2-r1 gone from v3.24, a fresh download cache could
# not build the renga-raw image). build-root.sh takes the branch's current
# version then; build-flatpak-root.sh, which fetches the same base packages
# again for its host copy, did not, and stopped with "cannot fetch".
#
#   test-replaced-pin.sh <build script>
#
# Serves a made-up mirror on 127.0.0.1 (python3 -m http.server, no network
# needed): branch v3.24 whose main repository has only libfoo-1.1-r0, and
# runs the script's own fetch() for "main libfoo-1.0-r0.apk" from a
# base pins file into an empty cache. Passes when the fetch succeeds with
# libfoo-1.1-r0.apk and says so; also checks that a missing release file
# and a missing flatpak.pins package still fail. Exits 1 on a failure.
#
# On the old build-flatpak-root.sh the first case fails ("cannot fetch").
set -e

script=$1
[ -f "$script" ] || { echo "usage: $0 <build script>" >&2; exit 2; }

work=$(mktemp -d "${TMPDIR:-/tmp}/replaced-pin.XXXXXX")
server=
cleanup()
{
	[ -n "$server" ] && kill "$server" 2>/dev/null
	rm -rf "$work"
}
trap cleanup EXIT

mirror=$work/mirror
repo=$mirror/v3.24/main/x86_64
mkdir -p "$repo" "$work/index"
echo "libfoo 1.1" > "$repo/libfoo-1.1-r0.apk"
printf 'C:Q1x\nP:libfoo\nV:1.1-r0\nA:x86_64\n\nC:Q1y\nP:libbar\nV:2.0-r0\nA:x86_64\n\n' \
	> "$work/index/APKINDEX"
tar -C "$work/index" -czf "$repo/APKINDEX.tar.gz" APKINDEX

port=$(python3 -I -c 'import socket; s = socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1])')
python3 -I -m http.server "$port" --bind 127.0.0.1 --directory "$mirror" \
	> /dev/null 2>&1 &
server=$!
for i in 1 2 3 4 5 6 7 8 9 10; do
	wget -q -O /dev/null "http://127.0.0.1:$port/v3.24/main/x86_64/APKINDEX.tar.gz" \
		&& break
	sleep 0.3
done

printf 'branch v3.24\nmain libfoo-1.0-r0.apk 0000\n' > "$work/alpine.pins"
printf 'branch v3.24\nmain libbaz-1.0-r0.apk 0000\n' > "$work/flatpak.pins"

# the script's functions, without running the script
sed -n '/^fetch()/,/^}/p; /^fetch_current()/,/^}/p' "$script" \
	> "$work/functions.sh"

# run_fetch <case> <pins> <kind> <file>: prints the fetched path or fails
run_fetch()
{
	rm -rf "$work/cache-$1"
	mkdir -p "$work/cache-$1"
	sh -c ". '$work/functions.sh'; mirror=http://127.0.0.1:$port
		cache='$work/cache-$1'; basePins='$work/alpine.pins'; branch=v3.24
		fetch '$2' '$3' '$4' 0000; echo \"fetched=\$fetched\"" \
		> "$work/out-$1" 2>&1
}

failures=0
result()
{
	if [ "$2" = yes ]; then
		echo "PASS $1"
	else
		echo "FAIL $1: $(tr '\n' ' ' < "$work/out-$1")"
		failures=$((failures + 1))
	fi
}

ok=no
if run_fetch replaced "$work/alpine.pins" main libfoo-1.0-r0.apk \
	&& grep -q "fetched=.*/libfoo-1.1-r0.apk" "$work/out-replaced" \
	&& grep -q "gone from Alpine v3.24" "$work/out-replaced" \
	&& [ "$(cat "$work/cache-replaced/libfoo-1.1-r0.apk")" = "libfoo 1.1" ]; then
	ok=yes
fi
result replaced $ok

ok=no
run_fetch release "$work/alpine.pins" release gone.tar.gz || ok=yes
result release $ok

ok=no
run_fetch strict "$work/flatpak.pins" main libbaz-1.0-r0.apk || ok=yes
result strict $ok

[ $failures = 0 ]
