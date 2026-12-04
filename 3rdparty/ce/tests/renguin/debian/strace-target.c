/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The program renguin_test's ladder.strace traces (batch 17, R7) with the
 * Debian root's strace: a known list of calls, then exit status 4.
 */

#include <sys/syscall.h>
#include <unistd.h>


int
main(void)
{
	write(1, "strace-target\n", 14);
	syscall(SYS_getppid);
	close(-1);
	return 4;
}
