/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 20, LTP follow-up piece 11): error answers and
 * fields Linux programs get from fallocate, fsync/fdatasync,
 * clock_nanosleep, poll, sched_setattr, pidfd_send_signal and msgctl. One
 * line per part, then "ok"; a part that fails prints "FAIL ..." and exits 1.
 *
 *  fallocate  a descriptor open read-only is EBADF, with and without
 *             FALLOC_FL_KEEP_SIZE (LTP fallocate02)
 *  fsync      fsync and fdatasync of /dev/null, a pipe and a socket are
 *             EINVAL; of a regular file 0 (LTP fdatasync02; the O_PATH
 *             case, EBADF first, is libc-mountns2's "opath")
 *  nanosleep  clock_nanosleep on CLOCK_THREAD_CPUTIME_ID is ENOTSUP, an
 *             unknown clock EINVAL; a sleep a signal interrupts with an
 *             unwritable remaining-time pointer is EFAULT, not EINTR (LTP
 *             clock_nanosleep01)
 *  poll       a regular file asked for everything is ready for reading and
 *             writing, never POLLPRI (LTP ppoll01)
 *  deadline   sched_setattr(SCHED_DEADLINE) with a runtime above the
 *             deadline, a zero deadline or a deadline above the period is
 *             EINVAL before the permission check (LTP sched_setattr02)
 *  procfd     pidfd_send_signal() takes a /proc/self directory descriptor
 *             (signal 0); a regular file is EBADF (LTP pidfd_send_signal01)
 *  msgctl     IPC_STAT reports the mode and owner the queue was made with
 *             (Haiku's kernel cleared them; LTP msgctl01)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			exit(1); \
		} \
	} while (0)

#define EXPECT_ERRNO(call, error, ...) \
	do { \
		errno = 0; \
		long _result = (long)(call); \
		CHECK(_result == -1 && errno == (error), __VA_ARGS__); \
	} while (0)


static const char* kFile = "/tmp/libc-calls20.file";


static void
test_fallocate(void)
{
	int fd = open(kFile, O_RDWR | O_CREAT | O_TRUNC, 0600);
	CHECK(fd >= 0, "create");
	close(fd);
	fd = open(kFile, O_RDONLY);
	CHECK(fd >= 0, "open read-only");
	EXPECT_ERRNO(fallocate(fd, 0, 0, 4096), EBADF, "fallocate(mode 0)");
	EXPECT_ERRNO(fallocate(fd, FALLOC_FL_KEEP_SIZE, 0, 4096), EBADF,
		"fallocate(KEEP_SIZE)");
	close(fd);
	fd = open(kFile, O_RDWR);
	CHECK(fd >= 0 && fallocate(fd, 0, 0, 4096) == 0, "fallocate(RDWR)");
	close(fd);
	printf("fallocate\n");
}


static void
test_fsync(void)
{
	int null = open("/dev/null", O_RDONLY);
	CHECK(null >= 0, "/dev/null");
	EXPECT_ERRNO(fsync(null), EINVAL, "fsync(/dev/null)");
	EXPECT_ERRNO(fdatasync(null), EINVAL, "fdatasync(/dev/null)");
	close(null);
	int pipeFds[2];
	CHECK(pipe(pipeFds) == 0, "pipe");
	EXPECT_ERRNO(fdatasync(pipeFds[0]), EINVAL, "fdatasync(pipe)");
	close(pipeFds[0]);
	close(pipeFds[1]);
	int pair[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0, "socketpair");
	EXPECT_ERRNO(fsync(pair[0]), EINVAL, "fsync(socket)");
	close(pair[0]);
	close(pair[1]);
	int fd = open(kFile, O_RDWR);
	CHECK(fd >= 0 && fsync(fd) == 0 && fdatasync(fd) == 0, "regular file");
	close(fd);
	printf("fsync\n");
}


static void
on_alarm(int signal)
{
	(void)signal;
}


static void
test_nanosleep(void)
{
	struct timespec request = { 0, 1000 };
	errno = 0;
	long result = syscall(SYS_clock_nanosleep, CLOCK_THREAD_CPUTIME_ID, 0,
		&request, NULL);
	CHECK(result == -1 && errno == ENOTSUP, "thread CPU clock: %ld", result);
	errno = 0;
	result = syscall(SYS_clock_nanosleep, 12345, 0, &request, NULL);
	CHECK(result == -1 && errno == EINVAL, "unknown clock: %ld", result);

	// interrupted by SIGALRM with an unwritable remaining-time pointer
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = on_alarm;
	CHECK(sigaction(SIGALRM, &action, NULL) == 0, "sigaction");
	struct itimerval timer = { { 0, 0 }, { 0, 50000 } };
	CHECK(setitimer(ITIMER_REAL, &timer, NULL) == 0, "setitimer");
	struct timespec longRequest = { 5, 0 };
	errno = 0;
	result = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &longRequest,
		(void*)8);
	CHECK(result == -1 && errno == EFAULT, "bad remain pointer: %ld", result);
	printf("nanosleep\n");
}


static void
test_poll(void)
{
	int fd = open(kFile, O_RDWR);
	CHECK(fd >= 0, "open");
	struct pollfd entry = { fd, POLLIN | POLLPRI | POLLOUT | POLLRDHUP, 0 };
	CHECK(poll(&entry, 1, 0) == 1, "poll");
	CHECK(entry.revents == (POLLIN | POLLOUT), "revents %#x",
		(unsigned)entry.revents);
	close(fd);
	printf("poll\n");
}


struct sched_attr_v0 {
	uint32_t size;
	uint32_t sched_policy;
	uint64_t sched_flags;
	int32_t sched_nice;
	uint32_t sched_priority;
	uint64_t sched_runtime;
	uint64_t sched_deadline;
	uint64_t sched_period;
};


static long
set_deadline(uint64_t runtime, uint64_t deadline, uint64_t period)
{
	struct sched_attr_v0 attr;
	memset(&attr, 0, sizeof(attr));
	attr.size = sizeof(attr);
	attr.sched_policy = 6;		// SCHED_DEADLINE
	attr.sched_runtime = runtime;
	attr.sched_deadline = deadline;
	attr.sched_period = period;
	errno = 0;
	return syscall(SYS_sched_setattr, 0, &attr, 0);
}


static void
test_deadline(void)
{
	CHECK(set_deadline(30000000, 10000000, 30000000) == -1 && errno == EINVAL,
		"runtime above the deadline");
	CHECK(set_deadline(10000000, 0, 30000000) == -1 && errno == EINVAL,
		"zero deadline");
	CHECK(set_deadline(10000000, 40000000, 30000000) == -1 && errno == EINVAL,
		"deadline above the period");
	CHECK(set_deadline(100, 10000000, 30000000) == -1 && errno == EINVAL,
		"runtime below 1024 ns");
	// valid parameters: only the permission is missing (root may get 0)
	long result = set_deadline(10000000, 30000000, 30000000);
	CHECK(result == 0 || errno == EPERM, "valid parameters: %ld", result);
	printf("deadline\n");
}


static void
test_procfd(void)
{
	int dir = open("/proc/self", O_DIRECTORY | O_CLOEXEC);
	CHECK(dir >= 0, "open /proc/self");
	CHECK(syscall(SYS_pidfd_send_signal, dir, 0, NULL, 0) == 0,
		"pidfd_send_signal(/proc/self, 0)");
	close(dir);
	int fd = open(kFile, O_RDONLY);
	CHECK(fd >= 0, "open");
	errno = 0;
	CHECK(syscall(SYS_pidfd_send_signal, fd, 0, NULL, 0) == -1
		&& errno == EBADF, "a regular file");
	close(fd);
	printf("procfd\n");
}


static void
test_msgctl(void)
{
	int id = msgget(IPC_PRIVATE, IPC_CREAT | 0640);
	CHECK(id >= 0, "msgget");
	struct msqid_ds stat;
	memset(&stat, 0, sizeof(stat));
	CHECK(msgctl(id, IPC_STAT, &stat) == 0, "IPC_STAT");
	CHECK((stat.msg_perm.mode & 0777) == 0640, "mode %#o",
		(unsigned)stat.msg_perm.mode);
	CHECK(stat.msg_perm.uid == geteuid() && stat.msg_perm.cuid == geteuid(),
		"uid %u cuid %u, euid %u", (unsigned)stat.msg_perm.uid,
		(unsigned)stat.msg_perm.cuid, (unsigned)geteuid());
	CHECK(stat.msg_perm.gid == getegid() && stat.msg_perm.cgid == getegid(),
		"gid %u cgid %u, egid %u", (unsigned)stat.msg_perm.gid,
		(unsigned)stat.msg_perm.cgid, (unsigned)getegid());
	CHECK(msgctl(id, IPC_RMID, NULL) == 0, "IPC_RMID");
	printf("msgctl\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	test_fallocate();
	test_fsync();
	test_nanosleep();
	test_poll();
	test_deadline();
	test_procfd();
	test_msgctl();
	unlink(kFile);
	printf("ok\n");
	return 0;
}
