/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest conformance test for the native futex() (batch 18, R16 PR 3;
	roadmap F-27, decision A-8). Renga's futex() has Linux's shape and
	semantics for FUTEX_WAIT, FUTEX_WAKE, FUTEX_REQUEUE, FUTEX_CMP_REQUEUE,
	FUTEX_WAIT_BITSET and FUTEX_WAKE_BITSET, each also with
	FUTEX_PRIVATE_FLAG, and shares its futexes with Renguin's Linux programs:
	a native and a Linux process wait for and wake each other on one futex in
	a shared file mapping. Output format: see 3rdparty/ce/README.md.

	futex() is looked up at run time (a weak symbol), so that the test also
	builds and runs on a libroot without it, and fails there.
*/


#if __has_include(<sys/futex.h>)
#	include <sys/futex.h>
#endif

#include <OS.h>

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


#define SUITE "futex"

#ifndef FUTEX_WAIT
#	define FUTEX_WAIT			0
#	define FUTEX_WAKE			1
#	define FUTEX_REQUEUE		3
#	define FUTEX_CMP_REQUEUE	4
#	define FUTEX_WAIT_BITSET	9
#	define FUTEX_WAKE_BITSET	10
#	define FUTEX_PRIVATE_FLAG	128
#	define FUTEX_CLOCK_REALTIME	256
#endif

extern "C" int futex(uint32_t* address, int op, uint32_t value,
	const struct timespec* timeout, uint32_t* address2, uint32_t value3)
	__attribute__((weak));

// the Linux side of "linux_shared" (renguin tests, linux/libc-futex-native.c)
static const char* kLinuxHelper
	= "/boot/system/non-packaged/data/renguin-tests/libc-futex-native";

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


//! futex() as Linux's syscall() returns it: the result, or -1 with errno
static long
call(uint32_t* address, int op, uint32_t value,
	const struct timespec* timeout = NULL, uint32_t* address2 = NULL,
	uint32_t value3 = 0)
{
	errno = 0;
	return futex(address, op, value, timeout, address2, value3);
}


//! FUTEX_WAKE until a waiter was found (it may not be queued yet)
static long
wake_when_queued(uint32_t* address, int op, int count = 1)
{
	long woken = 0;
	for (int i = 0; i < 5000 && woken == 0; i++) {
		woken = call(address, op, count);
		if (woken == 0)
			usleep(1000);
	}
	return woken;
}


static struct timespec
relative(long milliseconds)
{
	struct timespec spec = { milliseconds / 1000,
		(milliseconds % 1000) * 1000000 };
	return spec;
}


static struct timespec
absolute(clockid_t clock, long milliseconds)
{
	struct timespec spec;
	clock_gettime(clock, &spec);
	spec.tv_nsec += (milliseconds % 1000) * 1000000;
	spec.tv_sec += milliseconds / 1000 + spec.tv_nsec / 1000000000;
	spec.tv_nsec %= 1000000000;
	return spec;
}


static bigtime_t
since(bigtime_t start)
{
	return system_time() - start;
}


struct wait_args {
	uint32_t*	word;
	uint32_t	value;
	int			op;
	uint32_t	bitset;
	long		result;
	int			error;
};


static void*
waiter(void* data)
{
	wait_args* args = (wait_args*)data;
	struct timespec timeout = relative(10000);
	if (args->op == FUTEX_WAIT_BITSET) {
		timeout = absolute(CLOCK_MONOTONIC, 10000);
		args->result = call(args->word, args->op | FUTEX_PRIVATE_FLAG,
			args->value, &timeout, NULL, args->bitset);
	} else {
		args->result = call(args->word, args->op | FUTEX_PRIVATE_FLAG,
			args->value, &timeout);
	}
	args->error = errno;
	return NULL;
}


static void
test_wait_wake()
{
	static uint32_t word = 1;
	wait_args args = { &word, 1, FUTEX_WAIT, 0, -2, 0 };
	pthread_t thread;
	pthread_create(&thread, NULL, waiter, &args);
	long woken = wake_when_queued(&word, FUTEX_WAKE | FUTEX_PRIVATE_FLAG);
	pthread_join(thread, NULL);
	report("wait_wake", woken == 1 && args.result == 0,
		"woken %ld, wait %ld (errno %d)", woken, args.result, args.error);

	word = 2;
	long result = call(&word, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 3);
	report("eagain", result == -1 && errno == EAGAIN,
		"a value mismatch: %ld, errno %d (want EAGAIN)", result, errno);

	result = call(&word, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1);
	report("wake_none", result == 0, "no waiter: %ld", result);
}


