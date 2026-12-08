/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 18, R16 PR 2): futex_waitv() (call 449 on x86-64 and
 * on i386), which Wine's and Proton's fsync use to wait on several futexes
 * at once. Built for x86-64 and (as i386.libc-futex-waitv) for i386; struct
 * futex_waitv has the same 24-byte layout on both. Written from the
 * futex_waitv(2) manual page and the uapi header's constants. One line per
 * part, then "ok"; a part that fails prints "FAIL: ..." and exits 1. An
 * alarm ends a run that hangs.
 *
 *  wake     a thread waits on three futexes; a FUTEX_WAKE on the second
 *           one wakes it and futex_waitv() returns 1
 *  eagain   one value does not match: EAGAIN, without sleeping
 *  timeout  an absolute timeout on CLOCK_MONOTONIC and on CLOCK_REALTIME
 *           ends the wait with ETIMEDOUT, not before it; another clock is
 *           EINVAL
 *  max      128 entries are accepted (and time out); 0 and 129 are EINVAL
 *  einval   a size other than FUTEX2_SIZE_U32, an unknown flag, a nonzero
 *           __reserved, a nonzero flags argument, a misaligned address and
 *           a value wider than 32 bits are EINVAL
 *  efault   an unreadable array, an unmapped futex address and an address
 *           beyond the user range are EFAULT
 *  shared   a shared (not FUTEX2_PRIVATE) futex in MAP_SHARED memory: a
 *           forked child waits with futex_waitv(), the parent wakes it with
 *           FUTEX_WAKE
 *  restart  (R16 PR 3) a signal whose handler has SA_RESTART interrupts the
 *           wait: the call is restarted (Linux's ERESTARTSYS) and returns
 *           the index of the futex woken afterwards; without SA_RESTART it
 *           is EINTR
 */
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond, what) do { \
	if (!(cond)) { \
		printf("FAIL: %s (line %d, errno %d)\n", what, __LINE__, errno); \
		fflush(stdout); \
		exit(1); \
	} \
} while (0)

// the uapi header's values (linux/futex.h); defined here so that the test
// does not depend on the root's kernel headers
#define NR_FUTEX_WAITV		449
#define FUTEX_WAITV_MAX		128
#define FUTEX2_SIZE_U8		0x00
#define FUTEX2_SIZE_U32		0x02
#define FUTEX2_PRIVATE		128
#define WAKE				1
#define PRIVATE_FLAG		128

struct waitv {
	uint64_t	val;
	uint64_t	uaddr;
	uint32_t	flags;
	uint32_t	reserved;
};

_Static_assert(sizeof(struct waitv) == 24, "struct futex_waitv is 24 bytes");

// the kernel's timespec: 64-bit fields on i386 too
struct ktimespec {
	int64_t	sec;
	int64_t	nsec;
};

static long
futex_waitv(struct waitv* waiters, unsigned count, unsigned flags,
	struct ktimespec* timeout, int clock)
{
	return syscall(NR_FUTEX_WAITV, waiters, count, flags, timeout, clock);
}

static long
futex_wake(uint32_t* word, int count, int isPrivate)
{
	return syscall(SYS_futex, word, WAKE | (isPrivate ? PRIVATE_FLAG : 0),
		count, NULL, NULL, 0);
}

static int64_t
now_ns(int clock)
{
	struct timespec ts;
	clock_gettime(clock, &ts);
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static struct ktimespec
deadline(int clock, int64_t fromNowNs)
{
	int64_t t = now_ns(clock) + fromNowNs;
	struct ktimespec ts = { t / 1000000000, t % 1000000000 };
	return ts;
}

static void
entry(struct waitv* waiter, uint32_t* word, uint32_t value, uint32_t flags)
{
	memset(waiter, 0, sizeof(*waiter));
	waiter->val = value;
	waiter->uaddr = (uint64_t)(uintptr_t)word;
	waiter->flags = flags;
}

static uint32_t sWords[FUTEX_WAITV_MAX + 1];
static struct waitv sWaiters[FUTEX_WAITV_MAX + 1];
static long sResult;
static int sErrno;

static void*
waiter_thread(void* arg)
{
	(void)arg;
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 10000000000LL);
	sResult = futex_waitv(sWaiters, 3, 0, &timeout, CLOCK_MONOTONIC);
	sErrno = errno;
	return NULL;
}

