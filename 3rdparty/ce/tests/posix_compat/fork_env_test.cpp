/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	fork() and vfork() with the environment and heap locks (relay M-22 a:
	upstream Haiku de8ccdbaa9 and RenkuOS #673, commits b6b848651c and
	4cd3400d39). Runs the tests imported with them (src/tests/system/
	libroot/posix, built here as *_check, since renga-test takes every
	"Application *_test" of a suite for a harness program):

	  fork_env.environ   fork_environ_test: fork() while other threads
	                    setenv() and unsetenv(); the child's environ holds
	                    no freed strings (before: the child died of a
	                    double free in clearenv())
	  fork_env.signal    fork_signal_env_test: fork() from a SIGALRM
	                    handler that interrupted setenv() (before: it
	                    deadlocked on the env lock)
	  fork_env.spawn_threads  posix_spawn_threads_test: posix_spawn() and
	                    posix_spawnp() while threads malloc(), free() and
	                    getenv() (before: a vfork()ed child inherited a held
	                    heap or env lock and hung before exec)
*/


#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

#include <OS.h>
#include <String.h>


#define SUITE "fork_env"

static int sFailures = 0;


static void
check(const char* name, const char* tool)
{
	BString command("/boot/system/non-packaged/bin/");
	command << tool << " 2>&1";
	BString output;
	FILE* pipe = popen(command.String(), "r");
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
	// the decision on the whole output; the detail shows its end
	bool pass = exitCode == 0 && output.FindFirst("PASS") >= 0
		&& output.FindFirst("FAIL") < 0;
	if (output.Length() > 300) {
		BString end;
		output.CopyInto(end, output.Length() - 300, 300);
		output = BString("...") << end;
	}
	printf("CE-TEST %s.%s %s exit %d (want 0): %s\n", SUITE, name,
		pass ? "PASS" : "FAIL", exitCode, output.String());
	fflush(stdout);
	if (!pass)
		sFailures++;
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	// the imported tests expect a PATH (fork_environ_test checks getenv()
	// in its children, posix_spawn_threads_test spawns "true" through it);
	// the harness starts its programs without one
	setenv("PATH", "/boot/system/non-packaged/bin:/bin:/boot/system/bin", 0);
	check("environ", "fork_environ_check");
	check("signal", "fork_signal_env_check");
	check("spawn_threads", "posix_spawn_threads_check");
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
