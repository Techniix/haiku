/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Process descriptors for Linux programs (batch 17, R4, with roadmap F-69's
 * native API; docs/design/renguin-security-model.md section 4.5). Static
 * glibc program; raw system calls, so that the C library's version does not
 * matter. One line per part, then "ok". The expectations were written from
 * the Linux 6.1 sources (kernel/pid.c: pidfd_open(), pidfd_getfd();
 * kernel/signal.c: pidfd_send_signal(); kernel/exit.c: waitid(P_PIDFD);
 * kernel/fork.c: CLONE_PIDFD, pidfd_poll()) and checked by running this
 * program natively on a Linux host ("libc-pidfd --host").
 *
 *  open      pidfd_open(): close-on-exec always; PIDFD_NONBLOCK gives
 *            O_NONBLOCK; read() EINVAL
 *  poll      not readable while the child runs; readable (poll, select,
 *            epoll) once it has exited, before and after the wait
 *  waitid    waitid(P_PIDFD): the child's si_pid and status; a pidfd of a
 *            team that is no child ECHILD; WNOHANG on a running child 0
 *            (si_pid 0); a PIDFD_NONBLOCK descriptor EAGAIN
 *  signal    pidfd_send_signal(): SIGTERM ends the child; ESRCH once it
 *            has exited; flags EINVAL
 *  siginfo   with a siginfo: SI_QUEUE and its value arrive; SI_USER to
 *            another process EPERM; si_signo other than the signal EINVAL
 *  getfd     pidfd_getfd(): the child's pipe end, close-on-exec, shares
 *            the open file; an unopened number EBADF; flags EINVAL
 *  clone     clone3() with CLONE_PIDFD (args.pidfd) and clone() with
 *            CLONE_PIDFD (the descriptor where parent_tid points); with
 *            CLONE_PARENT_SETTID (clone()) EINVAL. (CLONE_THREAD with
 *            CLONE_PIDFD is EINVAL on 6.1 and Renguin, allowed since 6.9:
 *            not checked here.)
 *  zombie    (review fix) pidfd_open() of a child that has exited and is not
 *            waited for: a descriptor, readable, waitid(P_PIDFD) reaps it
 *  clone_exit (review fix) clone3(CLONE_PIDFD) of children that exit at
 *            once: always a descriptor, readable
 *  errors    pidfd_open() of -1, of a pid that does not exist, of a thread
 *            that leads no group, with unknown flags; a descriptor that is
 *            no pidfd EBADF
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LX_SYS_pidfd_send_signal	424
#define LX_SYS_pidfd_open			434
#define LX_SYS_clone3				435
#define LX_SYS_pidfd_getfd			438
#define LX_P_PIDFD					3
#define LX_CLONE_PIDFD				0x00001000
#define LX_PIDFD_NONBLOCK			O_NONBLOCK

struct clone_args_ {
	uint64_t flags, pidfd, child_tid, parent_tid, exit_signal, stack,
		stack_size, tls, set_tid, set_tid_size, cgroup;
};

static const char* sPart;
static int sFailures;
static int sPartFailures;


static long
call(long result)
{
	return result == -1 ? -errno : result;
}


static void
expect(long result, long want, const char* what)
{
	if (result != want) {
		printf("FAIL %s: %s gave %ld, want %ld\n", sPart, what, result, want);
		sPartFailures++;
	}
}


static void
begin(const char* part)
{
	sPart = part;
	sPartFailures = 0;
}


static void
end(void)
{
	printf(sPartFailures == 0 ? "%s\n" : "FAIL %s\n", sPart);
	fflush(stdout);
	sFailures += sPartFailures;
}


static int
pidfd_open_(pid_t pid, unsigned flags)
{
	return (int)call(syscall(LX_SYS_pidfd_open, pid, flags));
}


static void
sleep_ms(int ms)
{
	struct timespec time = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&time, NULL);
}


static int
readable(int fd)
{
	struct pollfd pfd = { fd, POLLIN, 0 };
	if (poll(&pfd, 1, 0) < 0)
		return -errno;
	return (pfd.revents & POLLIN) != 0;
}


//! A child that waits until the pipe closes, then exits with \a code
static pid_t
child_waiting(int* pipeFD, int code)
{
	int fds[2];
	if (pipe(fds) != 0)
		return -1;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		close(fds[1]);
		char byte;
		while (read(fds[0], &byte, 1) > 0)
			;
		_exit(code);
	}
	close(fds[0]);
	*pipeFD = fds[1];
	return pid;
}


