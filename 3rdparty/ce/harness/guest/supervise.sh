#!/bin/sh
# Renga test harness: the runner's supervisor (installed only into harness
# images; started by launch_daemon through harness/guest/ce-harness).
#
# It starts runner.sh and waits for it. If the runner ends without having
# reached its end (it writes $CE_RUNNER_DONE just before "CE-HARNESS END"),
# it died: by a signal (the runner's bash crashed in dispose_word in four
# Chromium runs of batch 17, 20261204-112902, -141715, -143619 and
# -184107), or by an exit of its own. Then this prints the failed check
# harness.runner_crashed, the crash report debug_server wrote for the
# runner's team (more than the serial log has), and "CE-HARNESS END", and
# powers the machine off. Before, the
# host saw nothing more, waited for its stall limit and entered the kernel
# debugger, whose session shows only idle threads.
#
# The host takes debug_server's kill line for the runner's crash only for
# the teams printed ("CE-INFO supervisor team" here, "CE-INFO runner team"
# by the runner, which also writes it to $CE_RUNNER_DONE.team):
# a forked subshell of the runner has the runner's command line. The crash
# report shown is the one debug_server wrote for the runner's team.
#
# The supervisor itself does nothing while the runner runs: one bash
# waiting in wait(). selftest.py runs this script on the host with a runner
# that crashes and one that ends (CE_RUNNER, CE_RUNNER_DONE, CE_CRASH_DIR,
# CE_SUPERVISE_NO_SHUTDOWN).

runner=${CE_RUNNER:-/boot/system/non-packaged/data/ce-harness/runner.sh}
done_mark=${CE_RUNNER_DONE:-/tmp/ce-runner-ended}
team_mark=$done_mark.team
crash_dir=${CE_CRASH_DIR:-/boot/system/var/log/crash}

[ -n "$CE_SUPERVISE_NO_SHUTDOWN" ] || exec >/dev/dprintf 2>&1

# A canary in this idle shell too (as in runner.sh): 2 MiB of a pattern,
# checked once the runner has ended abnormally. This bash only waits, so
# its canary is written once and takes no copy-on-write faults: a change
# would say that memory of an idle process changed (a kernel bug); an
# intact one says nothing about the runner's crash.
canary=$(head -c 2097152 /dev/zero | tr '\0' 'S')
canary_sum=$(printf '%s' "$canary" | cksum)

echo "CE-INFO supervisor team $$"
rm -f "$done_mark" "$team_mark"
# In the foreground: a background command ("&") of this non-interactive
# shell would have SIGINT and SIGQUIT ignored, inherited by every test.
# The runner writes its team to $team_mark.
/bin/sh "$runner"
status=$?
runner_team=
[ ! -f "$team_mark" ] || read -r runner_team < "$team_mark"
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
# debug_server's report for the runner's team ("team: N"), written before
# it kills the team; up to 10 s for it to appear, then 1 s for it to be
# complete (no grep: the minimum image has none)
report=
tries=0
[ -n "$runner_team" ] || tries=10
while [ -z "$report" ] && [ "$tries" -lt 10 ]; do
	for candidate in "$crash_dir"/app-bash-*.txt "$crash_dir"/app-sh-*.txt; do
		[ -f "$candidate" ] || continue
		# only reports written since the runner started (a team id of an
		# earlier boot can come again)
		# (not older than the team mark; -nt may count whole seconds)
		[ "$team_mark" -nt "$candidate" ] && continue
		while IFS= read -r report_line; do
			if [ "$report_line" = "team: $runner_team" ]; then
				report=$candidate
				break
			fi
		done < "$candidate"
		[ -z "$report" ] || break
	done
	[ -n "$report" ] || { sleep 1; tries=$((tries + 1)); }
done
[ -z "$report" ] || sleep 1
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