static void
part_wake(void)
{
	for (int i = 0; i < 3; i++) {
		sWords[i] = 10 + i;
		entry(&sWaiters[i], &sWords[i], 10 + i,
			FUTEX2_SIZE_U32 | FUTEX2_PRIVATE);
	}
	pthread_t thread;
	CHECK(pthread_create(&thread, NULL, waiter_thread, NULL) == 0,
		"pthread_create");
	// wake the second futex once its waiter is queued
	long woken = 0;
	for (int i = 0; i < 5000 && woken == 0; i++) {
		woken = futex_wake(&sWords[1], 1, 1);
		if (woken == 0)
			usleep(1000);
	}
	CHECK(woken == 1, "FUTEX_WAKE found the futex_waitv() waiter");
	pthread_join(thread, NULL);
	errno = sErrno;
	CHECK(sResult == 1, "futex_waitv() returns the woken index");
	printf("wake\n");
}

static void
part_eagain(void)
{
	for (int i = 0; i < 3; i++) {
		sWords[i] = 20 + i;
		entry(&sWaiters[i], &sWords[i], 20 + i,
			FUTEX2_SIZE_U32 | FUTEX2_PRIVATE);
	}
	sWaiters[2].val = 99;
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 5000000000LL);
	errno = 0;
	CHECK(futex_waitv(sWaiters, 3, 0, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EAGAIN, "a value mismatch is EAGAIN");
	CHECK(now_ns(CLOCK_MONOTONIC) < (int64_t)timeout.sec * 1000000000,
		"EAGAIN without sleeping");
	printf("eagain\n");
}

static void
part_timeout(void)
{
	sWords[0] = 5;
	entry(&sWaiters[0], &sWords[0], 5, FUTEX2_SIZE_U32 | FUTEX2_PRIVATE);
	int clocks[2] = { CLOCK_MONOTONIC, CLOCK_REALTIME };
	for (int i = 0; i < 2; i++) {
		struct ktimespec timeout = deadline(clocks[i], 50000000);
		errno = 0;
		CHECK(futex_waitv(sWaiters, 1, 0, &timeout, clocks[i]) == -1
			&& errno == ETIMEDOUT, "timeout is ETIMEDOUT");
		CHECK(now_ns(clocks[i])
				>= timeout.sec * 1000000000 + timeout.nsec - 1000000,
			"not before the deadline");
	}
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 50000000);
	errno = 0;
	CHECK(futex_waitv(sWaiters, 1, 0, &timeout, CLOCK_PROCESS_CPUTIME_ID)
		== -1 && errno == EINVAL, "another clock is EINVAL");
	timeout.nsec = 1000000000;
	errno = 0;
	CHECK(futex_waitv(sWaiters, 1, 0, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EINVAL, "an invalid timespec is EINVAL");
	printf("timeout\n");
}

static void
part_max(void)
{
	for (int i = 0; i <= FUTEX_WAITV_MAX; i++) {
		sWords[i] = i;
		entry(&sWaiters[i], &sWords[i], i, FUTEX2_SIZE_U32 | FUTEX2_PRIVATE);
	}
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 20000000);
	errno = 0;
	CHECK(futex_waitv(sWaiters, FUTEX_WAITV_MAX, 0, &timeout,
		CLOCK_MONOTONIC) == -1 && errno == ETIMEDOUT, "128 entries wait");
	errno = 0;
	CHECK(futex_waitv(sWaiters, FUTEX_WAITV_MAX + 1, 0, &timeout,
		CLOCK_MONOTONIC) == -1 && errno == EINVAL, "129 entries are EINVAL");
	errno = 0;
	CHECK(futex_waitv(sWaiters, 0, 0, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EINVAL, "0 entries are EINVAL");
	printf("max\n");
}

static void
expect_einval(const char* what)
{
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 1000000000);
	errno = 0;
	CHECK(futex_waitv(sWaiters, 2, 0, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EINVAL, what);
}

static void
reset_two(void)
{
	for (int i = 0; i < 2; i++) {
		sWords[i] = 7;
		entry(&sWaiters[i], &sWords[i], 7, FUTEX2_SIZE_U32 | FUTEX2_PRIVATE);
	}
}

static void
part_einval(void)
{
	reset_two();
	sWaiters[1].flags = FUTEX2_SIZE_U8 | FUTEX2_PRIVATE;
	expect_einval("FUTEX2_SIZE_U8 is EINVAL");
	reset_two();
	sWaiters[1].flags |= 0x10000;
	expect_einval("an unknown flag is EINVAL");
	reset_two();
	sWaiters[1].reserved = 1;
	expect_einval("a nonzero __reserved is EINVAL");
	reset_two();
	sWaiters[1].uaddr += 1;
	expect_einval("a misaligned address is EINVAL");
	reset_two();
	sWaiters[1].val = 0x100000007ULL;
	expect_einval("a value wider than 32 bits is EINVAL");

	reset_two();
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 1000000000);
	errno = 0;
	CHECK(futex_waitv(sWaiters, 2, 1, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EINVAL, "a nonzero flags argument is EINVAL");
	printf("einval\n");
}

