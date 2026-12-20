#!/bin/sh
# renguin_test chrome.usable_* (batch 16): Linux Chromium in a window, as a
# user starts it (Alpine's "chromium" launcher, so the flags of
# /etc/chromium/renguin.conf), on Renga's Wayland compositor. Run by
# "linux" (a Linux shell); prints "RESULT <key> <value>" lines that
# renguin_test turns into checks, and "INFO <line>" for the log.
#
#  1. One browser with two tabs: media.html (script, window size, a clip
#     recorded and played back, the clip saved as a download) and a
#     loopback HTTP download (busybox nc answers with an attachment).
#  2. While it runs: its processes (zygote, renderers, GPU, utility).
#  3. SIGTERM, as a session ending: the exit status, how long it took,
#     what is left running, crash dumps.
#  4. A second browser plays the downloaded clip from the Downloads
#     folder (play.html), then quits the same way.
# Nothing needs a network.

pages=/opt/renguin-data/chrome
profile=/tmp/rg-chrome-use
log=/tmp/rg-chrome-use.err
downloads="$HOME/Downloads"
port=8090
payload=65536

rm -rf "$profile" "$log" /tmp/rg-use-response /tmp/rg-chrome-use.ready \
	/tmp/rg-chrome-use.window
rm -f "$downloads/renguin-clip.webm" "$downloads/renguin-download.bin" \
	"$downloads"/renguin-*.crdownload
mkdir -p "$downloads"

# the HTTP download: one canned response with an attachment
{
	printf 'HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\n'
	printf 'Content-Disposition: attachment; filename="renguin-download.bin"\r\n'
	printf 'Content-Length: %d\r\n\r\n' $payload
	head -c $payload /dev/zero | tr '\0' 'r'
} > /tmp/rg-use-response
# One listener for every connection (nc -lk: it forks a server per
# connection and keeps listening). Chromium may open connections ahead of
# the request (preconnects) and in parallel; the earlier loop of one-shot
# listeners left a gap after each, and a connection in it was refused:
# the HTTP download then never came (chrome.usable_download, --smp 2, runs
# 20261204-143619 and -165207). Each server sends the response, then reads
# what the client sent (so that closing does not reset the connection
# before the client has read it), for at most 5 s.
cat > /tmp/rg-use-serve.sh <<'END'
#!/bin/sh
cat /tmp/rg-use-response
timeout 5 cat > /dev/null
END
chmod 755 /tmp/rg-use-serve.sh
nc -lk -p $port -s 127.0.0.1 -e /tmp/rg-use-serve.sh > /dev/null 2>&1 &
server=$!
sleep 1

# waits up to $1 seconds for the shell condition $2; prints the seconds
wait_for() {
	limit=$1
	shift
	waited=0
	while [ $waited -lt "$limit" ]; do
		if eval "$@"; then
			echo $waited
			return 0
		fi
		sleep 1
		waited=$((waited + 1))
	done
	echo $waited
	return 1
}

# Chromium's processes (and its crash handler), from /proc: pgrep -f and
# pkill -f cannot find them under Renguin, whose /proc/<pid>/cmdline of
# another process is a 64-character copy that ends inside the binary's
# path (".../usr/lib/chromium/chromiu")
chromium_pids() {
	for entry in /proc/[0-9]*; do
		case $(tr '\0' ' ' < "$entry/cmdline" 2>/dev/null) in
		*usr/lib/chromium/*) echo "${entry#/proc/}" ;;
		esac
	done
}

# ends the browser $1 with SIGTERM; RESULT quit_<name> line
quit_browser() {
	browser=$1
	name=$2
	kill -TERM "$browser" 2>/dev/null
	seconds=$(wait_for 30 '! kill -0 $browser 2>/dev/null')
	if kill -0 "$browser" 2>/dev/null; then
		rc=timeout
		kill -KILL "$browser" 2>/dev/null
	fi
	wait "$browser" 2>/dev/null
	status=$?
	[ "$rc" = timeout ] || rc=$status
	# its children (zygote, renderers, GPU and utility processes) end on
	# their own once the browser is gone; a fixed 2 s was too short for
	# them now and then on a loaded host (3 left, run 20261218-053454),
	# so wait for them up to 10 s, and only count what is still there then
	wait_for 10 '[ -z "$(chromium_pids)" ]' > /dev/null
	left=$(chromium_pids | wc -l)
	[ "$left" -gt 0 ] && kill -KILL $(chromium_pids) 2>/dev/null
	dumps=$(find "$profile" -name '*.dmp' 2>/dev/null | wc -l)
	# Chromium's own word on its children, per browser (the kernel's fault
	# log is capped per boot)
	crashes=$(grep -c -E 'exited unexpectedly|has crashed|launch failed|Received signal|crashed' "$log")
	echo "RESULT quit_$name rc=$rc secs=$seconds left=$left dumps=$dumps crashes=$crashes"
	rc=
}

console() {
	grep -o "\"$1[^\"]*\"" "$log" | head -n 1 | tr -d '"'
}

chromium --user-data-dir="$profile" --no-first-run --enable-logging=stderr \
	--window-size=900,700 "file://$pages/media.html" \
	"http://127.0.0.1:$port/renguin-download.bin" > /dev/null 2> "$log" &
browser=$!

seconds=$(wait_for 120 'grep -q "renguin-video-ok" "$log" \
	&& [ -s "$downloads/renguin-clip.webm" ] \
	&& [ -s "$downloads/renguin-download.bin" ] \
	&& ! ls "$downloads"/*.crdownload > /dev/null 2>&1')
echo "INFO first browser: waited $seconds s"

# renguin_test measures the window on Renga's side now (the compositor's
# window for this page, through app_server): it writes the size into
# /tmp/rg-chrome-use.window
: > /tmp/rg-chrome-use.ready
wait_for 20 '[ -s /tmp/rg-chrome-use.window ]' > /dev/null
echo "RESULT window $(cat /tmp/rg-chrome-use.window 2>/dev/null)"

# Chromium's processes. Renguin's /proc/<pid>/cmdline of another process is
# Haiku's 64-character copy of its arguments (the host path of the
# binary already fills it), so the --type switches cannot be read there;
# the process tree can (/proc/<pid>/status PPid): the browser's Chromium
# children with Chromium children of their own are zygotes, the zygotes'
# children renderers; the GPU process names itself in its log.
processes=$(for entry in /proc/[0-9]*; do
	line=$(tr '\0' ' ' < "$entry/cmdline" 2>/dev/null)
	case $line in
	*chrome_crashpad*) ;;
	*usr/lib/chromium/chromiu*)
		# (the copy may end right there)
		echo "${entry#/proc/} $(sed -n 's/^PPid:[[:space:]]*//p' "$entry/status" 2>/dev/null)" ;;
	esac
done)
children() {
	echo "$processes" | awk -v parent="$1" '$2 == parent { print $1 }'
}
zygotes=0
renderers=0
others=0
for child in $(children "$browser"); do
	grandchildren=$(children "$child" | wc -l)
	if [ "$grandchildren" -gt 0 ]; then
		zygotes=$((zygotes + 1))
		# a zygote may fork a second one first; count the leaves below
		for grandchild in $(children "$child"); do
			nested=$(children "$grandchild" | wc -l)
			if [ "$nested" -gt 0 ]; then
				renderers=$((renderers + nested))
			else
				renderers=$((renderers + 1))
			fi
		done
	else
		others=$((others + 1))
	fi