static void
test_timeout()
{
	static uint32_t word = 0;
	struct timespec timeout = relative(50);
	bigtime_t start = system_time();
	long result = call(&word, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, &timeout);
	bigtime_t took = since(start);
	report("timeout_relative", result == -1 && errno == ETIMEDOUT
			&& took >= 45000,
		"%ld, errno %d after %lld us", result, errno, (long long)took);

	timeout = absolute(CLOCK_MONOTONIC, 50);
	start = system_time();
	result = call(&word, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG, 0, &timeout,
		NULL, 0xffffffff);
	took = since(start);
	report("timeout_monotonic", result == -1 && errno == ETIMEDOUT
			&& took >= 45000,
		"%ld, errno %d after %lld us", result, errno, (long long)took);

	timeout = absolute(CLOCK_REALTIME, 50);
	start = system_time();
	result = call(&word, FUTEX_WAIT_BITSET | FUTEX_PRIVATE_FLAG
		| FUTEX_CLOCK_REALTIME, 0, &timeout, NULL, 0xffffffff);
	took = since(start);
	report("timeout_realtime", result == -1 && errno == ETIMEDOUT
			&& took >= 45000,
		"%ld, errno %d after %lld us", result, errno, (long long)took);

	timeout.tv_nsec = 1000000000;
	result = call(&word, FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 0, &timeout);
	report("timeout_invalid", result == -1 && errno == EINVAL,
		"tv_nsec 1e9: %ld, errno %d (want EINVAL)", result, errno);
}


static void
test_bitset()
{
	static uint32_t word = 5;
	wait_args args = { &word, 5, FUTEX_WAIT_BITSET, 0x1, -2, 0 };
	pthread_t thread;
	pthread_create(&thread, NULL, waiter, &args);
	usleep(100000);
	long other = call(&word, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG, 1, NULL,
		NULL, 0x2);
	long woken = 0;
	for (int i = 0; i < 5000 && woken == 0; i++) {
		woken = call(&word, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG, 1, NULL,
			NULL, 0x1);
		if (woken == 0)
			usleep(1000);
	}
	pthread_join(thread, NULL);
	report("bitset", other == 0 && woken == 1 && args.result == 0,
		"other bits woke %ld, matching bits %ld, wait %ld", other, woken,
		args.result);

	long result = call(&word, FUTEX_WAKE_BITSET | FUTEX_PRIVATE_FLAG, 1, NULL,
		NULL, 0);
	report("bitset_zero", result == -1 && errno == EINVAL,
		"bitset 0: %ld, errno %d (want EINVAL)", result, errno);
}


static void
test_requeue()
{
	static uint32_t first = 7;
	static uint32_t second = 0;
	wait_args args[2] = {
		{ &first, 7, FUTEX_WAIT, 0, -2, 0 },
		{ &first, 7, FUTEX_WAIT, 0, -2, 0 }
	};
	pthread_t threads[2];
	for (int i = 0; i < 2; i++)
		pthread_create(&threads[i], NULL, waiter, &args[i]);
	usleep(200000);

	long mismatch = call(&first, FUTEX_CMP_REQUEUE | FUTEX_PRIVATE_FLAG, 1,
		(const struct timespec*)(uintptr_t)1, &second, 8);
	int mismatchErrno = errno;

	// wake one, move the other to the second futex (the count of moved
	// waiters travels in the timeout argument, as in Linux)
	long result = call(&first, FUTEX_CMP_REQUEUE | FUTEX_PRIVATE_FLAG, 1,
		(const struct timespec*)(uintptr_t)1, &second, 7);
	long onFirst = call(&first, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 10);
	long onSecond = call(&second, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 10);
	for (int i = 0; i < 2; i++)
		pthread_join(threads[i], NULL);
	report("cmp_requeue", mismatch == -1 && mismatchErrno == EAGAIN
			&& result == 2 && onFirst == 0 && onSecond == 1
			&& args[0].result == 0 && args[1].result == 0,
		"mismatch %ld (errno %d), requeue %ld, then %ld on the first and %ld "
		"on the second", mismatch, mismatchErrno, result, onFirst, onSecond);

	for (int i = 0; i < 2; i++) {
		args[i].result = -2;
		pthread_create(&threads[i], NULL, waiter, &args[i]);
	}
	usleep(200000);
	result = call(&first, FUTEX_REQUEUE | FUTEX_PRIVATE_FLAG, 0,
		(const struct timespec*)(uintptr_t)2, &second);
	onSecond = call(&second, FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 10);
	for (int i = 0; i < 2; i++)
		pthread_join(threads[i], NULL);
	// nothing woken, both moved
	report("requeue", result == 2 && onSecond == 2,
		"requeue %ld, then %ld on the second", result, onSecond);
}


