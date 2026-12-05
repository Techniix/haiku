#!/bin/sh
# Renga test harness: the runner's supervisor (installed only into harness
# images; started by launch_daemon through harness/guest/ce-harness).
#
# It starts runner.sh and waits for it. If the runner ends without having
# reached its end (it writes $CE_RUNNER_DONE just before "CE-HARNESS END"),
# it died: by a signal (the runner's bash crashed in dispose_word in four
# Chromium runs of batch 17, 20261204-112902, -141715, -143619 and
# -184107), or by an exit of its own. Then this prints the failed check
# harness.runner_crashed, the newest crash report debug_server wrote for a
# bash (its registers and the faulting address, which the serial log does
# not have), and "CE-HARNESS END", and powers the machine off. Before, the
# host saw nothing more, waited for its stall limit and entered the kernel
# debugger, whose session shows only idle threads.
#
# The supervisor itself does nothing while the runner runs: one bash
# waiting in wait(). selftest.py runs this script on the host with a runner
# that crashes and one that ends (CE_RUNNER, CE_RUNNER_DONE, CE_CRASH_DIR,
# CE_SUPERVISE_NO_SHUTDOWN).

runner=${CE_RUNNER:-/boot/system/non-packaged/data/ce-harness/runner.sh}
done_mark=${CE_RUNNER_DONE:-/tmp/ce-runner-ended}
crash_dir=${CE_CRASH_DIR:-/boot/system/var/log/crash}

[ -n "$CE_SUPERVISE_NO_SHUTDOWN" ] || exec >/dev/dprintf 2>&1

# A canary in this idle shell too (as in runner.sh): 2 MiB of a pattern,
# checked once the runner has ended abnormally. This bash only waits; if
# its canary changed as well, memory of idle native processes changes under
# them (a kernel bug), not only the runner's heap.
canary=$(head -c 2097152 /dev/zero | tr '\0' 'S')
canary_sum=$(printf '%s' "$canary" | cksum)

rm -f "$done_mark"
/bin/sh "$runner"
status=$?
[ -e "$done_mark" ] && exit 0
now=$(printf '%s' "$canary" | cksum)
if [ "$now" = "$canary_sum" ]; then
	echo "CE-TEST harness.supervisor_canary PASS 2 MiB pattern in the idle supervisor's memory unchanged"
else
	echo "CE-TEST harness.supervisor_canary FAIL checksum $now, want $canary_sum"
fi

if [ "$status" -gt 128 ]; then
	how="signal $((status - 128))"
else
	how="exit status $status"
fi
echo "CE-TEST harness.runner_crashed FAIL the runner ended with $how before CE-HARNESS END"
report=
for candidate in $(ls -t "$crash_dir"/app-bash-*.txt "$crash_dir"/app-sh-*.txt 2>/dev/null); do
	report=$candidate
	break
done
if [ -n "$report" ]; then
	echo "CE-INFO runner crash report: $report"
	count=0
	while IFS= read -r report_line || [ -n "$report_line" ]; do
		echo "| $report_line"
		count=$((count + 1))
		[ "$count" -lt 400 ] || break
	done < "$report"
else
	echo "CE-INFO runner crash report: none in $crash_dir"
fi
echo "CE-HARNESS END"
if [ -z "$CE_SUPERVISE_NO_SHUTDOWN" ]; then
	sync
	shutdown -q
fi
exit 1
