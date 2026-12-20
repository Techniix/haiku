/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	fork() while other threads of the team exit (RenkuOS import, relay M-22
	a, Renku #695). Runs fork_thread_exit_test (src/tests/system/kernel,
	imported with the fix; built here as fork_thread_exit_check): one thread
	forks many times while another keeps creating threads that exit at once,
	so the areas fork() copies keep losing thread stacks.

	  fork_exit.forks   every fork() succeeds and every child exits with
	                    the expected code (before: fork() failed when an
	                    area it was copying was deleted meanwhile)
*/


#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

#include <OS.h>
#include <String.h>


#define SUITE "fork_exit"

static const char* kTool
	= "/boot/system/non-packaged/bin/fork_thread_exit_check 5000 2>&1";


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	bigtime_t start = system_time();
	BString output;
	FILE* pipe = popen(kTool, "r");
	if (pipe != NULL) {
		char buffer[1024];
		size_t bytes;
		while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
			output.Append(buffer, bytes);
	}
	int status = pipe != NULL ? pclose(pipe) : -1;
	int exitCode = status >= 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	output.ReplaceAll('\n', ' ');
	output.Trim();
	bool pass = exitCode == 0 && output.FindFirst("FAIL") < 0;
	if (output.Length() > 300) {
		BString end;
		output.CopyInto(end, output.Length() - 300, 300);
		output = BString("...") << end;
	}
	printf("CE-TEST %s.forks %s exit %d (want 0) after %.1f s: %s\n", SUITE,
		pass ? "PASS" : "FAIL", exitCode, (system_time() - start) / 1e6,
		output.String());
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, pass ? 0 : 1);
	return pass ? 0 : 1;
}