static void
part_efault(void)
{
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 1000000000);
	errno = 0;
	CHECK(futex_waitv((struct waitv*)(uintptr_t)8, 1, 0, &timeout,
		CLOCK_MONOTONIC) == -1 && errno == EFAULT,
		"an unreadable array is EFAULT");

	reset_two();
	sWaiters[1].uaddr = 4096;
	errno = 0;
	CHECK(futex_waitv(sWaiters, 2, 0, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EFAULT, "an unmapped futex is EFAULT");

	reset_two();
	// beyond 4 GiB for i386 callers, in the kernel half for x86-64 ones
	sWaiters[1].uaddr = sizeof(void*) == 4
		? 0x100000000ULL + (uintptr_t)&sWords[1] : 0xffff800000001000ULL;
	errno = 0;
	CHECK(futex_waitv(sWaiters, 2, 0, &timeout, CLOCK_MONOTONIC) == -1
		&& errno == EFAULT, "an address beyond the user range is EFAULT");

	reset_two();
	errno = 0;
	CHECK(futex_waitv(sWaiters, 2, 0,
		(struct ktimespec*)(uintptr_t)8, CLOCK_MONOTONIC) == -1
		&& errno == EFAULT, "an unreadable timeout is EFAULT");
	printf("efault\n");
}

static void
part_shared(void)
{
	uint32_t* word = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(word != MAP_FAILED, "mmap");
	word[0] = 1;
	word[1] = 2;
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		struct waitv waiters[2];
		entry(&waiters[0], &word[0], 1, FUTEX2_SIZE_U32);
		entry(&waiters[1], &word[1], 2, FUTEX2_SIZE_U32);
		struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 10000000000LL);
		long result = futex_waitv(waiters, 2, 0, &timeout, CLOCK_MONOTONIC);
		_exit(result == 1 ? 0 : 10 + (result < 0 ? errno : 0));
	}
	long woken = 0;
	for (int i = 0; i < 5000 && woken == 0; i++) {
		woken = futex_wake(&word[1], 1, 0);
		if (woken == 0)
			usleep(1000);
	}
	int status;
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(woken == 1, "a shared FUTEX_WAKE reaches the child's waiter");
	CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"the child's futex_waitv() returns 1");
	munmap(word, 4096);
	printf("shared\n");
}

static volatile int sSignals;

static void
on_signal(int number)
{
	(void)number;
	sSignals++;
}

static void*
restart_waiter(void* arg)
{
	(void)arg;
	struct ktimespec timeout = deadline(CLOCK_MONOTONIC, 10000000000LL);
	sResult = futex_waitv(sWaiters, 2, 0, &timeout, CLOCK_MONOTONIC);
	sErrno = errno;
	return NULL;
}

// one wait, interrupted by a signal with or without SA_RESTART
static void
restart_round(int restart)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = on_signal;
	action.sa_flags = restart ? SA_RESTART : 0;
	sigemptyset(&action.sa_mask);
	CHECK(sigaction(SIGUSR1, &action, NULL) == 0, "sigaction");

	for (int i = 0; i < 2; i++) {
		sWords[i] = 30 + i;
		entry(&sWaiters[i], &sWords[i], 30 + i,
			FUTEX2_SIZE_U32 | FUTEX2_PRIVATE);
	}
	sResult = -2;
	sSignals = 0;
	pthread_t thread;
	CHECK(pthread_create(&thread, NULL, restart_waiter, NULL) == 0,
		"pthread_create");
	usleep(200000);
	CHECK(pthread_kill(thread, SIGUSR1) == 0, "pthread_kill");
	for (int i = 0; i < 2000 && sSignals == 0; i++)
		usleep(1000);
	CHECK(sSignals == 1, "the handler ran");
	usleep(100000);
	if (restart) {
		long woken = 0;
		for (int i = 0; i < 5000 && woken == 0; i++) {
			woken = futex_wake(&sWords[1], 1, 1);
			if (woken == 0)
				usleep(1000);
		}
		CHECK(woken == 1, "restart: the restarted wait is queued");
	}
	pthread_join(thread, NULL);
	errno = sErrno;
	if (restart)
		CHECK(sResult == 1, "restart: SA_RESTART restarts futex_waitv()");
	else {
		CHECK(sResult == -1 && sErrno == EINTR,
			"restart: without SA_RESTART it is EINTR");
	}
}

static void
part_restart(void)
{
	restart_round(1);
	restart_round(0);
	printf("restart\n");
}

int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	alarm(60);
	part_wake();
	part_eagain();
	part_timeout();
	part_max();
	part_einval();
	part_efault();
	part_shared();
	part_restart();
	printf("ok\n");
	return 0;
}
