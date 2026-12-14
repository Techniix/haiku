/*
 * Copyright 2026, Renga contributors (robust mutexes).
 * Copyright 2010, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Copyright 2003-2005, Axel Dörfler, axeld@pinc-software.de. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <pthread.h>
#include "pthread_private.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/futex.h>
#include <TLS.h>

#include <syscalls.h>
#include <tls.h>
#include <user_mutex_defs.h>
#include <time_private.h>


#define MUTEX_TYPE_BITS		0x0000000f
#define MUTEX_TYPE(mutex)	((mutex)->flags & MUTEX_TYPE_BITS)


// #pragma mark - robust mutexes


/*	Robust mutexes (Renga, batch 18, R16 PR 3; POSIX.1-2008).

	The lock protocol is musl's (src/thread/pthread_mutex_trylock.c,
	pthread_mutex_timedlock.c, pthread_mutex_unlock.c and
	pthread_mutex_consistent.c; Copyright 2005-2020 Rich Felker et al., MIT
	License; see docs/THIRD-PARTY-IMPORTS.md), which is also the Linux
	kernel's robust futex protocol: the lock word holds the owner's thread ID
	(masked to FUTEX_TID_MASK), FUTEX_WAITERS while a locker may sleep, and
	FUTEX_OWNER_DIED once its owner died holding it; 0x7fffffff marks a
	mutex unlocked without pthread_mutex_consistent(), which is not
	recoverable. The `unused` field counts the waiters (musl's _m_waiters).
	Mutexes without the robust attribute keep Haiku's protocol, unchanged.

	struct _pthread_mutex has no room for musl's list links, so each thread
	keeps the robust mutexes it holds in an array (robust_list), in a TLS
	slot, registered once with _kern_set_robust_list(): its first entry is
	the mutex being locked or unlocked (musl's list_op_pending), the others
	the held ones. The kernel walks it when the thread dies in any way, and
	at exec (src/system/kernel/locks/futex.cpp); libroot walks it itself
	when the thread exits normally, then frees it
	(__pthread_robust_thread_exit()). Robust mutexes always use shared
	futex operations, which is also how the kernel wakes their waiters.
*/


#define ROBUST_WAITERS			((int32)0x80000000)
#define ROBUST_OWNER_DIED		0x40000000
#define ROBUST_TID_MASK			0x3fffffff
#define ROBUST_NOT_RECOVERABLE	0x7fffffff

static const int32 kRobustListSize = 64;

struct robust_list {
	thread_id	owner;
		// the thread that registered it; another one (a fork()ed child's
		// copy) starts over
	int32*		pending;
	int32*		held[kRobustListSize];
		// the registered array: pending, then the held mutexes' lock words
};


static inline int32
robust_tid()
{
	return find_thread(NULL) & ROBUST_TID_MASK;
}


//! The calling thread's list, registered with the kernel.
static robust_list*
robust_list_for_thread(bool create)
{
	thread_id self = find_thread(NULL);
	robust_list* list = (robust_list*)tls_get(TLS_ROBUST_LIST_SLOT);
	if (list != NULL && list->owner == self)
		return list;
	if (!create)
		return NULL;

	// A lock word has 30 bits for its owner's ID (ROBUST_TID_MASK). The
	// kernel's thread IDs wrap below it; should one ever be above it, it
	// cannot own a robust mutex, or its ID would read as another thread's,
	// or as none: robust_lock() answers EAGAIN, as for a full list.
	if (self > ROBUST_TID_MASK)
		return NULL;

	if (list == NULL) {
		list = (robust_list*)malloc(sizeof(robust_list));
		if (list == NULL)
			return NULL;
		tls_set(TLS_ROBUST_LIST_SLOT, list);
	}
	memset(list, 0, sizeof(robust_list));
	if (_kern_set_robust_list((addr_t*)&list->pending, 1 + kRobustListSize)
			!= B_OK) {
		return NULL;
	}
	list->owner = self;
	return list;
}


static status_t
robust_wait(pthread_mutex_t* mutex, int32 value, uint32 flags,
	bigtime_t timeout)
{
	struct timespec spec;
	struct timespec* specPointer = NULL;
	int op = FUTEX_WAIT_BITSET;
	if ((flags & (B_ABSOLUTE_REAL_TIME_TIMEOUT | B_ABSOLUTE_TIMEOUT)) != 0
		&& timeout != B_INFINITE_TIMEOUT) {
		if (timeout < 0)
			timeout = 0;
		spec.tv_sec = timeout / 1000000;
		spec.tv_nsec = (timeout % 1000000) * 1000;
		specPointer = &spec;
		if ((flags & B_ABSOLUTE_REAL_TIME_TIMEOUT) != 0)
			op |= FUTEX_CLOCK_REALTIME;
	}
	return _kern_futex((uint32*)&mutex->lock, op, (uint32)value, specPointer,
		NULL, FUTEX_BITSET_MATCH_ANY);
}


