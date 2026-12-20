/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * R19: /proc/<pid>/oom_score_adj keeps what is written to it, as LTP's
 * library (tst_memutils.c), systemd and Chromium expect: they write a value
 * and read it back. Before R19 a write was accepted and lost (reads gave 0).
 *   set       300 written to /proc/self/oom_score_adj reads back; -1000
 *             reads back with CAP_SYS_RESOURCE and is EACCES without it
 *             (below oom_score_adj_min, 0), leaving 300
 *   fork      a child reads its parent's value, and its own write does not
 *             change the parent's
 *   exec      the value stays across execve()
 *   errors    1001, -1001 and "abc" are EINVAL; nothing changes
 *   other     a parent sets its child's value through /proc/<pid>/
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>


static int
read_value(const char* path)
{
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return -9999;
	int value = -9999;
	if (fscanf(file, "%d", &value) != 1)
		value = -9998;
	fclose(file);
	return value;
}


//! 0, or the errno of the write
static int
write_text(const char* path, const char* text)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return errno;
	ssize_t written = write(fd, text, strlen(text));
	int error = written < 0 ? errno : 0;
	close(fd);
	return error;
}


static int
fail(const char* step, int got)
{
	printf("%s failed (%d)\n", step, got);
	return 1;
}


int
main(int argc, char** argv)
{
	const char* self = "/proc/self/oom_score_adj";
	if (argc > 1 && strcmp(argv[1], "exec") == 0) {
		// the program again, after execve()
		return read_value(self) == 300 ? 0 : 3;
	}

	int got;
	if ((got = write_text(self, "300\n")) != 0)
		return fail("set write", got);
	if ((got = read_value(self)) != 300)
		return fail("set", got);
	int error = write_text(self, "-1000");
	if (error == 0) {
		// privileged: it reads back; back to 300 for the steps below
		if ((got = read_value(self)) != -1000)
			return fail("set privileged", got);
		if ((got = write_text(self, "300")) != 0)
			return fail("set back", got);
	} else if (error != EACCES || read_value(self) != 300)
		return fail("set unprivileged", error);
	puts("set");

	pid_t child = fork();
	if (child == 0) {
		if (read_value(self) != 300)
			_exit(1);
		if (write_text(self, "600") != 0 || read_value(self) != 600)
			_exit(2);
		_exit(0);
	}
	int status;
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0) {
		return fail("fork child", WIFEXITED(status) ? WEXITSTATUS(status)
			: -1);
	}
	if ((got = read_value(self)) != 300)
		return fail("fork parent", got);
	puts("fork");

	child = fork();
	if (child == 0) {
		execl(argv[0], argv[0], "exec", (char*)NULL);
		_exit(4);
	}
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0) {
		return fail("exec", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
	}
	puts("exec");

	const char* bad[] = { "1001", "-1001", "abc" };
	for (int i = 0; i < 3; i++) {
		error = write_text(self, bad[i]);
		if (error != EINVAL)
			return fail(bad[i], error);
	}
	if ((got = read_value(self)) != 300)
		return fail("errors kept", got);
	puts("errors");

	int ready[2], go[2];
	if (pipe(ready) != 0 || pipe(go) != 0)
		return fail("pipe", errno);
	child = fork();
	if (child == 0) {
		char c = 0;
		close(ready[0]);
		close(go[1]);
		write(ready[1], &c, 1);
		read(go[0], &c, 1);
		_exit(read_value(self) == 500 ? 0 : 5);
	}
	char c;
	read(ready[0], &c, 1);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/oom_score_adj", (int)child);
	if ((got = write_text(path, "500")) != 0)
		return fail("other write", got);
	if ((got = read_value(path)) != 500)
		return fail("other read", got);
	write(go[1], &c, 1);
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0) {
		return fail("other child", WIFEXITED(status) ? WEXITSTATUS(status)
			: -1);
	}
	puts("other");
	puts("ok");
	return 0;
}