static void
test_errors()
{
	static uint32_t words[2] = { 0, 0 };
	long result = call((uint32_t*)((char*)words + 1), FUTEX_WAKE, 1);
	report("misaligned", result == -1 && errno == EINVAL,
		"%ld, errno %d (want EINVAL)", result, errno);

	struct timespec timeout = relative(10);
	result = call((uint32_t*)(uintptr_t)4096, FUTEX_WAIT, 0, &timeout);
	report("efault", result == -1 && errno == EFAULT,
		"unmapped: %ld, errno %d (want EFAULT)", result, errno);

	result = call(words, 5 /* FUTEX_WAKE_OP */, 1);
	int wakeOpErrno = errno;
	long unknown = call(words, 99, 1);
	report("unsupported", result == -1 && wakeOpErrno == ENOSYS
			&& unknown == -1 && errno == ENOSYS,
		"FUTEX_WAKE_OP %ld (errno %d), op 99 %ld (errno %d), want ENOSYS",
		result, wakeOpErrno, unknown, errno);
}


static void
test_fork()
{
	uint32_t* word = (uint32_t*)mmap(NULL, B_PAGE_SIZE,
		PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (word == MAP_FAILED) {
		report("shared_fork", false, "mmap: %s", strerror(errno));
		return;
	}
	word[0] = 1;
	word[1] = 1;

	// a shared futex reaches the other process
	pid_t child = fork();
	if (child == 0) {
		struct timespec timeout = relative(10000);
		long result = futex(&word[0], FUTEX_WAIT, 1, &timeout, NULL, 0);
		_exit(result == 0 ? 0 : 10);
	}
	long woken = wake_when_queued(&word[0], FUTEX_WAKE);
	int status = 0;
	waitpid(child, &status, 0);
	report("shared_fork", woken == 1 && WIFEXITED(status)
			&& WEXITSTATUS(status) == 0,
		"woken %ld, child status %#x", woken, status);

	// a private one does not, even in shared memory
	child = fork();
	if (child == 0) {
		struct timespec timeout = relative(500);
		long result = futex(&word[1], FUTEX_WAIT | FUTEX_PRIVATE_FLAG, 1,
			&timeout, NULL, 0);
		_exit(result == -1 && errno == ETIMEDOUT ? 0 : 10);
	}
	usleep(100000);
	long privateWoken = 0;
	for (int i = 0; i < 20; i++) {
		privateWoken += call(&word[1], FUTEX_WAKE | FUTEX_PRIVATE_FLAG, 1);
		usleep(10000);
	}
	waitpid(child, &status, 0);
	report("private_fork", privateWoken == 0 && WIFEXITED(status)
			&& WEXITSTATUS(status) == 0,
		"the parent's private wakes found %ld; child status %#x",
		privateWoken, status);
	munmap(word, B_PAGE_SIZE);
}


static void*
blocked_waiter(void* data)
{
	// SIGCHLD from the child below must not end the wait
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGCHLD);
	pthread_sigmask(SIG_BLOCK, &set, NULL);

	wait_args* args = (wait_args*)data;
	struct timespec timeout = relative(5000);
	args->result = call(args->word, FUTEX_WAIT, args->value, &timeout);
	args->error = errno;
	return NULL;
}


