/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * personality() as Linux reports it (batch 18, roadmap R13b PR 1; security
 * model section 7). Renguin returned 0 for every value until R13b. One line
 * per check, then "ok".
 *
 *  query        personality(0xffffffff) is PER_LINUX (0)
 *  linux32      personality(PER_LINUX32) returns the old value; a query
 *               then gives PER_LINUX32 and uname() says "i686"
 *  fork_exec    a fork()ed child sees PER_LINUX32, and so does the program
 *               it executes (this one, with an argument)
 *  back         personality(PER_LINUX) again: uname() says "x86_64"
 *  refused      an unsupported value is EINVAL and changes nothing (a
 *               documented deviation: Linux accepts it)
 *  upper        0x100000008 is PER_LINUX32: Linux reads the argument as an
 *               unsigned int (review of #129, point 3)
 */

#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/personality.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>


static const char*
machine(void)
{
	static struct utsname name;
	if (uname(&name) != 0)
		return "?";
	return name.machine;
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 1) {
		/* the executed child: report what it inherited */
		return personality(0xffffffff) == PER_LINUX32
			&& strcmp(machine(), "i686") == 0 ? 0 : 3;
	}

	int now = personality(0xffffffff);
	if (now == PER_LINUX)
		printf("query\n");
	else
		printf("query: %#x\n", now);

	int old = personality(PER_LINUX32);
	now = personality(0xffffffff);
	if (old == PER_LINUX && now == PER_LINUX32
		&& strcmp(machine(), "i686") == 0) {
		printf("linux32\n");
	} else
		printf("linux32: old %#x now %#x machine %s\n", old, now, machine());

	pid_t child = fork();
	if (child == 0) {
		if (personality(0xffffffff) != PER_LINUX32)
			_exit(2);
		execl("/proc/self/exe", argv[0], "child", (char*)NULL);
		_exit(4);
	}
	int status = 0;
	waitpid(child, &status, 0);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
		printf("fork_exec\n");
	else
		printf("fork_exec: status %#x\n", status);

	personality(PER_LINUX);
	if (personality(0xffffffff) == PER_LINUX
		&& strcmp(machine(), "x86_64") == 0) {
		printf("back\n");
	} else
		printf("back: %#x %s\n", personality(0xffffffff), machine());

	errno = 0;
	int result = personality(PER_SVR4);
	if (result == -1 && errno == EINVAL
		&& personality(0xffffffff) == PER_LINUX) {
		printf("refused\n");
	} else {
		printf("refused: %d errno %d now %#x\n", result, errno,
			personality(0xffffffff));
	}

	long upper = syscall(SYS_personality, 0x100000008UL);
	if (upper == PER_LINUX && personality(0xffffffff) == PER_LINUX32)
		printf("upper\n");
	else
		printf("upper: %ld now %#x\n", upper, personality(0xffffffff));
	personality(PER_LINUX);

	printf("ok\n");
	return 0;
}
