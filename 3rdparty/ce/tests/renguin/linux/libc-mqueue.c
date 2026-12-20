/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 19, R19 PR 2): POSIX message queues through glibc's
 * mq_* functions (calls 240-245), on Renga's native queues. Written from
 * mq_overview(7) and the mq_* manual pages. One line per part, then "ok";
 * a part that fails prints "FAIL: ..." and exits 1. An alarm ends a run
 * that hangs.
 *
 *  open      O_CREAT | O_EXCL with an mq_attr; mq_getattr gives it back
 *  order     highest priority first, oldest first within a priority, with
 *            the priorities returned
 *  nonblock  mq_setattr(O_NONBLOCK): an empty queue is EAGAIN, mq_getattr
 *            shows the flag; a full queue's send is EAGAIN
 *  timeout   mq_timedreceive with an absolute time 200 ms ahead waits and
 *            ends with ETIMEDOUT; a tv_nsec out of range is EINVAL
 *  notify    SIGEV_SIGNAL: a message into the empty queue sends SIGUSR1
 *            with SI_MESGQ and the sigevent's value, once
 *  poll      poll() reports POLLIN with a message queued
 *  errors    opening a missing queue is ENOENT, O_EXCL on an existing one
 *            EEXIST, a name with a second '/' EACCES; after mq_unlink the
 *            name is gone
 *  fork      a fork()ed child sends, the parent receives
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <mqueue.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


#define NAME "/renguin-r19-mq"

static volatile sig_atomic_t sNotified;
static volatile int sCode;
static volatile int sValue;


static void
fail(const char* what)
{
	printf("FAIL: %s: errno %d (%s)\n", what, errno, strerror(errno));
	mq_unlink(NAME);
	exit(1);
}


static void
notified(int signal, siginfo_t* info, void* context)
{
	sNotified++;
	sCode = info->si_code;
	sValue = info->si_value.sival_int;
}


