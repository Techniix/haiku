/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	posix_spawn() and abort() (RenkuOS imports, relay M-22 a: Renku #829,
	#671, #1082). Runs the tests imported with the fixes
	(src/tests/system/libroot/posix, built here as *_check) and reports
	each:

	  spawn_abort.spawn_zombie   posix_spawn() of a missing program reaps the
	                             child it forked (before: one zombie per
	                             failed spawn), also from several threads
	  spawn_abort.spawn_sigdef   POSIX_SPAWN_SETSIGDEF with a full set skips
	                             SIGKILL, SIGKILLTHR and SIGSTOP, which
	                             sigaction() rejects (before: the spawn
	                             failed, or the child kept SIGUSR1's handler)
	  spawn_abort.abort          abort() ends the process with SIGABRT even
	                             when a SIGABRT handler returns, or SIGABRT
	                             is blocked or ignored (before: exit(1))
*/


#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include <String.h>


#define SUITE "spawn_abort"

static const char* kBin = "/boot/system/non-packaged/bin/";
static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[400];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


//!	Runs \a program; its output on one line and its exit status.
static int
run(const char* program, BString& output)
{
	BString command;
	command << kBin << program << " 2>&1";
	FILE* pipe = popen(command.String(), "r");
	if (pipe == NULL)
		return -1;
	char buffer[1024];
	size_t bytes;
	while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.Append(buffer, bytes);
	int status = pclose(pipe);
	output.ReplaceAll('\n', ' ');
	output.Trim();
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


//!	\a output for a report line: its end, where the verdict is.
static BString
shown(const BString& output)
{
	if (output.Length() <= 300)
		return output;
	BString end;
	output.CopyInto(end, output.Length() - 300, 300);
	return BString("...") << end;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);

	BString output;
	int status = run("posix_spawn_zombie_check", output);
	report("spawn_zombie", status == 0 && output.FindFirst("FAIL") < 0
			&& output.EndsWith("PASS"),
		"exit %d (want 0): %s", status, shown(output).String());

	output = "";
	status = run("posix_spawn_sigdef_check", output);
	report("spawn_sigdef", status == 0 && output == "PASS",
		"exit %d (want 0): %s", status, shown(output).String());

	output = "";
	status = run("abort_signal_check", output);
	report("abort", status == 0 && output.EndsWith(" 0 failed"),
		"exit %d (want 0): %s", status, shown(output).String());

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