/*!	#144 security review, M1: another team's clone_area() of an area it may
	not clone is refused, and leaves the area as it was. It used to mark the
	area B_SHARED_AREA before the check, which changed the futex key of every
	word in it, so a waiter already queued missed its wake-up (and the area
	was no longer copy-on-write at the next fork()).
*/
static void
test_refused_clone()
{
	uint32_t* word = NULL;
	area_id area = create_area("futex refused clone", (void**)&word,
		B_ANY_ADDRESS, B_PAGE_SIZE, B_NO_LOCK, B_READ_AREA | B_WRITE_AREA);
	if (area < 0) {
		report("refused_clone", false, "create_area: %s", strerror(area));
		return;
	}
	*word = 1;

	wait_args args = { word, 1, FUTEX_WAIT, 0, -2, 0 };
	pthread_t thread;
	pthread_create(&thread, NULL, blocked_waiter, &args);
	usleep(300000);
		// queued under the area's key before the clone is tried

	// The child stays until the wake is done: its SIGCHLD must not be what
	// ends the wait.
	int toParent[2];
	int toChild[2];
	if (pipe(toParent) != 0 || pipe(toChild) != 0) {
		report("refused_clone", false, "pipe: %s", strerror(errno));
		return;
	}
	pid_t child = fork();
	if (child == 0) {
		close(toChild[1]);
		void* address = NULL;
		area_id clone = clone_area("futex refused clone", &address,
			B_ANY_ADDRESS, B_READ_AREA, area);
		char refused = clone == B_NOT_ALLOWED ? 1 : 0;
		write(toParent[1], &refused, 1);
		char done;
		read(toChild[0], &done, 1);
		_exit(0);
	}
	close(toChild[0]);
	char refused = 0;
	if (read(toParent[0], &refused, 1) != 1)
		refused = 0;

	long woken = wake_when_queued(word, FUTEX_WAKE);
	pthread_join(thread, NULL);

	close(toChild[1]);
	int status = 0;
	waitpid(child, &status, 0);
	close(toParent[0]);
	close(toParent[1]);
	report("refused_clone", refused == 1 && woken == 1 && args.result == 0,
		"clone %s, woken %ld, wait %ld (errno %d)",
		refused == 1 ? "refused" : "not refused", woken, args.result,
		args.error);
	delete_area(area);
}


//! Runs the Linux helper in \a mode on \a path; returns its PID.
static pid_t
start_linux_helper(const char* mode, const char* path)
{
	pid_t child = fork();
	if (child == 0) {
		execl(kLinuxHelper, kLinuxHelper, mode, path, (char*)NULL);
		_exit(127);
	}
	return child;
}


static void
test_linux()
{
	if (access(kLinuxHelper, X_OK) != 0) {
		report("linux_shared", false, "no %s", kLinuxHelper);
		return;
	}
	const char* path = "/tmp/futex_test_shared";
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
	if (fd < 0 || ftruncate(fd, B_PAGE_SIZE) != 0) {
		report("linux_shared", false, "%s: %s", path, strerror(errno));
		return;
	}
	uint32_t* word = (uint32_t*)mmap(NULL, B_PAGE_SIZE,
		PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	close(fd);
	if (word == MAP_FAILED) {
		report("linux_shared", false, "mmap: %s", strerror(errno));
		return;
	}

	// the Linux program waits on word 0; the native one wakes it
	pid_t child = start_linux_helper("wait", path);
	long woken = 0;
	for (int i = 0; i < 10000 && woken == 0; i++) {
		woken = call(&word[0], FUTEX_WAKE, 1);
		if (woken == 0)
			usleep(1000);
	}
	int status = 0;
	waitpid(child, &status, 0);
	report("linux_waits", woken == 1 && WIFEXITED(status)
			&& WEXITSTATUS(status) == 0,
		"native wake found %ld; Linux helper status %#x", woken, status);

	// the native program waits on word 1; the Linux one wakes it
	child = start_linux_helper("wake", path);
	struct timespec timeout = relative(20000);
	long result = call(&word[1], FUTEX_WAIT, 0, &timeout);
	int error = errno;
	waitpid(child, &status, 0);
	report("linux_wakes", result == 0
			&& WIFEXITED(status) && WEXITSTATUS(status) == 0,
		"native wait %ld (errno %d); Linux helper status %#x", result, error,
		status);

	munmap(word, B_PAGE_SIZE);
	unlink(path);
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	bool present = futex != NULL;
	report("api", present, "%s", present ? "" : "futex() not in libroot");
	if (!present) {
		printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
		return 1;
	}

	test_wait_wake();
	test_timeout();
	test_bitset();
	test_requeue();
	test_errors();
	test_fork();
	test_refused_clone();
	test_linux();

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	return sFailures == 0 ? 0 : 1;
}