int
main(void)
{
	alarm(30);
	mq_unlink(NAME);

	// open
	struct mq_attr attr = { 0 };
	attr.mq_maxmsg = 4;
	attr.mq_msgsize = 32;
	mqd_t queue = mq_open(NAME, O_CREAT | O_EXCL | O_RDWR, 0600, &attr);
	if (queue == (mqd_t)-1)
		fail("mq_open");
	struct mq_attr got;
	if (mq_getattr(queue, &got) != 0 || got.mq_maxmsg != 4
		|| got.mq_msgsize != 32 || got.mq_curmsgs != 0 || got.mq_flags != 0)
		fail("mq_getattr");
	puts("open");

	// order
	if (mq_send(queue, "a", 1, 1) != 0 || mq_send(queue, "b", 1, 5) != 0
		|| mq_send(queue, "c", 1, 1) != 0)
		fail("mq_send");
	const char* wanted = "bac";
	const unsigned wantedPriority[] = { 5, 1, 1 };
	for (int i = 0; i < 3; i++) {
		char buffer[32];
		unsigned priority = 99;
		ssize_t size = mq_receive(queue, buffer, sizeof(buffer), &priority);
		if (size != 1 || buffer[0] != wanted[i]
			|| priority != wantedPriority[i])
			fail("mq_receive order");
	}
	puts("order");

	// nonblock
	struct mq_attr newAttr = { 0 };
	newAttr.mq_flags = O_NONBLOCK;
	if (mq_setattr(queue, &newAttr, NULL) != 0)
		fail("mq_setattr");
	char buffer[32];
	errno = 0;
	if (mq_receive(queue, buffer, sizeof(buffer), NULL) != -1
		|| errno != EAGAIN)
		fail("empty nonblocking receive");
	if (mq_getattr(queue, &got) != 0 || got.mq_flags != O_NONBLOCK)
		fail("mq_getattr O_NONBLOCK");
	for (int i = 0; i < 4; i++) {
		if (mq_send(queue, "x", 1, 0) != 0)
			fail("filling send");
	}
	errno = 0;
	if (mq_send(queue, "x", 1, 0) != -1 || errno != EAGAIN)
		fail("full nonblocking send");
	for (int i = 0; i < 4; i++)
		mq_receive(queue, buffer, sizeof(buffer), NULL);
	newAttr.mq_flags = 0;
	if (mq_setattr(queue, &newAttr, NULL) != 0)
		fail("mq_setattr blocking");
	puts("nonblock");

	// timeout
	struct timespec start, deadline, end;
	clock_gettime(CLOCK_REALTIME, &start);
	deadline = start;
	deadline.tv_nsec += 200000000;
	if (deadline.tv_nsec >= 1000000000) {
		deadline.tv_sec++;
		deadline.tv_nsec -= 1000000000;
	}
	errno = 0;
	if (mq_timedreceive(queue, buffer, sizeof(buffer), NULL, &deadline) != -1
		|| errno != ETIMEDOUT)
		fail("mq_timedreceive timeout");
	clock_gettime(CLOCK_REALTIME, &end);
	long elapsed = (end.tv_sec - start.tv_sec) * 1000
		+ (end.tv_nsec - start.tv_nsec) / 1000000;
	if (elapsed < 150) {
		printf("FAIL: timeout after %ld ms\n", elapsed);
		return 1;
	}
	deadline.tv_nsec = 1000000000;
	errno = 0;
	if (mq_timedreceive(queue, buffer, sizeof(buffer), NULL, &deadline) != -1
		|| errno != EINVAL)
		fail("mq_timedreceive bad tv_nsec");
	puts("timeout");

	// notify
	struct sigaction action = { 0 };
	action.sa_sigaction = notified;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &action, NULL);
	struct sigevent event = { 0 };
	event.sigev_notify = SIGEV_SIGNAL;
	event.sigev_signo = SIGUSR1;
	event.sigev_value.sival_int = 42;
	if (mq_notify(queue, &event) != 0)
		fail("mq_notify");
	if (mq_send(queue, "n", 1, 0) != 0)
		fail("notify send");
	for (int i = 0; i < 100 && sNotified == 0; i++)
		usleep(10000);
	if (sNotified != 1 || sCode != SI_MESGQ || sValue != 42) {
		printf("FAIL: notified %d, code %d, value %d\n", (int)sNotified,
			sCode, sValue);
		return 1;
	}
	puts("notify");

	// poll
	struct pollfd pollFD = { queue, POLLIN, 0 };
	if (poll(&pollFD, 1, 1000) != 1 || (pollFD.revents & POLLIN) == 0)
		fail("poll");
	mq_receive(queue, buffer, sizeof(buffer), NULL);
	puts("poll");

	// errors
	errno = 0;
	if (mq_open("/renguin-r19-missing", O_RDONLY) != (mqd_t)-1
		|| errno != ENOENT)
		fail("missing queue");
	errno = 0;
	if (mq_open(NAME, O_CREAT | O_EXCL | O_RDWR, 0600, &attr) != (mqd_t)-1
		|| errno != EEXIST)
		fail("O_EXCL");
	errno = 0;
	if (mq_open("/a/b", O_CREAT | O_RDWR, 0600, NULL) != (mqd_t)-1
		|| errno != EACCES)
		fail("second slash");
	puts("errors");

	// fork
	pid_t child = fork();
	if (child == 0) {
		_exit(mq_send(queue, "f", 1, 3) == 0 ? 0 : 1);
	}
	unsigned priority = 0;
	ssize_t size = mq_receive(queue, buffer, sizeof(buffer), &priority);
	int status = 0;
	waitpid(child, &status, 0);
	if (size != 1 || buffer[0] != 'f' || priority != 3 || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0)
		fail("fork");
	puts("fork");

	mq_close(queue);
	if (mq_unlink(NAME) != 0)
		fail("mq_unlink");
	errno = 0;
	if (mq_open(NAME, O_RDONLY) != (mqd_t)-1 || errno != ENOENT)
		fail("open after unlink");

	puts("ok");
	return 0;
}
