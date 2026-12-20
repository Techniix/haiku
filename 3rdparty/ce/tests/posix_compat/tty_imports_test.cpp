/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	tty and pty fixes from RenkuOS (relay M-22 a: Renku #1078, four
	commits). Runs the tests imported with them (src/tests/add-ons/kernel/
	drivers/tty, built here as *_check, since renga-test takes every
	"Application *_test" of a suite for a harness program):

	  tty_imports.pty_open  pty_open_test: a process that is not a session
	                    leader opens a pty follower (before: B_NOT_ALLOWED),
	                    and with every pty in use the next open fails with
	                    ENOSPC (before: ENOENT)
	  tty_imports.termios  tty_termios_test: tcflush() works on a pty and
	                    rejects a bad selector, tcdrain() leaves no break
	                    set, VSTART is ^Q and VSTOP ^S (before: swapped)
*/


#include <stdio.h>
#include <sys/wait.h>

#include <OS.h>
#include <String.h>


#define SUITE "tty_imports"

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
	bool pass = exitCode == 0 && output.FindFirst(" 0 failed") >= 0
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
	check("pty_open", "pty_open_check");
	check("termios", "tty_termios_check");
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
