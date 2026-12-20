/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 19, R19 PR 3): getdents (the old struct
 * linux_dirent), restart_syscall, execveat, sched_getattr and
 * sched_setattr. Written from getdents(2), restart_syscall(2),
 * execveat(2) and sched_setattr(2). One line per part, then "ok"; a part
 * that fails prints "FAIL: ..." and exits 1. Run with "child" it exits 7
 * (the program execveat() runs).
 *
 *  getdents   a directory with "a" and "bb": both names, d_reclen 8-byte
 *             aligned, d_type in the last byte; lseek(fd, 0, SEEK_SET)
 *             rewinds the directory (rewinddir()), and getdents64 then
 *             reads the same total
 *  restart    restart_syscall with nothing to restart: EINTR
 *  execveat   relative to a directory descriptor, AT_FDCWD, and an
 *             absolute path run the program; a symbolic link with
 *             AT_SYMLINK_NOFOLLOW is ELOOP (without it, it runs); a regular
 *             file as the directory is ENOTDIR; an unknown flag EINVAL; an
 *             empty path without AT_EMPTY_PATH ENOENT
 *  sched      sched_getattr: SCHED_OTHER with getpriority's nice;
 *             sched_setattr: nice 5 shows in getpriority, SCHED_FIFO is
 *             EPERM, a utilisation clamp EOPNOTSUPP, a 20-byte size E2BIG
 *             with the kernel's size written back
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>


static void
fail(const char* what)
{
	printf("FAIL: %s: errno %d (%s)\n", what, errno, strerror(errno));
	exit(1);
}


struct old_dirent {
	unsigned long	d_ino;
	unsigned long	d_off;
	unsigned short	d_reclen;
	char			d_name[];
};

struct sched_attr_v1 {
	uint32_t	size;
	uint32_t	sched_policy;
	uint64_t	sched_flags;
	int32_t		sched_nice;
	uint32_t	sched_priority;
	uint64_t	sched_runtime;
	uint64_t	sched_deadline;
	uint64_t	sched_period;
	uint32_t	sched_util_min;
	uint32_t	sched_util_max;
};


// Runs execveat() in a child; the child's exit status, or -errno.
static int
run_execveat(int dirFD, const char* path, int flags)
{
	int pipeFDs[2];
	if (pipe2(pipeFDs, O_CLOEXEC) != 0)
		fail("pipe2");
	pid_t child = fork();
	if (child == 0) {
		char* argv[] = { (char*)"calls19", (char*)"child", NULL };
		char* envp[] = { NULL };
		syscall(SYS_execveat, dirFD, path, argv, envp, flags);
		int error = errno;
		write(pipeFDs[1], &error, sizeof(error));
		_exit(99);
	}
	close(pipeFDs[1]);
	int error = 0;
	ssize_t bytes = read(pipeFDs[0], &error, sizeof(error));
	close(pipeFDs[0]);
	int status;
	waitpid(child, &status, 0);
	if (bytes == sizeof(error))
		return -error;
	return WIFEXITED(status) ? WEXITSTATUS(status) : 100;
}