static void
part_open(void)
{
	begin("open");
	int pipeFD;
	pid_t pid = child_waiting(&pipeFD, 0);
	int fd = pidfd_open_(pid, 0);
	expect(fd >= 0, 1, "pidfd_open(child)");
	expect(fcntl(fd, F_GETFD) & FD_CLOEXEC, FD_CLOEXEC, "FD_CLOEXEC");
	expect(fcntl(fd, F_GETFL) & O_NONBLOCK, 0, "no O_NONBLOCK");
	char buffer[8];
	expect(call(read(fd, buffer, sizeof(buffer))), -EINVAL, "read()");
	int fd2 = pidfd_open_(pid, LX_PIDFD_NONBLOCK);
	expect(fcntl(fd2, F_GETFL) & O_NONBLOCK, O_NONBLOCK,
		"PIDFD_NONBLOCK's O_NONBLOCK");
	close(pipeFD);
	waitpid(pid, NULL, 0);
	close(fd);
	close(fd2);
	end();
}


static void
part_poll(void)
{
	begin("poll");
	int pipeFD;
	pid_t pid = child_waiting(&pipeFD, 3);
	int fd = pidfd_open_(pid, 0);
	int epoll = epoll_create1(EPOLL_CLOEXEC);
	struct epoll_event event = { EPOLLIN, { .fd = fd } };
	expect(call(epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &event)), 0,
		"epoll_ctl(ADD)");
	expect(readable(fd), 0, "readable while running");
	struct epoll_event got;
	expect(call(epoll_wait(epoll, &got, 1, 0)), 0, "epoll while running");
	close(pipeFD);
	// a blocking poll() wakes up when the child exits
	struct pollfd pfd = { fd, POLLIN, 0 };
	long polled;
	do {
		polled = call(poll(&pfd, 1, 10000));
	} while (polled == -EINTR);
	expect(polled, 1, "poll() until the exit");
	expect(readable(fd), 1, "readable after the exit, before the wait");
	expect(call(epoll_wait(epoll, &got, 1, 1000)), 1, "epoll after the exit");
	fd_set set;
	FD_ZERO(&set);
	FD_SET(fd, &set);
	struct timeval timeout = { 0, 0 };
	expect(call(select(fd + 1, &set, NULL, NULL, &timeout)), 1,
		"select() after the exit");
	waitpid(pid, NULL, 0);
	expect(readable(fd), 1, "readable after the wait");
	close(epoll);
	close(fd);
	end();
}


static void
part_waitid(void)
{
	begin("waitid");
	int pipeFD;
	pid_t pid = child_waiting(&pipeFD, 5);
	int fd = pidfd_open_(pid, 0);
	siginfo_t info;
	memset(&info, 0xff, sizeof(info));
	expect(call(waitid(LX_P_PIDFD, fd, &info, WEXITED | WNOHANG)), 0,
		"WNOHANG while running");
	expect(info.si_pid, 0, "its si_pid");
	int nonBlocking = pidfd_open_(pid, LX_PIDFD_NONBLOCK);
	expect(call(waitid(LX_P_PIDFD, nonBlocking, &info, WEXITED)), -EAGAIN,
		"a PIDFD_NONBLOCK descriptor while running");
	close(pipeFD);
	memset(&info, 0, sizeof(info));
	expect(call(waitid(LX_P_PIDFD, fd, &info, WEXITED)), 0,
		"waitid(P_PIDFD)");
	expect(info.si_pid, pid, "si_pid");
	expect(info.si_code, CLD_EXITED, "si_code");
	expect(info.si_status, 5, "si_status");
	expect(call(waitid(LX_P_PIDFD, fd, &info, WEXITED)), -ECHILD,
		"waitid() again");
	int self = pidfd_open_(getpid(), 0);
	expect(call(waitid(LX_P_PIDFD, self, &info, WEXITED | WNOHANG)),
		-ECHILD, "waitid() of a team that is no child");
	close(self);
	close(nonBlocking);
	close(fd);
	end();
}


static void
part_signal(void)
{
	begin("signal");
	int pipeFD;
	pid_t pid = child_waiting(&pipeFD, 0);
	int fd = pidfd_open_(pid, 0);
	// a flag no Linux knows (6.9 added PIDFD_SIGNAL_* in the low bits)
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, SIGTERM, NULL,
		1u << 8)), -EINVAL, "flags");
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, 0, NULL, 0)), 0,
		"signal 0");
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, SIGTERM, NULL, 0)), 0,
		"SIGTERM");
	int status;
	expect(waitpid(pid, &status, 0), pid, "waitpid()");
	expect(WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM, 1,
		"ended by SIGTERM");
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, SIGTERM, NULL, 0)),
		-ESRCH, "after the exit");
	close(pipeFD);
	close(fd);
	end();
}


static volatile sig_atomic_t sCode, sValue;


