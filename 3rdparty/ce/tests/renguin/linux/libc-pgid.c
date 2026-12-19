/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * R19 (found by LTP: its library calls setpgid(0, 0) in every test and
 * stops unless it returns 0): setpgid() returns 0 on success, as on Linux.
 * Haiku's own call returns the group's ID, which Renguin passed on.
 *   self    setpgid(0, 0) and setpgid(0, getpid()) return 0; getpgid()
 *           is then our PID
 *   child   setpgid(child, child) from the parent returns 0
 *   errors  setpgid(0, -1) is EINVAL
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>


int
main(void)
{
	pid_t self = getpid();
	int result = setpgid(0, 0);
	if (result != 0 || getpgid(0) != self) {
		printf("self failed (%d, pgid %d)\n", result, (int)getpgid(0));
		return 1;
	}
	result = setpgid(0, self);
	if (result != 0) {
		printf("self again failed (%d)\n", result);
		return 1;
	}
	puts("self");

	int go[2];
	if (pipe(go) != 0)
		return 2;
	pid_t child = fork();
	if (child == 0) {
		char c;
		close(go[1]);
		read(go[0], &c, 1);
		_exit(getpgid(0) == getpid() ? 0 : 1);
	}
	close(go[0]);
	result = setpgid(child, child);
	int error = errno;
	char c = 0;
	write(go[1], &c, 1);
	int status;
	waitpid(child, &status, 0);
	if (result != 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		printf("child failed (%d, errno %d)\n", result, error);
		return 1;
	}
	puts("child");

	errno = 0;
	if (setpgid(0, -1) != -1 || errno != EINVAL) {
		printf("errors failed (errno %d)\n", errno);
		return 1;
	}
	puts("errors");
	puts("ok");
	return 0;
}
