/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	In-guest conformance test for robust pthread mutexes (batch 18, R16 PR 3;
	roadmap F-27): pthread_mutexattr_setrobust()/getrobust(),
	PTHREAD_MUTEX_ROBUST, EOWNERDEAD, pthread_mutex_consistent() and
	ENOTRECOVERABLE, as POSIX.1-2008 specifies them. The owner may die by
	returning from its thread, by kill_thread(), with its team (exit() or
	SIGKILL) while it holds a process-shared mutex in MAP_SHARED memory, and
	while another thread already waits. Mutexes without the attribute keep
	Haiku's behaviour. Output format: see 3rdparty/ce/README.md.

	The calls are looked up at run time (weak symbols), so that the test
	also builds and runs on a libroot without them, and fails there.
*/


#include <OS.h>

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>


#define SUITE "robust_mutex"

#ifndef PTHREAD_MUTEX_ROBUST
#	define PTHREAD_MUTEX_STALLED	0
#	define PTHREAD_MUTEX_ROBUST		1
#endif

extern "C" {
int pthread_mutexattr_setrobust(pthread_mutexattr_t* attr, int robust)
	__attribute__((weak));
int pthread_mutexattr_getrobust(const pthread_mutexattr_t* attr,
	int* robust) __attribute__((weak));
int pthread_mutex_consistent(pthread_mutex_t* mutex) __attribute__((weak));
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


static int
init_mutex(pthread_mutex_t* mutex, bool robust, bool shared, int type)
{
	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_settype(&attr, type);
	if (robust)
		pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
	if (shared)
		pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
	int result = pthread_mutex_init(mutex, &attr);
	pthread_mutexattr_destroy(&attr);
	return result;
}


static void*
lock_and_return(void* data)
{
	pthread_mutex_lock((pthread_mutex_t*)data);
	return NULL;
}


static void*
lock_and_sleep(void* data)
{
	pthread_mutex_lock((pthread_mutex_t*)data);
	snooze(60000000);
	return NULL;
}


static void
test_attributes()
{
	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	int robust = -1;
	int first = pthread_mutexattr_getrobust(&attr, &robust);
	bool defaultStalled = first == 0 && robust == PTHREAD_MUTEX_STALLED;
	int set = pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
	pthread_mutexattr_getrobust(&attr, &robust);
	int invalid = pthread_mutexattr_setrobust(&attr, 7);
	pthread_mutexattr_destroy(&attr);
	report("attributes", defaultStalled && set == 0
			&& robust == PTHREAD_MUTEX_ROBUST && invalid == EINVAL,
		"default stalled %d, set %d, got %d, invalid value %d",
		defaultStalled, set, robust, invalid);
}


static void
test_thread_death()
{
	pthread_mutex_t mutex;
	init_mutex(&mutex, true, false, PTHREAD_MUTEX_DEFAULT);
	pthread_t thread;
	pthread_create(&thread, NULL, lock_and_return, &mutex);
	pthread_join(thread, NULL);

	int busy = pthread_mutex_trylock(&mutex);
	int consistent = busy == EOWNERDEAD ? pthread_mutex_consistent(&mutex)
		: -1;
	int unlock = pthread_mutex_unlock(&mutex);
	int again = pthread_mutex_lock(&mutex);
	pthread_mutex_unlock(&mutex);
	report("thread_death", busy == EOWNERDEAD && consistent == 0
			&& unlock == 0 && again == 0,
		"trylock %d (want EOWNERDEAD), consistent %d, unlock %d, lock %d",
		busy, consistent, unlock, again);

	// not made consistent: unusable from then on
	pthread_create(&thread, NULL, lock_and_return, &mutex);
	pthread_join(thread, NULL);
	int dead = pthread_mutex_lock(&mutex);
	unlock = pthread_mutex_unlock(&mutex);
	int lock = pthread_mutex_lock(&mutex);
	int trylock = pthread_mutex_trylock(&mutex);
	report("notrecoverable", dead == EOWNERDEAD && unlock == 0
			&& lock == ENOTRECOVERABLE && trylock == ENOTRECOVERABLE,
		"lock %d, unlock %d, then lock %d and trylock %d (want "
		"ENOTRECOVERABLE)", dead, unlock, lock, trylock);

	pthread_mutex_t other;
	init_mutex(&other, true, false, PTHREAD_MUTEX_DEFAULT);
	int notDead = pthread_mutex_consistent(&other);
	pthread_mutex_lock(&other);
	int held = pthread_mutex_consistent(&other);
	pthread_mutex_unlock(&other);
	report("consistent_einval", notDead == EINVAL && held == EINVAL,
		"unlocked %d, locked by its live owner %d (want EINVAL)", notDead,
		held);
}


static void
test_kill_thread()
{
	pthread_mutex_t mutex;
	init_mutex(&mutex, true, false, PTHREAD_MUTEX_DEFAULT);
	pthread_t thread;
	pthread_create(&thread, NULL, lock_and_sleep, &mutex);
	thread_id id = get_pthread_thread_id(thread);
	// wait until the thread holds it
	for (int i = 0; i < 500; i++) {
		int result = pthread_mutex_trylock(&mutex);
		if (result == EBUSY)
			break;
		if (result == 0)
			pthread_mutex_unlock(&mutex);
		snooze(10000);
	}
	kill_thread(id);
	status_t status;
	wait_for_thread(id, &status);
	int result = pthread_mutex_lock(&mutex);
	if (result == EOWNERDEAD)
		pthread_mutex_consistent(&mutex);
	pthread_mutex_unlock(&mutex);
	report("kill_thread", result == EOWNERDEAD,
		"lock after kill_thread() %d (want EOWNERDEAD)", result);
}


static void*
wait_for_lock(void* data)
{
	return (void*)(intptr_t)pthread_mutex_lock((pthread_mutex_t*)data);
}


static void
test_waiter()
{
	pthread_mutex_t mutex;
	init_mutex(&mutex, true, false, PTHREAD_MUTEX_DEFAULT);
	pthread_t owner;
	pthread_create(&owner, NULL, lock_and_sleep, &mutex);
	snooze(100000);
	pthread_t waiter;
	pthread_create(&waiter, NULL, wait_for_lock, &mutex);
	snooze(100000);
	kill_thread(get_pthread_thread_id(owner));
	void* result = NULL;
	pthread_join(waiter, &result);
	report("waiter", (intptr_t)result == EOWNERDEAD,
		"the blocked locker got %d (want EOWNERDEAD)", (int)(intptr_t)result);
}


static void
test_team_death(const char* name, bool sigkill)
{
	pthread_mutex_t* mutex = (pthread_mutex_t*)mmap(NULL, B_PAGE_SIZE,
		PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (mutex == MAP_FAILED) {
		report(name, false, "mmap: %s", strerror(errno));
		return;
	}
	init_mutex(mutex, true, true, PTHREAD_MUTEX_DEFAULT);

	int fds[2];
	pipe(fds);
	pid_t child = fork();
	if (child == 0) {
		pthread_mutex_lock(mutex);
		write(fds[1], "x", 1);
		if (sigkill)
			snooze(60000000);
		_exit(0);
	}
	char byte;
	read(fds[0], &byte, 1);
	if (sigkill)
		kill(child, SIGKILL);
	int status;
	waitpid(child, &status, 0);
	close(fds[0]);
	close(fds[1]);

	struct timespec timeout;
	clock_gettime(CLOCK_REALTIME, &timeout);
	timeout.tv_sec += 10;
	int result = pthread_mutex_timedlock(mutex, &timeout);
	if (result == EOWNERDEAD)
		pthread_mutex_consistent(mutex);
	pthread_mutex_unlock(mutex);
	report(name, result == EOWNERDEAD,
		"lock after the owner team's %s: %d (want EOWNERDEAD)",
		sigkill ? "SIGKILL" : "exit()", result);
	munmap(mutex, B_PAGE_SIZE);
}


static void
test_shared_waiter()
{
	pthread_mutex_t* mutex = (pthread_mutex_t*)mmap(NULL, B_PAGE_SIZE,
		PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	init_mutex(mutex, true, true, PTHREAD_MUTEX_DEFAULT);
	int fds[2];
	pipe(fds);
	pid_t child = fork();
	if (child == 0) {
		pthread_mutex_lock(mutex);
		write(fds[1], "x", 1);
		snooze(300000);
		_exit(0);
	}
	char byte;
	read(fds[0], &byte, 1);
	// blocks until the child dies
	int result = pthread_mutex_lock(mutex);
	int status;
	waitpid(child, &status, 0);
	if (result == EOWNERDEAD)
		pthread_mutex_consistent(mutex);
	pthread_mutex_unlock(mutex);
	report("shared_waiter", result == EOWNERDEAD,
		"blocked across the owner team's death: %d (want EOWNERDEAD)",
		result);
	close(fds[0]);
	close(fds[1]);
	munmap(mutex, B_PAGE_SIZE);
}


static void
test_types()
{
	pthread_mutex_t mutex;
	init_mutex(&mutex, true, false, PTHREAD_MUTEX_RECURSIVE);
	int first = pthread_mutex_lock(&mutex);
	int second = pthread_mutex_lock(&mutex);
	int unlock1 = pthread_mutex_unlock(&mutex);
	int unlock2 = pthread_mutex_unlock(&mutex);
	int unlock3 = pthread_mutex_unlock(&mutex);
	report("recursive", first == 0 && second == 0 && unlock1 == 0
			&& unlock2 == 0 && unlock3 == EPERM,
		"lock %d %d, unlock %d %d, extra unlock %d (want EPERM)", first,
		second, unlock1, unlock2, unlock3);

	init_mutex(&mutex, true, false, PTHREAD_MUTEX_ERRORCHECK);
	pthread_mutex_lock(&mutex);
	int deadlock = pthread_mutex_lock(&mutex);
	int busy = pthread_mutex_trylock(&mutex);
	pthread_mutex_unlock(&mutex);
	report("errorcheck", deadlock == EDEADLK && busy == EBUSY,
		"relock %d (want EDEADLK), trylock %d (want EBUSY)", deadlock, busy);

	// timed lock on a mutex another thread holds
	init_mutex(&mutex, true, false, PTHREAD_MUTEX_DEFAULT);
	pthread_t owner;
	pthread_create(&owner, NULL, lock_and_sleep, &mutex);
	snooze(100000);
	struct timespec timeout;
	clock_gettime(CLOCK_REALTIME, &timeout);
	timeout.tv_nsec += 50000000;
	if (timeout.tv_nsec >= 1000000000) {
		timeout.tv_sec++;
		timeout.tv_nsec -= 1000000000;
	}
	int timed = pthread_mutex_timedlock(&mutex, &timeout);
	int unlockOther = pthread_mutex_unlock(&mutex);
	kill_thread(get_pthread_thread_id(owner));
	status_t status;
	wait_for_thread(get_pthread_thread_id(owner), &status);
	report("timedlock", timed == ETIMEDOUT && unlockOther == EPERM,
		"timedlock %d (want ETIMEDOUT), unlock by a non-owner %d (want "
		"EPERM)", timed, unlockOther);
}


static pthread_mutex_t sCondMutex;
static pthread_cond_t sCondition = PTHREAD_COND_INITIALIZER;
static int sCondState = 0;


static void*
cond_signaller(void*)
{
	pthread_mutex_lock(&sCondMutex);
	sCondState = 1;
	pthread_cond_signal(&sCondition);
	pthread_mutex_unlock(&sCondMutex);
	return NULL;
}


static void
test_condition()
{
	init_mutex(&sCondMutex, true, false, PTHREAD_MUTEX_DEFAULT);
	pthread_mutex_lock(&sCondMutex);
	pthread_t thread;
	pthread_create(&thread, NULL, cond_signaller, NULL);
	int result = 0;
	struct timespec timeout;
	clock_gettime(CLOCK_REALTIME, &timeout);
	timeout.tv_sec += 10;
	while (sCondState == 0 && result == 0)
		result = pthread_cond_timedwait(&sCondition, &sCondMutex, &timeout);
	int unlock = pthread_mutex_unlock(&sCondMutex);
	pthread_join(thread, NULL);
	report("condition", result == 0 && sCondState == 1 && unlock == 0,
		"cond_timedwait %d, state %d, unlock %d", result, sCondState,
		unlock);
}


static void
test_non_robust()
{
	// unchanged: the dead owner's mutex stays locked
	pthread_mutex_t mutex;
	init_mutex(&mutex, false, false, PTHREAD_MUTEX_DEFAULT);
	pthread_t thread;
	pthread_create(&thread, NULL, lock_and_return, &mutex);
	pthread_join(thread, NULL);
	int busy = pthread_mutex_trylock(&mutex);
	report("non_robust", busy == EBUSY,
		"a stalled mutex after its owner's death: trylock %d (want EBUSY)",
		busy);
}


static void
test_many()
{
	// more robust mutexes than one thread usually holds, released in
	// another order than they were taken
	const int kCount = 40;
	pthread_mutex_t mutexes[kCount];
	int failures = 0;
	for (int i = 0; i < kCount; i++) {
		init_mutex(&mutexes[i], true, false, PTHREAD_MUTEX_DEFAULT);
		if (pthread_mutex_lock(&mutexes[i]) != 0)
			failures++;
	}
	for (int i = 0; i < kCount; i += 2) {
		if (pthread_mutex_unlock(&mutexes[i]) != 0)
			failures++;
	}
	for (int i = 1; i < kCount; i += 2) {
		if (pthread_mutex_unlock(&mutexes[i]) != 0)
			failures++;
	}
	report("many", failures == 0, "%d of %d lock/unlock calls failed",
		failures, kCount * 2);
}


int
main()
{
	printf("CE-SUITE " SUITE " START\n");
	fflush(stdout);

	bool present = pthread_mutexattr_setrobust != NULL
		&& pthread_mutexattr_getrobust != NULL
		&& pthread_mutex_consistent != NULL;
	report("api", present, "%s", present ? "" : "not in libroot");
	if (!present) {
		printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
		return 1;
	}

	test_attributes();
	test_thread_death();
	test_kill_thread();
	test_waiter();
	test_team_death("team_exit", false);
	test_team_death("team_sigkill", true);
	test_shared_waiter();
	test_types();
	test_condition();
	test_non_robust();
	test_many();

	printf("CE-SUITE " SUITE " DONE failures=%d\n", sFailures);
	return sFailures == 0 ? 0 : 1;
}