static void
record(int signal, siginfo_t* info, void* context)
{
	sCode = info->si_code;
	sValue = info->si_value.sival_int;
}


static void
part_siginfo(void)
{
	begin("siginfo");
	int fds[2];
	if (pipe(fds) != 0)
		sPartFailures++;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		struct sigaction action;
		memset(&action, 0, sizeof(action));
		action.sa_sigaction = record;
		action.sa_flags = SA_SIGINFO;
		sigaction(SIGUSR1, &action, NULL);
		char byte = 'r';
		if (write(fds[1], &byte, 1) != 1)
			_exit(9);
		for (int i = 0; i < 1000 && sCode == 0; i++)
			sleep_ms(10);
		_exit(sCode == SI_QUEUE && sValue == 42 ? 0 : 1);
	}
	char byte;
	if (read(fds[0], &byte, 1) != 1)
		sPartFailures++;
	int fd = pidfd_open_(pid, 0);
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	info.si_signo = SIGUSR1;
	info.si_code = SI_USER;
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, SIGUSR1, &info, 0)),
		-EPERM, "SI_USER to another process");
	info.si_code = SI_QUEUE;
	info.si_signo = SIGUSR2;
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, SIGUSR1, &info, 0)),
		-EINVAL, "si_signo other than the signal");
	info.si_signo = SIGUSR1;
	info.si_value.sival_int = 42;
	info.si_pid = getpid();
	info.si_uid = getuid();
	expect(call(syscall(LX_SYS_pidfd_send_signal, fd, SIGUSR1, &info, 0)), 0,
		"SI_QUEUE");
	int status;
	expect(waitpid(pid, &status, 0), pid, "waitpid()");
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"the child saw SI_QUEUE and 42");
	close(fd);
	close(fds[0]);
	close(fds[1]);
	end();
}


static void
part_getfd(void)
{
	begin("getfd");
	int fds[2], ready[2];
	if (pipe(fds) != 0 || pipe(ready) != 0)
		sPartFailures++;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		// the write end at 100 in the child only; it reads what the parent
		// writes through its copy
		dup2(fds[1], 100);
		close(fds[1]);
		char byte = 'r';
		if (write(ready[1], &byte, 1) != 1)
			_exit(9);
		if (read(fds[0], &byte, 1) != 1)
			_exit(8);
		_exit(byte == 'x' ? 0 : 1);
	}
	close(fds[1]);
	char byte;
	if (read(ready[0], &byte, 1) != 1)
		sPartFailures++;
	expect(fcntl(100, F_GETFD), -1, "100 is not open in the parent");
	int fd = pidfd_open_(pid, 0);
	expect(call(syscall(LX_SYS_pidfd_getfd, fd, 100, 1)), -EINVAL, "flags");
	expect(call(syscall(LX_SYS_pidfd_getfd, fd, 101, 0)), -EBADF,
		"an unopened number");
	int copy = (int)call(syscall(LX_SYS_pidfd_getfd, fd, 100, 0));
	expect(copy >= 0, 1, "pidfd_getfd(100)");
	if (copy < 0)
		kill(pid, SIGKILL);		// it would wait for the byte forever
	expect(fcntl(copy, F_GETFD) & FD_CLOEXEC, FD_CLOEXEC, "FD_CLOEXEC");
	byte = 'x';
	expect(call(write(copy, &byte, 1)), 1, "a write through the copy");
	int status;
	expect(waitpid(pid, &status, 0), pid, "waitpid()");
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"the child read it");
	expect(call(syscall(LX_SYS_pidfd_getfd, fd, 100, 0)), -ESRCH,
		"after the exit");
	close(copy);
	close(fd);
	end();
}


static void
part_clone(void)
{
	begin("clone");
	int pidfd = -1;
	struct clone_args_ args;
	memset(&args, 0, sizeof(args));
	args.flags = LX_CLONE_PIDFD;
	args.pidfd = (uint64_t)(uintptr_t)&pidfd;
	args.exit_signal = SIGCHLD;
	fflush(stdout);
	long pid = syscall(LX_SYS_clone3, &args, sizeof(args));
	if (pid == 0)
		_exit(4);
	expect(pid > 0, 1, "clone3(CLONE_PIDFD)");
	expect(pidfd >= 0, 1, "its descriptor");
	expect(fcntl(pidfd, F_GETFD) & FD_CLOEXEC, FD_CLOEXEC, "FD_CLOEXEC");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	expect(call(waitid(LX_P_PIDFD, pidfd, &info, WEXITED)), 0,
		"waitid(P_PIDFD)");
	expect(info.si_pid, pid, "si_pid");
	expect(info.si_status, 4, "si_status");
	close(pidfd);

	int slot = -1;
	pid = syscall(SYS_clone, LX_CLONE_PIDFD | SIGCHLD, 0, &slot, 0, 0);
	if (pid == 0)
		_exit(6);
	expect(pid > 0, 1, "clone(CLONE_PIDFD)");
	expect(slot >= 0, 1, "the descriptor at parent_tid");
	struct pollfd pfd = { slot, POLLIN, 0 };
	long polled;
	do {
		polled = call(poll(&pfd, 1, 10000));
	} while (polled == -EINTR);
	expect(polled, 1, "poll() until the exit");
	int status;
	expect(waitpid((pid_t)pid, &status, 0), pid, "waitpid()");
	expect(WEXITSTATUS(status), 6, "its status");
	close(slot);

	expect(call(syscall(SYS_clone, LX_CLONE_PIDFD | CLONE_PARENT_SETTID
		| SIGCHLD, 0, &slot, 0, 0)), -EINVAL,
		"clone(CLONE_PIDFD | CLONE_PARENT_SETTID)");
	end();
}