done
# one GPU process start per "in process gpu-process" line: more is a
# restart; and none may have died
gpu=$(grep -c 'in process gpu-process' "$log")
# (batch 17, R6: without a render node the GPU process runs without its
# seccomp policy, --disable-gpu-sandbox, and logs no such line: then the
# browser's children whose command line names the GPU process)
if [ "$gpu" -eq 0 ]; then
	for child in $(children "$browser"); do
		case $(tr '\0' ' ' < "/proc/$child/cmdline" 2>/dev/null) in
		*gpu-process*) gpu=$((gpu + 1)) ;;
		esac
	done
fi
gpu_failures=$(grep -c -E 'GPU process exited unexpectedly|GPU process launch failed|GPU process has crashed|GPU process isn.t usable' "$log")
echo "RESULT processes zygote=$zygotes renderer=$renderers gpu=$gpu utility=$((others - (gpu > 0 ? 1 : 0))) gpu_failures=$gpu_failures"
echo "$processes" | head -n 16 | sed 's/^/INFO process (pid ppid): /'
echo "RESULT script $(console renguin-script-ok)"
echo "RESULT size $(console renguin-size)"
echo "RESULT video $(console renguin-video-ok)"
echo "RESULT media_error $(console renguin-media-error)"
started=$(console renguin-download-started | cut -d' ' -f2)
clip=$(wc -c < "$downloads/renguin-clip.webm" 2>/dev/null)
echo "RESULT download_clip started=${started:-none} file=${clip:-none}"
http=$(wc -c < "$downloads/renguin-download.bin" 2>/dev/null)
echo "RESULT download_http file=${http:-none} want=$payload"
echo "RESULT partial $(ls "$downloads"/*.crdownload 2>/dev/null | wc -l)"
quit_browser "$browser" first
grep -E 'FATAL|Check failed|Received signal|CRASHING|exited unexpectedly|launch failed|crashed' "$log" \
	| cut -c 1-240 | head -n 10 | sed 's/^/INFO /'
kill "$server" 2>/dev/null
wait "$server" 2>/dev/null
rm -f /tmp/rg-use-serve.sh

# 2. the downloaded clip, played from the Downloads folder
rm -rf "$profile"
: > "$log"
chromium --user-data-dir="$profile" --no-first-run --enable-logging=stderr \
	"file://$pages/play.html#file://$downloads/renguin-clip.webm" \
	> /dev/null 2> "$log" &
browser=$!
seconds=$(wait_for 60 'grep -q -E "renguin-file-video-ok|renguin-media-error" "$log"')
echo "INFO second browser: waited $seconds s"
echo "RESULT file_video $(console renguin-file-video-ok)"
echo "RESULT file_media_error $(console renguin-media-error)"
quit_browser "$browser" second
grep -E 'FATAL|Check failed|Received signal|CRASHING|exited unexpectedly|launch failed|crashed' "$log" \
	| cut -c 1-240 | head -n 10 | sed 's/^/INFO /'

rm -rf "$profile" "$log" /tmp/rg-use-response /tmp/rg-chrome-use.ready \
	/tmp/rg-chrome-use.window
rm -f "$downloads/renguin-clip.webm" "$downloads/renguin-download.bin"
echo "RESULT done"
