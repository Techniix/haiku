/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest conformance test for process descriptors (pidfds) as a native
	Renga API (roadmap F-69, decision A-8; the kernel object is shared with
	Renguin's pidfd_open(), R4). Checks what Linux documents in
	pidfd_open(2), pidfd_send_signal(2), pidfd_getfd(2) and waitid(2) with
	P_PIDFD, which Rust's standard library, GLib, Chromium and Electron use.
	Output format: see 3rdparty/ce/README.md.

	The calls are looked up at run time (weak symbols), so that the test
	also builds and runs on a libroot without them, and fails there.
*/


#if __has_include(<sys/pidfd.h>)
#	include <sys/pidfd.h>
#endif

#include <OS.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>


#define SUITE "pidfd"

#ifndef PIDFD_NONBLOCK
#	define PIDFD_NONBLOCK O_NONBLOCK
#endif
static const idtype_t kPidFD = (idtype_t)3;		// P_PIDFD

extern "C" {
int pidfd_open(pid_t pid, unsigned int flags) __attribute__((weak));
int pidfd_send_signal(int pidfd, int sig, siginfo_t* info,
	unsigned int flags) __attribute__((weak));
int pidfd_getfd(int pidfd, int targetfd, unsigned int flags)
	__attribute__((weak));
pid_t pidfd_getpid(int pidfd) __attribute__((weak));
}


static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[256];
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


static bool
readable(int fd)
{
	struct pollfd pfd = { fd, POLLIN, 0 };
	return poll(&pfd, 1, 0) == 1 && (pfd.revents & POLLIN) != 0;
}


//! A child that waits until \a *_pipe closes, then exits with \a code
static pid_t
child_waiting(int* _pipe, int code)
{
	int fds[2];
	if (pipe(fds) != 0)
		return -1;
	pid_t pid = fork();
	if (pid == 0) {
		close(fds[1]);
		char byte;
		while (read(fds[0], &byte, 1) > 0)
			;
		_exit(code);
	}
	close(fds[0]);
	*_pipe = fds[1];
	return pid;
}


static volatile sig_atomic_t sCode;
static volatile sig_atomic_t sValue;


static void
record(int signal, siginfo_t* info, void* context)
{
	sCode = info->si_code;
	sValue = info->si_value.sival_int;
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	bool present = pidfd_open != NULL && pidfd_send_signal != NULL
		&& pidfd_getfd != NULL && pidfd_getpid != NULL;
	report("api", present, "%s", present ? "" : "not in libroot");
	if (!present) {
		printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
		return 1;
	}

	// open: close-on-exec, PIDFD_NONBLOCK, the team's ID, read() EINVAL
	int pipeFD;
	pid_t pid = child_waiting(&pipeFD, 5);
	int fd = pidfd_open(pid, 0);
	report("open", fd >= 0 && (fcntl(fd, F_GETFD) & FD_CLOEXEC) != 0
		&& (fcntl(fd, F_GETFL) & O_NONBLOCK) == 0, "fd %d: %s", fd,
		fd < 0 ? strerror(errno) : "");
	report("getpid", pidfd_getpid(fd) == pid, "%d", (int)pidfd_getpid(fd));
	char buffer[8];
	errno = 0;
	report("read_einval", read(fd, buffer, sizeof(buffer)) < 0
		&& errno == EINVAL, "%s", strerror(errno));
	int nonBlocking = pidfd_open(pid, PIDFD_NONBLOCK);
	report("open_nonblock", nonBlocking >= 0
		&& (fcntl(nonBlocking, F_GETFL) & O_NONBLOCK) != 0, "fd %d",
		nonBlocking);

	// not readable while running; waitid() WNOHANG 0, non-blocking EAGAIN
	report("poll_running", !readable(fd), "");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	int result = waitid(kPidFD, fd, &info, WEXITED | WNOHANG);
	report("waitid_wnohang", result == 0 && info.si_pid == 0,
		"result %d, si_pid %d", result, (int)info.si_pid);
	errno = 0;
	result = waitid(kPidFD, nonBlocking, &info, WEXITED);
	report("waitid_nonblock", result < 0 && errno == EAGAIN, "%s",
		strerror(errno));

	// readable (poll, select, epoll) once the child has exited
	int epoll = epoll_create1(EPOLL_CLOEXEC);
	struct epoll_event event = {};
	event.events = EPOLLIN;
	event.data.fd = fd;
	result = epoll_ctl(epoll, EPOLL_CTL_ADD, fd, &event);
	report("epoll_add", result == 0, "%s", result == 0 ? "" : strerror(errno));
	close(pipeFD);
	struct pollfd pfd = { fd, POLLIN, 0 };
	// Haiku's SIGCHLD interrupts blocking calls (PORTING.md, signalfd)
	do {
		result = poll(&pfd, 1, 10000);
	} while (result < 0 && errno == EINTR);
	report("poll_exit", result == 1 && (pfd.revents & POLLIN) != 0,
		"result %d revents %#x", result, pfd.revents);
	struct epoll_event got;
	do {
		result = epoll_wait(epoll, &got, 1, 1000);
	} while (result < 0 && errno == EINTR);
	report("epoll_exit", result == 1 && got.data.fd == fd, "result %d",
		result);
	fd_set set;
	FD_ZERO(&set);
	FD_SET(fd, &set);
	struct timeval timeout = { 0, 0 };
	report("select_exit", select(fd + 1, &set, NULL, NULL, &timeout) == 1,
		"");
	close(epoll);

	// waitid(P_PIDFD)
	memset(&info, 0, sizeof(info));
	result = waitid(kPidFD, fd, &info, WEXITED);
	report("waitid", result == 0 && info.si_pid == pid
		&& info.si_code == CLD_EXITED && info.si_status == 5,
		"result %d si_pid %d code %d status %d", result, (int)info.si_pid,
		info.si_code, info.si_status);
	report("poll_after_wait", readable(fd), "");
	errno = 0;
	result = pidfd_send_signal(fd, SIGTERM, NULL, 0);
	report("signal_exited", result < 0 && errno == ESRCH, "%s",
		strerror(errno));
	close(fd);
	close(nonBlocking);

	// pidfd_send_signal(): SIGTERM ends the child
	pid = child_waiting(&pipeFD, 0);
	fd = pidfd_open(pid, 0);
	errno = 0;
	result = pidfd_send_signal(fd, SIGTERM, NULL, 1);
	report("signal_flags", result < 0 && errno == EINVAL, "%s",
		strerror(errno));
	result = pidfd_send_signal(fd, SIGTERM, NULL, 0);
	int status = 0;
	pid_t waited = waitpid(pid, &status, 0);
	report("signal", result == 0 && waited == pid && WIFSIGNALED(status)
		&& WTERMSIG(status) == SIGTERM, "result %d status %#x", result,
		status);
	close(pipeFD);
	close(fd);

	// with a siginfo: SI_QUEUE and its value arrive; SI_USER is EPERM
	int ready[2];
	pipe(ready);
	pid = fork();
	if (pid == 0) {
		struct sigaction action = {};
		action.sa_sigaction = record;
		action.sa_flags = SA_SIGINFO;
		sigaction(SIGUSR1, &action, NULL);
		write(ready[1], "r", 1);
		for (int i = 0; i < 1000 && sCode == 0; i++)
			snooze(10000);
		_exit(sCode == SI_QUEUE && sValue == 42 ? 0 : 1);
	}
	read(ready[0], buffer, 1);
	fd = pidfd_open(pid, 0);
	memset(&info, 0, sizeof(info));
	info.si_signo = SIGUSR1;
	info.si_code = SI_USER;
	errno = 0;
	result = pidfd_send_signal(fd, SIGUSR1, &info, 0);
	report("siginfo_eperm", result < 0 && errno == EPERM, "%s",
		strerror(errno));
	info.si_code = SI_QUEUE;
	info.si_value.sival_int = 42;
	result = pidfd_send_signal(fd, SIGUSR1, &info, 0);
	waited = waitpid(pid, &status, 0);
	report("siginfo_queue", result == 0 && waited == pid
		&& WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"result %d status %#x", result, status);
	close(fd);
	close(ready[0]);
	close(ready[1]);

	// pidfd_getfd(): the child's pipe end, close-on-exec, shared
	int fds[2];
	pipe(fds);
	pipe(ready);
	pid = fork();
	if (pid == 0) {
		dup2(fds[1], 100);
		close(fds[1]);
		write(ready[1], "r", 1);
		char byte = 0;
		if (read(fds[0], &byte, 1) != 1)
			_exit(8);
		_exit(byte == 'x' ? 0 : 1);
	}
	close(fds[1]);
	read(ready[0], buffer, 1);
	fd = pidfd_open(pid, 0);
	errno = 0;
	result = pidfd_getfd(fd, 101, 0);
	report("getfd_ebadf", result < 0 && errno == EBADF, "%s",
		strerror(errno));
	int copy = pidfd_getfd(fd, 100, 0);
	if (copy < 0)
		kill(pid, SIGKILL);		// it would wait for the byte forever
	bool cloexec = copy >= 0 && (fcntl(copy, F_GETFD) & FD_CLOEXEC) != 0;
	bool wrote = copy >= 0 && write(copy, "x", 1) == 1;
	waited = waitpid(pid, &status, 0);
	report("getfd", cloexec && wrote && waited == pid && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0, "copy %d status %#x", copy, status);
	close(copy);
	close(fd);
	close(fds[0]);
	close(ready[0]);
	close(ready[1]);

	// (review fix) a child that has exited and is not waited for: a
	// descriptor, readable, and waitid(P_PIDFD) reaps it, as on Linux
	pid = fork();
	if (pid == 0)
		_exit(9);
	memset(&info, 0, sizeof(info));
	waitid(P_PID, pid, &info, WEXITED | WNOWAIT);
	fd = pidfd_open(pid, 0);
	bool zombieReadable = fd >= 0 && readable(fd);
	memset(&info, 0, sizeof(info));
	result = fd >= 0 ? waitid(kPidFD, fd, &info, WEXITED) : -1;
	report("open_zombie", zombieReadable && result == 0 && info.si_pid == pid
		&& info.si_status == 9, "fd %d result %d status %d", fd, result,
		info.si_status);
	close(fd);

	// errors
	errno = 0;
	report("open_einval", pidfd_open(-1, 0) < 0 && errno == EINVAL, "%s",
		strerror(errno));
	errno = 0;
	report("open_esrch", pidfd_open(0x7ffffff0, 0) < 0 && errno == ESRCH,
		"%s", strerror(errno));
	errno = 0;
	report("open_flags", pidfd_open(getpid(), 1) < 0 && errno == EINVAL, "%s",
		strerror(errno));
	errno = 0;
	result = pidfd_send_signal(0, SIGTERM, NULL, 0);
	report("signal_ebadf", result < 0 && errno == EBADF, "%s",
		strerror(errno));
	fd = pidfd_open(getpid(), 0);
	errno = 0;
	result = waitid(kPidFD, fd, &info, WEXITED | WNOHANG);
	report("waitid_echild", result < 0 && errno == ECHILD, "%s",
		strerror(errno));
	close(fd);
	// the kernel team's descriptors are never handed out
	fd = pidfd_open(B_SYSTEM_TEAM, 0);
	errno = 0;
	result = fd >= 0 ? pidfd_getfd(fd, 0, 0) : -1;
	report("getfd_kernel", fd >= 0 && result < 0 && errno == EPERM,
		"fd %d: %s", fd, strerror(errno));
	close(fd);

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	return sFailures > 0 ? 1 : 0;
}