static void*
thread_sleeps(void* cookie)
{
	*(pid_t*)cookie = (pid_t)syscall(SYS_gettid);
	sleep_ms(500);
	return NULL;
}


static void
part_errors(void)
{
	begin("errors");
	expect(pidfd_open_(-1, 0), -EINVAL, "pidfd_open(-1)");
	expect(pidfd_open_(4194303, 0), -ESRCH, "a pid that does not exist");
	expect(pidfd_open_(getpid(), 1), -EINVAL, "unknown flags");
	pid_t tid = 0;
	pthread_t thread;
	pthread_create(&thread, NULL, thread_sleeps, &tid);
	for (int i = 0; i < 100 && tid == 0; i++)
		sleep_ms(10);
	// 6.1 (and Renguin): EINVAL; pidfs kernels (6.9+): ENOENT
	int result = pidfd_open_(tid, 0);
	expect(result == -EINVAL || result == -ENOENT, 1,
		"a thread that leads no group");
	pthread_join(thread, NULL);
	int fds[2];
	if (pipe(fds) != 0)
		sPartFailures++;
	expect(call(syscall(LX_SYS_pidfd_send_signal, fds[0], SIGTERM, NULL, 0)),
		-EBADF, "pidfd_send_signal() of a pipe");
	expect(call(syscall(LX_SYS_pidfd_getfd, fds[0], 0, 0)), -EBADF,
		"pidfd_getfd() of a pipe");
	siginfo_t info;
	expect(call(waitid(LX_P_PIDFD, fds[0], &info, WEXITED | WNOHANG)),
		-EBADF, "waitid(P_PIDFD) of a pipe");
	close(fds[0]);
	close(fds[1]);
	end();
}


// Regressions of the PR A review (R4 review fix round)


static void
part_zombie(void)
{
	begin("zombie");
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0)
		_exit(9);
	// a zombie: exited, not waited for
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	expect(call(waitid(P_PID, pid, &info, WEXITED | WNOWAIT)), 0,
		"waitid(WNOWAIT)");
	int fd = pidfd_open_(pid, 0);
	expect(fd >= 0, 1, "pidfd_open() of a zombie");
	expect(readable(fd), 1, "readable");
	memset(&info, 0, sizeof(info));
	expect(call(waitid(LX_P_PIDFD, fd, &info, WEXITED)), 0,
		"waitid(P_PIDFD) of it");
	expect(info.si_status, 9, "its status");
	close(fd);
	end();
}


static void
part_clone_exit(void)
{
	begin("clone_exit");
	int bad = 0;
	for (int i = 0; i < 40; i++) {
		int pidfd = -1;
		struct clone_args_ args;
		memset(&args, 0, sizeof(args));
		args.flags = LX_CLONE_PIDFD;
		args.pidfd = (uint64_t)(uintptr_t)&pidfd;
		args.exit_signal = SIGCHLD;
		fflush(stdout);
		long pid = syscall(LX_SYS_clone3, &args, sizeof(args));
		if (pid == 0)
			_exit(0);
		struct pollfd pfd = { pidfd, POLLIN, 0 };
		long polled;
		do {
			polled = call(poll(&pfd, 1, 10000));
		} while (polled == -EINTR);
		if (pid <= 0 || pidfd < 0 || polled != 1)
			bad++;
		waitpid((pid_t)pid, NULL, 0);
		close(pidfd);
	}
	expect(bad, 0, "children that exit at once, with CLONE_PIDFD");
	end();
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	part_open();
	part_poll();
	part_waitid();
	part_signal();
	part_siginfo();
	part_getfd();
	part_clone();
	part_errors();
	part_zombie();
	part_clone_exit();
	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}