static void
robust_wake(pthread_mutex_t* mutex, int32 count)
{
	_kern_futex((uint32*)&mutex->lock, FUTEX_WAKE, (uint32)count, NULL, NULL,
		0);
}


//! musl's __pthread_mutex_trylock_owner(), on the thread's array.
static int
robust_trylock(pthread_mutex_t* mutex, robust_list* list)
{
	thread_id self = find_thread(NULL);
	int32 tid = self & ROBUST_TID_MASK;
	int32 old = atomic_get((int32*)&mutex->lock);
	int32 own = old & ROBUST_TID_MASK;
	if (own == tid && MUTEX_TYPE(mutex) == PTHREAD_MUTEX_RECURSIVE) {
		if (mutex->owner_count == INT32_MAX)
			return EAGAIN;
		mutex->owner_count++;
		return 0;
	}
	if (own == ROBUST_TID_MASK)
		return ENOTRECOVERABLE;
	if (own != 0)
		return EBUSY;

	int32 slot = -1;
	for (int32 i = 0; i < kRobustListSize; i++) {
		if (list->held[i] == NULL) {
			slot = i;
			break;
		}
	}
	if (slot < 0)
		return EAGAIN;

	int32 newValue = tid | (old & ROBUST_OWNER_DIED);
	if (atomic_get((int32*)&mutex->unused) > 0)
		newValue |= ROBUST_WAITERS;
	list->pending = (int32*)&mutex->lock;
	if (atomic_test_and_set((int32*)&mutex->lock, newValue, old) != old) {
		list->pending = NULL;
		return EBUSY;
	}
	list->held[slot] = (int32*)&mutex->lock;
	list->pending = NULL;

	mutex->owner = self;
	mutex->owner_count = 1;
	return (old & ROBUST_OWNER_DIED) != 0 ? EOWNERDEAD : 0;
}


//! musl's __pthread_mutex_timedlock(); \a timeout < 0: trylock.
static int
robust_lock(pthread_mutex_t* mutex, uint32 flags, bigtime_t timeout)
{
	robust_list* list = robust_list_for_thread(true);
	if (list == NULL)
		return EAGAIN;

	int result = robust_trylock(mutex, list);
	if (result != EBUSY || timeout < 0)
		return result;

	int32 own = atomic_get((int32*)&mutex->lock) & ROBUST_TID_MASK;
	if (own == robust_tid() && (MUTEX_TYPE(mutex) == PTHREAD_MUTEX_ERRORCHECK
			|| MUTEX_TYPE(mutex) == PTHREAD_MUTEX_DEFAULT)) {
		return EDEADLK;
	}

	while ((result = robust_trylock(mutex, list)) == EBUSY) {
		int32 value = atomic_get((int32*)&mutex->lock);
		if ((value & ROBUST_TID_MASK) == 0)
			continue;

		atomic_add((int32*)&mutex->unused, 1);
		int32 expected = value | ROBUST_WAITERS;
		atomic_test_and_set((int32*)&mutex->lock, expected, value);
		status_t status = robust_wait(mutex, expected, flags, timeout);
		atomic_add((int32*)&mutex->unused, -1);
		if (status == B_TIMED_OUT)
			return ETIMEDOUT;
		if (status == B_BAD_VALUE || status == B_BAD_ADDRESS)
			return EINVAL;
		// woken, changed under us, or interrupted: try again
	}
	return result;
}


//! musl's __pthread_mutex_unlock() for robust mutexes.
static int
robust_unlock(pthread_mutex_t* mutex)
{
	int32 old = atomic_get((int32*)&mutex->lock);
	if ((old & ROBUST_TID_MASK) != robust_tid())
		return EPERM;
	if (MUTEX_TYPE(mutex) == PTHREAD_MUTEX_RECURSIVE
		&& mutex->owner_count > 1) {
		mutex->owner_count--;
		return 0;
	}

	// unlocked without pthread_mutex_consistent(): not recoverable
	int32 newValue = (old & ROBUST_OWNER_DIED) != 0 ? ROBUST_NOT_RECOVERABLE
		: 0;
	mutex->owner = -1;
	mutex->owner_count = 0;

	robust_list* list = robust_list_for_thread(false);
	if (list != NULL) {
		list->pending = (int32*)&mutex->lock;
		for (int32 i = 0; i < kRobustListSize; i++) {
			if (list->held[i] == (int32*)&mutex->lock) {
				list->held[i] = NULL;
				break;
			}
		}
	}
	int32 previous = atomic_get_and_set((int32*)&mutex->lock, newValue);
	if (list != NULL)
		list->pending = NULL;

	if (newValue == ROBUST_NOT_RECOVERABLE)
		robust_wake(mutex, INT32_MAX);
	else if (atomic_get((int32*)&mutex->unused) > 0
		|| (previous & ROBUST_WAITERS) != 0) {
		robust_wake(mutex, 1);
	}
	return 0;
}


