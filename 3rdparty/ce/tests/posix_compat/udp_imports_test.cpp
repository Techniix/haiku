/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	UDP fixes from RenkuOS (relay M-22 a: Renku #1039, #1081). Runs the
	tests imported with them (src/tests/system/network, built here as
	*_check, since renga-test takes every "Application *_test" of a suite
	for a harness program):

	  udp_imports.bind_connected  udp_bind_connected_test: a fresh
	                    SO_REUSEADDR socket on a port connects beside a
	                    socket already connected there, and each gets only
	                    its own peer's datagrams (before #1039: the bind
	                    wanted SO_REUSEPORT, so iperf3 -u -P failed)
	  udp_imports.sendto_any  udp_sendto_any_test: sendto() INADDR_ANY or
	                    :: with a port delivers to that port on the loopback
	                    address, as connect() does (before #1081: it failed)
*/


#include <stdio.h>
#include <sys/wait.h>

#include <OS.h>
#include <String.h>


#define SUITE "udp_imports"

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
	bool pass = exitCode == 0 && output.FindFirst("0 failure(s)") >= 0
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
	check("bind_connected", "udp_bind_connected_check");
	check("sendto_any", "udp_sendto_any_check");
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
