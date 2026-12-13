/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin test (batch 18, R16 PR 1): robust futexes, built for x86-64 and
 * (as i386.libc-robust) for i386, where glibc registers its 12-byte i386
 * robust list head with set_robust_list() (i386 call 311). One line per
 * part, then "ok"; a part that fails prints "FAIL: ..." and exits 1. An
 * alarm ends a run that hangs on a lock nobody recovers.
 *
 *  thread          a thread dies holding a robust mutex: the next locker
 *                  gets EOWNERDEAD, pthread_mutex_consistent() makes it
 *                  usable again
 *  notrecoverable  unlocked without pthread_mutex_consistent(): the next
 *                  lock is ENOTRECOVERABLE
 *  fork_shared     a process-shared robust mutex in MAP_SHARED memory, its
 *                  owner a child that exits holding it: EOWNERDEAD in the
 *                  parent
 *  waiter          the parent already waits in pthread_mutex_lock() when
 *                  the owning child dies: it is woken with EOWNERDEAD
 *  sigkill         R16 PR 3: the owning child is killed by SIGKILL while
 *                  its main thread holds one process-shared robust mutex and
 *                  a second thread another: both are EOWNERDEAD in the
 *                  parent (the kernel's thread-exit hook, not exit_group())
 *  exec            #144 review (L3): the owning child execs (itself, which
 *                  sleeps and exits) while it holds a process-shared robust
 *                  mutex: exec releases the old image's robust list, as
 *                  Linux's exec_mm_release() does, so the parent gets
 *                  EOWNERDEAD at once and not after the alarm
 *  raw             set_robust_list() by hand: one entry whose futex word
 *                  holds the thread's TID and FUTEX_WAITERS; at the
 *                  thread's exit the kernel writes FUTEX_OWNER_DIED and
 *                  keeps FUTEX_WAITERS
 *  pending         an entry only in list_op_pending (being locked when the
 *                  thread died) is released too
 *  get             get_robust_list(0) gives back the head and its size;
 *                  set_robust_list() with a wrong size is EINVAL
 */
#define _GNU_SOURCE
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define CHECK(cond, what) do { \
	if (!(cond)) { \
		printf("FAIL: %s (line %d, errno %d)\n", what, __LINE__, errno); \
		fflush(stdout); \
		exit(1); \
	} \
} while (0)

static pthread_mutex_t sMutex;

static void*
die_holding(void* arg)
{
	pthread_mutex_lock((pthread_mutex_t*)arg);
	return NULL;
}

static int sReportFd = -1;

// sigkill: locks the mutex, reports it through the pipe, then waits to die
static void*
hold_and_report(void* arg)
{
	pthread_mutex_lock((pthread_mutex_t*)arg);
	char byte = 1;
	if (write(sReportFd, &byte, 1) != 1)
		_exit(1);
	for (;;)
		pause();
	return NULL;
}

static void
make_robust(pthread_mutex_t* mutex, int shared)
{
	pthread_mutexattr_t attr;
	pthread_mutexattr_init(&attr);
	pthread_mutexattr_setrobust(&attr, PTHREAD_MUTEX_ROBUST);
	if (shared)
		pthread_mutexattr_setpshared(&attr, PTHREAD_PROCESS_SHARED);
	CHECK(pthread_mutex_init(mutex, &attr) == 0, "mutex init");
	pthread_mutexattr_destroy(&attr);
}

// the raw part's list: an entry is a robust_list whose futex word sits
// futex_offset bytes after it
struct entry {
	struct robust_list	list;
	uint32_t			word;
};

static struct robust_list_head sHead;
static struct entry sEntry, sPending;

static void*
raw_thread(void* arg)
{
	(void)arg;
	uint32_t tid = (uint32_t)syscall(SYS_gettid);
	sEntry.word = tid | FUTEX_WAITERS;
	sPending.word = tid;
	sEntry.list.next = &sHead.list;
	sHead.list.next = &sEntry.list;
	sHead.futex_offset = (long)offsetof(struct entry, word);
	sHead.list_op_pending = &sPending.list;
	// replaces glibc's own list for this thread (it holds no robust lock)
	if (syscall(SYS_set_robust_list, &sHead, sizeof(sHead)) != 0)
		return (void*)(long)errno;
	return NULL;
}