/*!	A robust lock word the dying thread \a tid still holds becomes
	FUTEX_OWNER_DIED and one waiter is woken, as the kernel does
	(futex.cpp, release_robust_word()).
*/
static void
robust_release_word(int32* word, int32 tid, bool pending)
{
	for (int attempt = 0; attempt < 8; attempt++) {
		int32 value = atomic_get(word);
		if (pending && value == 0) {
			_kern_futex((uint32*)word, FUTEX_WAKE, 1, NULL, NULL, 0);
			return;
		}
		if ((value & ROBUST_TID_MASK) != tid)
			return;
		int32 newValue = (value & ROBUST_WAITERS) | ROBUST_OWNER_DIED;
		if (atomic_test_and_set(word, newValue, value) != value)
			continue;
		if ((value & ROBUST_WAITERS) != 0)
			_kern_futex((uint32*)word, FUTEX_WAKE, 1, NULL, NULL, 0);
		return;
	}
}


/*!	The thread exits (_thread_do_exit_work()): the robust mutexes it still
	holds are released for the next locker (EOWNERDEAD), as musl's
	pthread_exit() does, then the list is unregistered and freed. If the
	thread is killed on the way, the kernel walks the rest.
*/
void
__pthread_robust_thread_exit(void)
{
	robust_list* list = (robust_list*)tls_get(TLS_ROBUST_LIST_SLOT);
	if (list == NULL)
		return;

	if (list->owner == find_thread(NULL)) {
		int32 tid = robust_tid();
		if (list->pending != NULL)
			robust_release_word(list->pending, tid, true);
		for (int32 i = 0; i < kRobustListSize; i++) {
			if (list->held[i] != NULL)
				robust_release_word(list->held[i], tid, false);
		}
		_kern_set_robust_list(NULL, 0);
	}
	tls_set(TLS_ROBUST_LIST_SLOT, NULL);
	free(list);
}


int
pthread_mutex_consistent(pthread_mutex_t* mutex)
{
	if (mutex == NULL || (mutex->flags & MUTEX_FLAG_ROBUST) == 0)
		return EINVAL;

	int32 old = atomic_get((int32*)&mutex->lock);
	int32 own = old & ROBUST_TID_MASK;
	if (own == 0 || own == ROBUST_TID_MASK || (old & ROBUST_OWNER_DIED) == 0)
		return EINVAL;
	if (own != robust_tid())
		return EPERM;

	atomic_and((int32*)&mutex->lock, ~(int32)ROBUST_OWNER_DIED);
	return 0;
}


// #pragma mark - mutexes


static const pthread_mutexattr pthread_mutexattr_default = {
	PTHREAD_MUTEX_DEFAULT,
	false
};


int
pthread_mutex_init(pthread_mutex_t* mutex, const pthread_mutexattr_t* _attr)
{
	const pthread_mutexattr* attr = _attr != NULL
		? *_attr : &pthread_mutexattr_default;

	mutex->lock = 0;
	mutex->owner = -1;
	mutex->owner_count = 0;
	mutex->flags = attr->type | (attr->process_shared ? MUTEX_FLAG_SHARED : 0);
	if (attr->robust) {
		mutex->flags |= MUTEX_FLAG_ROBUST;
		mutex->unused = 0;
			// the waiter count (robust mutexes above)
	}

	return 0;
}


int
pthread_mutex_destroy(pthread_mutex_t* mutex)
{
	return 0;
}


