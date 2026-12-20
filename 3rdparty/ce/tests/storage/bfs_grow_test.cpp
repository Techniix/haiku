/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Concurrent writes to one growing BFS file (RenkuOS import, relay M-22 a,
	Renku #553). Runs bfs_concurrent_grow_test (src/tests/add-ons/kernel/
	file_systems/bfs, imported with the fix; built here as
	bfs_concurrent_grow_check) on a file in /boot/home: eight
	threads write patterned runs of 4-64 KiB at random positions for 10 s,
	then every block is checked against what was last written to it.

	  bfs_grow.growing        a file that grows while it is written: no
	                          block lost (before the fix, a write that grew
	                          the file zeroed its gap after releasing the
	                          inode lock, over data another write had put
	                          there)
	  bfs_grow.preallocated   the same on a file written with zeros first
*/


#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>

#include <String.h>


#define SUITE "bfs_grow"

static const char* kTool
	= "/boot/system/non-packaged/bin/bfs_concurrent_grow_check";
static const char* kFile = "/boot/home/bfs-grow-test.dat";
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


static void
check(const char* name, bool preallocate)
{
	BString command;
	command.SetToFormat("%s %s 8 10 64 %d 2>&1", kTool, kFile,
		preallocate ? 1 : 0);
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
	if (output.Length() > 300)
		output.Truncate(300);
	report(name, exitCode == 0 && output.FindFirst(" 0 bad") >= 0,
		"exit %d (want 0): %s", exitCode, output.String());
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	check("growing", false);
	check("preallocated", true);
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