int
main(int argc, char** argv)
{
	if (argc > 1 && strcmp(argv[1], "child") == 0)
		return 7;

	// getdents
	char directory[] = "/tmp/calls19-XXXXXX";
	if (mkdtemp(directory) == NULL)
		fail("mkdtemp");
	char path[256];
	snprintf(path, sizeof(path), "%s/a", directory);
	close(open(path, O_CREAT | O_WRONLY, 0644));
	snprintf(path, sizeof(path), "%s/bb", directory);
	mkdir(path, 0755);
	int dirFD = open(directory, O_RDONLY | O_DIRECTORY);
	if (dirFD < 0)
		fail("open directory");
	char buffer[4096];
	long total = syscall(SYS_getdents, dirFD, buffer, sizeof(buffer));
	if (total <= 0)
		fail("getdents");
	int found = 0;
	for (long position = 0; position < total; ) {
		struct old_dirent* entry = (struct old_dirent*)(buffer + position);
		if (entry->d_reclen == 0 || entry->d_reclen % 8 != 0
			|| position + entry->d_reclen > total) {
			printf("FAIL: getdents d_reclen %u at %ld of %ld\n",
				entry->d_reclen, position, total);
			return 1;
		}
		unsigned char type = buffer[position + entry->d_reclen - 1];
		if (strcmp(entry->d_name, "a") == 0
			&& (type == DT_REG || type == DT_UNKNOWN))
			found |= 1;
		if (strcmp(entry->d_name, "bb") == 0
			&& (type == DT_DIR || type == DT_UNKNOWN))
			found |= 2;
		position += entry->d_reclen;
	}
	// lseek(fd, 0, SEEK_SET) rewinds a directory (glibc's rewinddir())
	if (lseek(dirFD, 0, SEEK_SET) != 0)
		fail("lseek directory");
	long total64 = syscall(SYS_getdents64, dirFD, buffer, sizeof(buffer));
	if (found != 3 || total64 != total) {
		printf("FAIL: getdents found %d, %ld bytes (getdents64 %ld)\n", found,
			total, total64);
		return 1;
	}
	close(dirFD);
	puts("getdents");

	// restart
	errno = 0;
	if (syscall(SYS_restart_syscall) != -1 || errno != EINTR)
		fail("restart_syscall");
	puts("restart");

	// execveat
	char self[256];
	ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (length <= 0)
		fail("readlink /proc/self/exe");
	self[length] = '\0';
	char* slash = strrchr(self, '/');
	*slash = '\0';
	const char* base = slash + 1;
	int exeDir = open(self[0] != '\0' ? self : "/", O_RDONLY | O_DIRECTORY);
	if (exeDir < 0)
		fail("open program directory");
	int result = run_execveat(exeDir, base, 0);
	if (result != 7) {
		printf("FAIL: execveat relative: %d\n", result);
		return 1;
	}
	*slash = '/';
	if ((result = run_execveat(AT_FDCWD, self, 0)) != 7
		|| (result = run_execveat(exeDir, self, 0)) != 7) {
		printf("FAIL: execveat absolute: %d\n", result);
		return 1;
	}
	snprintf(path, sizeof(path), "%s/link", directory);
	if (symlink(self, path) != 0)
		fail("symlink");
	if ((result = run_execveat(AT_FDCWD, path, AT_SYMLINK_NOFOLLOW))
			!= -ELOOP) {
		printf("FAIL: execveat NOFOLLOW: %d\n", result);
		return 1;
	}
	if ((result = run_execveat(AT_FDCWD, path, 0)) != 7) {
		printf("FAIL: execveat through link: %d\n", result);
		return 1;
	}
	snprintf(path, sizeof(path), "%s/a", directory);
	int fileFD = open(path, O_RDONLY);
	if ((result = run_execveat(fileFD, "x", 0)) != -ENOTDIR
		|| (result = run_execveat(exeDir, base, 0x8000)) != -EINVAL
		|| (result = run_execveat(exeDir, "", 0)) != -ENOENT) {
		printf("FAIL: execveat errors: %d\n", result);
		return 1;
	}
	close(fileFD);
	close(exeDir);
	puts("execveat");

	// sched
	struct sched_attr_v1 attr;
	memset(&attr, 0xff, sizeof(attr));
	if (syscall(SYS_sched_getattr, 0, &attr, sizeof(attr), 0) != 0)
		fail("sched_getattr");
	errno = 0;
	int nice = getpriority(PRIO_PROCESS, 0);
	if (attr.size != sizeof(attr) || attr.sched_policy != 0
		|| attr.sched_nice != nice || attr.sched_priority != 0) {
		printf("FAIL: sched_getattr size %u policy %u nice %d (want %d)\n",
			attr.size, attr.sched_policy, attr.sched_nice, nice);
		return 1;
	}
	memset(&attr, 0, sizeof(attr));
	attr.size = sizeof(attr);
	attr.sched_nice = 5;
	if (syscall(SYS_sched_setattr, 0, &attr, 0) != 0)
		fail("sched_setattr nice");
	if (getpriority(PRIO_PROCESS, 0) != 5) {
		printf("FAIL: nice after sched_setattr: %d\n",
			getpriority(PRIO_PROCESS, 0));
		return 1;
	}
	attr.sched_policy = 1;		// SCHED_FIFO
	attr.sched_priority = 10;
	errno = 0;
	if (syscall(SYS_sched_setattr, 0, &attr, 0) != -1 || errno != EPERM)
		fail("sched_setattr SCHED_FIFO");
	attr.sched_policy = 0;
	attr.sched_priority = 0;
	attr.sched_flags = 0x20;	// SCHED_FLAG_UTIL_CLAMP_MIN
	errno = 0;
	if (syscall(SYS_sched_setattr, 0, &attr, 0) != -1 || errno != EOPNOTSUPP)
		fail("sched_setattr clamp");
	attr.size = 20;
	errno = 0;
	if (syscall(SYS_sched_setattr, 0, &attr, 0) != -1 || errno != E2BIG
		|| attr.size != sizeof(attr))
		fail("sched_setattr small size");
	puts("sched");

	snprintf(path, sizeof(path), "%s/a", directory);
	unlink(path);
	snprintf(path, sizeof(path), "%s/bb", directory);
	rmdir(path);
	snprintf(path, sizeof(path), "%s/link", directory);
	unlink(path);
	rmdir(directory);
	puts("ok");
	return 0;
}