status_t
__pthread_mutex_lock(pthread_mutex_t* mutex, uint32 flags, bigtime_t timeout)
{
	if ((mutex->flags & MUTEX_FLAG_ROBUST) != 0)
		return robust_lock(mutex, flags, timeout);

	thread_id thisThread = find_thread(NULL);

	if (mutex->owner == thisThread) {
		// recursive locking handling
		if (MUTEX_TYPE(mutex) == PTHREAD_MUTEX_RECURSIVE) {
			if (mutex->owner_count == INT32_MAX)
				return EAGAIN;

			mutex->owner_count++;
			return 0;
		}

		// deadlock check (not for PTHREAD_MUTEX_NORMAL as per the specs)
		if (MUTEX_TYPE(mutex) == PTHREAD_MUTEX_ERRORCHECK
			|| MUTEX_TYPE(mutex) == PTHREAD_MUTEX_DEFAULT) {
			// we detect this kind of deadlock and return an error
			return timeout < 0 ? EBUSY : EDEADLK;
		}
	}

	// set the locked flag
	const int32 oldValue = atomic_test_and_set((int32*)&mutex->lock, B_USER_MUTEX_LOCKED, 0);
	if (oldValue != 0) {
		// someone else has the lock or is at least waiting for it
		if (timeout < 0)
			return EBUSY;
		if ((mutex->flags & MUTEX_FLAG_SHARED) != 0)
			flags |= B_USER_MUTEX_SHARED;

		// we have to call the kernel
		status_t error;
		do {
			error = _kern_mutex_lock((int32*)&mutex->lock, NULL, flags, timeout);
		} while (error == B_INTERRUPTED);

		if (error != B_OK)
			return error;
	}

	// we have locked the mutex for the first time
	assert(mutex->owner == -1);
	mutex->owner = thisThread;
	mutex->owner_count = 1;

	return 0;
}


int
pthread_mutex_lock(pthread_mutex_t* mutex)
{
	return __pthread_mutex_lock(mutex, 0, B_INFINITE_TIMEOUT);
}


int
pthread_mutex_trylock(pthread_mutex_t* mutex)
{
	return __pthread_mutex_lock(mutex, B_ABSOLUTE_REAL_TIME_TIMEOUT, -1);
}


int
pthread_mutex_clocklock(pthread_mutex_t* mutex, clockid_t clock_id,
	const struct timespec* abstime)
{
	bigtime_t timeout = 0;
	bool invalidTime = false;
	if (abstime == NULL || !timespec_to_bigtime(*abstime, timeout))
		invalidTime = true;

	uint32 flags = 0;
	switch (clock_id) {
		case CLOCK_REALTIME:
			flags = B_ABSOLUTE_REAL_TIME_TIMEOUT;
			break;
		case CLOCK_MONOTONIC:
			flags = B_ABSOLUTE_TIMEOUT;
			break;
		default:
			invalidTime = true;
			break;
	}

	status_t status = __pthread_mutex_lock(mutex, flags, timeout);

	if (status != B_OK && invalidTime)
		return EINVAL;
	return status;
}


int
pthread_mutex_timedlock(pthread_mutex_t* mutex, const struct timespec* abstime)
{
	return pthread_mutex_clocklock(mutex, CLOCK_REALTIME, abstime);
}


int
pthread_mutex_unlock(pthread_mutex_t* mutex)
{
	if ((mutex->flags & MUTEX_FLAG_ROBUST) != 0)
		return robust_unlock(mutex);

	if (mutex->owner != find_thread(NULL))
		return EPERM;

	if (MUTEX_TYPE(mutex) == PTHREAD_MUTEX_RECURSIVE
		&& --mutex->owner_count > 0) {
		// still locked
		return 0;
	}

	mutex->owner = -1;

	// clear the locked flag
	int32 oldValue = atomic_and((int32*)&mutex->lock,
		~(int32)B_USER_MUTEX_LOCKED);
	if ((oldValue & B_USER_MUTEX_WAITING) != 0) {
		_kern_mutex_unblock((int32*)&mutex->lock,
			(mutex->flags & MUTEX_FLAG_SHARED) ? B_USER_MUTEX_SHARED : 0);
	}

	if (MUTEX_TYPE(mutex) == PTHREAD_MUTEX_ERRORCHECK
		|| MUTEX_TYPE(mutex) == PTHREAD_MUTEX_DEFAULT) {
		if ((oldValue & B_USER_MUTEX_LOCKED) == 0)
			return EPERM;
	}

	return 0;
}


int
pthread_mutex_getprioceiling(const pthread_mutex_t* mutex, int* _prioCeiling)
{
	if (mutex == NULL || _prioCeiling == NULL)
		return EINVAL;

	*_prioCeiling = 0;
		// not implemented

	return 0;
}


int
pthread_mutex_setprioceiling(pthread_mutex_t* mutex, int prioCeiling,
	int* _oldCeiling)
{
	if (mutex == NULL)
		return EINVAL;

	// not implemented
	return EPERM;
}