int
main(int argc, char** argv)
{
	// exec: the new image of the child; the mutex it held must already be
	// released while it runs
	if (argc > 1 && strcmp(argv[1], "exec-child") == 0) {
		usleep(3 * 1000 * 1000);
		return 0;
	}

	alarm(30);
	// unbuffered: the parts done so far are seen when the alarm ends a hang
	setvbuf(stdout, NULL, _IONBF, 0);

	// thread
	make_robust(&sMutex, 0);
	pthread_t owner;
	CHECK(pthread_create(&owner, NULL, die_holding, &sMutex) == 0, "create");
	pthread_join(owner, NULL);
	CHECK(pthread_mutex_lock(&sMutex) == EOWNERDEAD, "thread: EOWNERDEAD");
	CHECK(pthread_mutex_consistent(&sMutex) == 0, "thread: consistent");
	CHECK(pthread_mutex_unlock(&sMutex) == 0, "thread: unlock");
	CHECK(pthread_mutex_lock(&sMutex) == 0, "thread: lock again");
	pthread_mutex_unlock(&sMutex);
	printf("thread\n");

	// notrecoverable
	CHECK(pthread_create(&owner, NULL, die_holding, &sMutex) == 0, "create");
	pthread_join(owner, NULL);
	CHECK(pthread_mutex_lock(&sMutex) == EOWNERDEAD,
		"notrecoverable: EOWNERDEAD");
	pthread_mutex_unlock(&sMutex);
	CHECK(pthread_mutex_lock(&sMutex) == ENOTRECOVERABLE,
		"notrecoverable: ENOTRECOVERABLE");
	printf("notrecoverable\n");

	// fork_shared
	pthread_mutex_t* shared = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	CHECK(shared != MAP_FAILED, "mmap");
	make_robust(shared, 1);
	pid_t child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		pthread_mutex_lock(shared);
		_exit(0);
	}
	int status;
	CHECK(waitpid(child, &status, 0) == child, "waitpid");
	CHECK(pthread_mutex_lock(shared) == EOWNERDEAD, "fork_shared: EOWNERDEAD");
	pthread_mutex_consistent(shared);
	pthread_mutex_unlock(shared);
	printf("fork_shared\n");

	// waiter
	int pipeFds[2];
	CHECK(pipe(pipeFds) == 0, "pipe");
	sReportFd = pipeFds[1];
	child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		pthread_mutex_lock(shared);
		char byte = 1;
		if (write(pipeFds[1], &byte, 1) != 1)
			_exit(1);
		usleep(300 * 1000);
		_exit(0);
	}
	char byte;
	CHECK(read(pipeFds[0], &byte, 1) == 1, "waiter: child locked");
	CHECK(pthread_mutex_lock(shared) == EOWNERDEAD, "waiter: EOWNERDEAD");
	pthread_mutex_consistent(shared);
	pthread_mutex_unlock(shared);
	waitpid(child, &status, 0);
	printf("waiter\n");

	// sigkill
	pthread_mutex_t* second = shared + 1;
	make_robust(second, 1);
	child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		pthread_mutex_lock(shared);
		pthread_t holder;
		if (pthread_create(&holder, NULL, hold_and_report, second) != 0)
			_exit(1);
		pause();
		_exit(0);
	}
	CHECK(read(pipeFds[0], &byte, 1) == 1, "sigkill: child locked");
	CHECK(kill(child, SIGKILL) == 0, "sigkill: kill");
	CHECK(waitpid(child, &status, 0) == child && WIFSIGNALED(status),
		"sigkill: killed");
	CHECK(pthread_mutex_lock(shared) == EOWNERDEAD,
		"sigkill: main thread's mutex EOWNERDEAD");
	pthread_mutex_consistent(shared);
	pthread_mutex_unlock(shared);
	CHECK(pthread_mutex_lock(second) == EOWNERDEAD,
		"sigkill: other thread's mutex EOWNERDEAD");
	pthread_mutex_consistent(second);
	pthread_mutex_unlock(second);
	printf("sigkill\n");

	// exec
	child = fork();
	CHECK(child >= 0, "fork");
	if (child == 0) {
		pthread_mutex_lock(shared);
		char lockedByte = 1;
		if (write(pipeFds[1], &lockedByte, 1) != 1)
			_exit(1);
		execl("/proc/self/exe", argv[0], "exec-child", (char*)NULL);
		_exit(2);
	}
	CHECK(read(pipeFds[0], &byte, 1) == 1, "exec: child locked");
	alarm(2);
		// the exec'd child lives 3 s: only the exec releases the mutex
	CHECK(pthread_mutex_lock(shared) == EOWNERDEAD, "exec: EOWNERDEAD");
	alarm(30);
	pthread_mutex_consistent(shared);
	pthread_mutex_unlock(shared);
	CHECK(waitpid(child, &status, 0) == child && WIFEXITED(status)
		&& WEXITSTATUS(status) == 0, "exec: child exit");
	printf("exec\n");

	// raw and pending
	pthread_t rawThread;
	void* result;
	CHECK(pthread_create(&rawThread, NULL, raw_thread, NULL) == 0, "create");
	pthread_join(rawThread, &result);
	errno = (int)(long)result;
	CHECK(result == NULL, "raw: set_robust_list");
	CHECK(sEntry.word == (FUTEX_OWNER_DIED | FUTEX_WAITERS), "raw: word");
	printf("raw\n");
	CHECK(sPending.word == FUTEX_OWNER_DIED, "pending: word");
	printf("pending\n");

	// get
	struct robust_list_head* head = NULL;
	size_t length = 0;
	CHECK(syscall(SYS_get_robust_list, 0, &head, &length) == 0,
		"get: get_robust_list");
	CHECK(head != NULL && length == sizeof(struct robust_list_head),
		"get: head and length");
	CHECK(syscall(SYS_set_robust_list, head, sizeof(*head) + 1) == -1
		&& errno == EINVAL, "get: wrong size EINVAL");
	printf("get\n");

	printf("ok\n");
	return 0;
}
