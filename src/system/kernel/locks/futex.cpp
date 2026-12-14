/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Futexes (Renga, batch 18, R16 PR 3): the wait queues behind the native
 * futex() (<sys/futex.h>) and Renguin's Linux futex() and futex_waitv(),
 * and the native robust futex lists.
 *
 * The queues moved here from Renguin's futex.cpp (R16 PR 2 and before),
 * which keeps the decoding of Linux's operations, the PI operations and the
 * Linux robust list walks. They have the shape of Linux's kernel/futex/: a
 * hash of buckets, each with a lock and a list of waiters, and the "compare
 * under the bucket lock, then sleep" rule that makes a wait atomic with
 * respect to a wake. FreeBSD's sys/compat/linux/linux_futex.c
 * (BSD-2-Clause) was the reference for the requeue semantics and the
 * robust list walk; futex_wait_multiple() (futex_waitv()) was written from
 * the futex_waitv(2) manual page only. No Linux code was used.
 *
 * A futex is identified by a futex_key: (team, address) for private
 * futexes and for memory only one team maps, and (memory object, offset)
 * for a shared futex in shared memory: a MAP_SHARED mapping (anonymous
 * ones shared across fork(), files, memfds) or a System V segment. Native
 * and Linux programs use the same keys, so they share futexes in shared
 * memory. Keys come only from the calling team's own mappings: a wake or
 * requeue cannot reach another team's private futex, nor a shared one the
 * caller does not map.
 *
 * Native robust futexes: libroot keeps each thread's held robust mutexes
 * in an array it registers with _kern_set_robust_list() (struct
 * _pthread_mutex has no room for Linux's list links). When the thread dies
 * in any way (return, exit, kill_thread(), a fatal signal) or execs, the
 * kernel marks every word in it that still holds the thread's ID
 * FUTEX_OWNER_DIED and wakes one waiter, as Linux's exit_robust_list().
 */


#include <futex.h>

#include <stdlib.h>
#include <string.h>
#include <sys/futex.h>

#include <AutoDeleter.h>
#include <KernelExport.h>

#include <condition_variable.h>
#include <debug.h>
#include <foreign_personality.h>
#include <kernel.h>
#include <lock.h>
#include <syscall_restart.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/atomic.h>
#include <vm/vm.h>
#include <vm/VMAddressSpace.h>
#include <vm/VMArea.h>
#include <vm/VMCache.h>


static const int32 kBucketCount = 256;	// power of two
static const uint64 kSharedFutexSpace = 1ULL << 63;

struct futex_bucket;

/*!	A thread blocked in a wait, or one of the futexes of a thread blocked in
	futex_wait_multiple(). Lives with the waiting thread (its stack, or its
	futex_wait_multiple() block) and is linked into its bucket while it
	waits. Everything but the condition variable is protected by the
	bucket's lock. A requeue moves the waiter to another bucket while
	holding both locks, so the waiter re-reads its bucket pointer until it
	has locked the right one. \a condition is the waiting thread's: one per
	wait, shared by all the waiters of a futex_wait_multiple().
*/
struct futex_waiter {
	futex_waiter*		next;
	futex_waiter*		previous;
	futex_bucket*		bucket;
	futex_key			key;
	uint32				bitset;
	bool				woken;
	bool				ownsKeyReference;
		// a requeue moved it: it holds its own reference to \a key's cache,
		// which put_moved_key() releases once the wait is over (the caller
		// holds one to the key it started with only)
	ConditionVariable*	condition;
};

struct futex_bucket {
	mutex				lock;
	futex_waiter*		head;
};

static futex_bucket sBuckets[kBucketCount];
static int32 sBucketsState = 0;	// 0: not set up, 1: being set up, 2: ready


static inline bool
operator==(const futex_key& a, const futex_key& b)
{
	return a.space == b.space && a.offset == b.offset;
}


// #pragma mark - queues


//! Sets the buckets up on first use (no boot-time hook is needed).
static void
init_buckets()
{
	if (atomic_get(&sBucketsState) == 2)
		return;
	if (atomic_test_and_set(&sBucketsState, 1, 0) == 0) {
		for (int32 i = 0; i < kBucketCount; i++) {
			mutex_init(&sBuckets[i].lock, "futex bucket");
			sBuckets[i].head = NULL;
		}
		atomic_set(&sBucketsState, 2);
		return;
	}
	while (atomic_get(&sBucketsState) != 2)
		cpu_pause();
}


static futex_bucket*
bucket_for(const futex_key& futexKey)
{
	init_buckets();
	uint64 key = (futexKey.offset >> 2) ^ (futexKey.space << 32)
		^ (futexKey.space >> 7);
	key ^= key >> 33;
	key *= 0xff51afd7ed558ccdULL;
	key ^= key >> 33;
	return &sBuckets[key & (kBucketCount - 1)];
}


static void
enqueue_waiter(futex_bucket* bucket, futex_waiter* waiter)
{
	waiter->previous = NULL;
	waiter->next = bucket->head;
	if (bucket->head != NULL)
		bucket->head->previous = waiter;
	bucket->head = waiter;
	atomic_pointer_set(&waiter->bucket, bucket);
}


static void
dequeue_waiter(futex_bucket* bucket, futex_waiter* waiter)
{
	if (waiter->previous != NULL)
		waiter->previous->next = waiter->next;
	else
		bucket->head = waiter->next;
	if (waiter->next != NULL)
		waiter->next->previous = waiter->previous;
	waiter->next = waiter->previous = NULL;
}


//! Wakes a waiter. The bucket must be locked; the waiter is dequeued.
static void
wake_waiter(futex_bucket* bucket, futex_waiter* waiter)
{
	dequeue_waiter(bucket, waiter);
	waiter->woken = true;
	waiter->condition->NotifyAll(B_OK);
		// The waiter cannot leave (and take the condition variable with it)
		// before it has locked the bucket again, which we hold; a
		// futex_wait_multiple() caller locks the bucket of every woken
		// waiter too.
}


static int32
wake_locked(futex_bucket* bucket, const futex_key& key, int32 count,
	uint32 bitset)
{
	int32 woken = 0;
	futex_waiter* waiter = bucket->head;
	while (waiter != NULL) {
		futex_waiter* next = waiter->next;
		if (waiter->key == key && (waiter->bitset & bitset) != 0) {
			wake_waiter(bucket, waiter);
			// As Linux: a count of 0 still wakes one waiter.
			if (++woken >= count)
				break;
		}
		waiter = next;
	}
	return woken;
}


//! Locks the buckets of two futexes, in a fixed order to avoid deadlocks.
static void
lock_two(futex_bucket* first, futex_bucket* second)
{
	if (first == second) {
		mutex_lock(&first->lock);
	} else if (first < second) {
		mutex_lock(&first->lock);
		mutex_lock(&second->lock);
	} else {
		mutex_lock(&second->lock);
		mutex_lock(&first->lock);
	}
}


static void
unlock_two(futex_bucket* first, futex_bucket* second)
{
	mutex_unlock(&first->lock);
	if (second != first)
		mutex_unlock(&second->lock);
}


/*!	Locks the bucket \a waiter is in now (a requeue may have moved it) and
	returns it.
*/
static futex_bucket*
lock_waiter_bucket(futex_waiter* waiter)
{
	while (true) {
		futex_bucket* bucket = atomic_pointer_get(&waiter->bucket);
		mutex_lock(&bucket->lock);
		if (atomic_pointer_get(&waiter->bucket) == bucket)
			return bucket;
		mutex_unlock(&bucket->lock);
	}
}


//! Reads the futex word at the user \a address.
static status_t
read_word(addr_t address, uint32* _value)
{
	if ((address & (sizeof(uint32) - 1)) != 0 || !IS_USER_ADDRESS(address)
		|| !IS_USER_ADDRESS(address + sizeof(uint32) - 1)) {
		return B_BAD_ADDRESS;
	}
	return user_memcpy(_value, (const void*)address, sizeof(uint32));
}


//! The result of a wait that ended without a wake-up.
static status_t
wait_status(status_t status)
{
	switch (status) {
		case B_TIMED_OUT:
		case B_WOULD_BLOCK:
			// (B_WOULD_BLOCK: a relative timeout that had already passed)
			return B_TIMED_OUT;
		case B_INTERRUPTED:
			return B_INTERRUPTED;
		default:
			// a spurious wakeup is allowed
			return status == B_OK ? B_OK : status;
	}
}


/*!	Releases the reference a requeued waiter holds to its key's cache. Not
	with a bucket locked: it may be the cache's last reference.
*/
static void
put_moved_key(futex_waiter* waiter)
{
	if (waiter->ownsKeyReference) {
		waiter->ownsKeyReference = false;
		futex_put_key(&waiter->key);
	}
}


// #pragma mark - operations


void
futex_get_key(addr_t address, bool isPrivate, futex_key* _key)
{
	_key->space = (uint32)thread_get_current_thread()->team->id;
	_key->offset = address;
	_key->cache = NULL;
	if (isPrivate)
		return;

	VMAddressSpace* addressSpace = VMAddressSpace::GetCurrent();
	if (addressSpace == NULL)
		return;
	addressSpace->ReadLock();
	VMArea* area = addressSpace->LookupArea(address);
	if (area != NULL) {
		VMCache* cache = vm_area_get_locked_cache(area);
		if ((area->protection & B_SHARED_AREA) != 0
			|| cache->type == CACHE_TYPE_VNODE) {
			_key->space = (uint64)(addr_t)cache | kSharedFutexSpace;
			_key->offset = (uint64)(address - area->Base())
				+ (uint64)area->cache_offset;
			cache->AcquireRefLocked();
			_key->cache = cache;
				// futex_put_key() releases it
		}
		vm_area_put_locked_cache(cache);
	}
	addressSpace->ReadUnlock();
	addressSpace->Put();
}


void
futex_put_key(const futex_key* key)
{
	if (key->cache != NULL)
		((VMCache*)key->cache)->ReleaseRef();
}


status_t
futex_wait(const futex_key* key, addr_t address, uint32 value, uint32 bitset,
	uint32 flags, bigtime_t timeout)
{
	if (bitset == 0)
		return B_BAD_VALUE;

	ConditionVariable condition;
	condition.Init(&condition, "futex");

	futex_waiter waiter;
	waiter.next = waiter.previous = NULL;
	waiter.key = *key;
	waiter.bitset = bitset;
	waiter.woken = false;
	waiter.ownsKeyReference = false;
	waiter.condition = &condition;

	ConditionVariableEntry entry;

	futex_bucket* bucket = bucket_for(*key);
	mutex_lock(&bucket->lock);

	// The value check and queueing happen under the bucket lock, which a
	// waker must take after changing the value: either we see the new value,
	// or the waker sees us.
	uint32 current;
	if (read_word(address, &current) != B_OK) {
		mutex_unlock(&bucket->lock);
		return B_BAD_ADDRESS;
	}
	if (current != value) {
		mutex_unlock(&bucket->lock);
		return B_WOULD_BLOCK;
	}

	enqueue_waiter(bucket, &waiter);
	condition.Add(&entry);
	mutex_unlock(&bucket->lock);

	status_t status = entry.Wait(flags, timeout);

	bucket = lock_waiter_bucket(&waiter);
	status_t result = B_OK;
	if (!waiter.woken) {
		dequeue_waiter(bucket, &waiter);
		result = wait_status(status);
	}
	mutex_unlock(&bucket->lock);
	put_moved_key(&waiter);
	return result;
}


int32
futex_wake(const futex_key* key, int32 count, uint32 bitset)
{
	futex_bucket* bucket = bucket_for(*key);
	MutexLocker locker(bucket->lock);
	return wake_locked(bucket, *key, count, bitset);
}


int32
futex_requeue(const futex_key* key, addr_t address, const futex_key* key2,
	int32 wakeCount, int32 requeueCount, bool compare, uint32 value)
{
	futex_bucket* bucket = bucket_for(*key);
	futex_bucket* bucket2 = bucket_for(*key2);
	lock_two(bucket, bucket2);

	if (compare) {
		uint32 current;
		if (read_word(address, &current) != B_OK) {
			unlock_two(bucket, bucket2);
			return B_BAD_ADDRESS;
		}
		if (current != value) {
			unlock_two(bucket, bucket2);
			return B_WOULD_BLOCK;
		}
	}

	int32 woken = 0;
	int32 requeued = 0;
	futex_waiter* waiter = bucket->head;
	while (waiter != NULL && (woken < wakeCount || requeued < requeueCount)) {
		futex_waiter* next = waiter->next;
		if (waiter->key == *key) {
			if (woken < wakeCount) {
				wake_waiter(bucket, waiter);
				woken++;
			} else {
				// The moved waiter takes its own reference to the second
				// key's cache, as Linux's requeue_futex() does, so that the
				// cache, and with it the key, stays while the waiter sleeps
				// (a freed cache's address could be reused by another team).
				// A reference from an earlier move goes: the caller still
				// holds one to the first key, so this is never the last one.
				dequeue_waiter(bucket, waiter);
				if (key2->cache != NULL)
					((VMCache*)key2->cache)->AcquireRef();
				if (waiter->ownsKeyReference)
					futex_put_key(&waiter->key);
				waiter->ownsKeyReference = key2->cache != NULL;
				waiter->key = *key2;
				enqueue_waiter(bucket2, waiter);
				requeued++;
			}
		}
		waiter = next;
	}

	unlock_two(bucket, bucket2);
	return woken + requeued;
}


int32
futex_wake_op(const futex_key* key, const futex_key* key2, int32 count,
	int32 count2, futex_wake_op_hook hook, void* cookie)
{
	futex_bucket* bucket = bucket_for(*key);
	futex_bucket* bucket2 = bucket_for(*key2);
	lock_two(bucket, bucket2);

	bool wakeSecond = false;
	status_t status = hook(cookie, &wakeSecond);
	if (status != B_OK) {
		unlock_two(bucket, bucket2);
		return status;
	}

	int32 woken = wake_locked(bucket, *key, count,
		FUTEX_BITSET_MATCH_ANY_WORD);
	if (wakeSecond) {
		woken += wake_locked(bucket2, *key2, count2,
			FUTEX_BITSET_MATCH_ANY_WORD);
	}

	unlock_two(bucket, bucket2);
	return woken;
}


/*!	Takes the \a count waiters of a futex_wait_multiple() out of their
	buckets again. Returns the index of the first one that was woken, or -1.
	Every waiter's bucket is locked once, the woken ones' too: a waker
	notifies the shared condition variable while it holds the bucket lock,
	so after this the waiters' memory may go.
*/
static int32
dequeue_multiple(futex_waiter* waiters, int32 count)
{
	int32 wokenIndex = -1;
	for (int32 i = 0; i < count; i++) {
		futex_bucket* bucket = lock_waiter_bucket(&waiters[i]);
		if (waiters[i].woken) {
			if (wokenIndex < 0)
				wokenIndex = i;
		} else
			dequeue_waiter(bucket, &waiters[i]);
		mutex_unlock(&bucket->lock);
		put_moved_key(&waiters[i]);
	}
	return wokenIndex;
}


status_t
futex_wait_multiple(const futex_key* keys, const addr_t* addresses,
	const uint32* values, int32 count, uint32 flags, bigtime_t timeout,
	int32* _index)
{
	if (count <= 0 || count > FUTEX_WAITV_MAX_COUNT)
		return B_BAD_VALUE;

	struct wait_block {
		futex_waiter		waiters[FUTEX_WAITV_MAX_COUNT];
		ConditionVariable	condition;
	};
	wait_block* block = (wait_block*)malloc(sizeof(wait_block));
	if (block == NULL)
		return B_NO_MEMORY;
	MemoryDeleter blockDeleter(block);
	futex_waiter* waiters = block->waiters;

	ConditionVariable& condition = block->condition;
	condition.Init(block, "futex wait multiple");

	for (int32 i = 0; i < count; i++) {
		waiters[i].next = waiters[i].previous = NULL;
		waiters[i].bucket = NULL;
		waiters[i].key = keys[i];
		waiters[i].bitset = FUTEX_BITSET_MATCH_ANY_WORD;
		waiters[i].woken = false;
		waiters[i].ownsKeyReference = false;
		waiters[i].condition = &condition;
	}

	status_t result = B_OK;
	int32 wokenIndex;
	{
		// Added before the first waiter is queued, so that no wake-up is
		// missed; removed (by Wait() or its destructor) before the block
		// goes.
		ConditionVariableEntry entry;
		condition.Add(&entry);

		// Queue one waiter per futex, each compared under its bucket lock;
		// a mismatch or fault stops it before the thread sleeps.
		int32 queued = 0;
		for (; queued < count; queued++) {
			futex_bucket* bucket = bucket_for(waiters[queued].key);
			mutex_lock(&bucket->lock);
			uint32 current;
			if (read_word(addresses[queued], &current) != B_OK)
				result = B_BAD_ADDRESS;
			else if (current != values[queued])
				result = B_WOULD_BLOCK;
			if (result != B_OK) {
				mutex_unlock(&bucket->lock);
				break;
			}
			enqueue_waiter(bucket, &waiters[queued]);
			mutex_unlock(&bucket->lock);
		}

		status_t status = B_OK;
		if (result == B_OK)
			status = entry.Wait(flags, timeout);

		wokenIndex = dequeue_multiple(waiters, queued);
		if (result == B_OK && wokenIndex < 0) {
			result = wait_status(status);
			if (result == B_OK) {
				// Only a wake-up notifies the variable; anything else
				// makes the caller look at its futexes again.
				result = B_WOULD_BLOCK;
			}
		}
	}

	// A futex that was woken wins over a timeout, a signal or a mismatch
	// found later, so that the wake-up is not lost.
	if (wokenIndex >= 0) {
		*_index = wokenIndex;
		return B_OK;
	}
	return result;
}


int32
futex_wake_address(team_id team, addr_t address, int32 count)
{
	// Only the current team's own futexes: a key is derived from the
	// caller's mappings, so that nothing can reach another team's private
	// futexes (security review of #144).
	if (team != thread_get_current_thread()->team->id) {
		ASSERT_PRINT(false, "futex_wake_address(): team %" B_PRId32
			" is not the current team", team);
		return 0;
	}
	FutexKeyReference key;
	key.Set(address, false);
	return futex_wake(key.Get(), count, FUTEX_BITSET_MATCH_ANY_WORD);
}


// #pragma mark - native robust lists


/*!	Marks the robust futex word at \a address FUTEX_OWNER_DIED if the
	thread \a tid still holds it, and wakes one waiter. \a pending: the
	entry the thread was locking or unlocking when it died; a free word
	there may have lost its wake-up (Linux's handle_futex_death()).
	A fault ends it; a changing word is tried a few times only.
*/
static void
release_robust_word(addr_t address, uint32 tid, bool pending)
{
	for (int attempt = 0; attempt < 8; attempt++) {
		uint32 value;
		if (read_word(address, &value) != B_OK)
			return;

		if (pending && value == 0) {
			FutexKeyReference key;
			key.Set(address, false);
			futex_wake(key.Get(), 1, FUTEX_BITSET_MATCH_ANY_WORD);
			return;
		}
		if ((value & FUTEX_WORD_TID_MASK) != tid)
			return;

		uint32 newValue = (value & FUTEX_WORD_WAITERS)
			| FUTEX_WORD_OWNER_DIED;
		int32 oldValue;
		if (foreign_personality_user_atomic_test_and_set((int32*)address,
				(int32)newValue, (int32)value, &oldValue) != B_OK) {
			return;
		}
		if ((uint32)oldValue != value)
			continue;	// changed under us (a waiter set FUTEX_WAITERS)

		if ((value & FUTEX_WORD_WAITERS) != 0) {
			FutexKeyReference key;
			key.Set(address, false);
			futex_wake(key.Get(), 1, FUTEX_BITSET_MATCH_ANY_WORD);
		}
		return;
	}
}


void
futex_thread_exiting(Thread* thread)
{
	// Only the thread itself, in its own team, walks its list.
	if (thread != thread_get_current_thread() || thread->robust_list == 0)
		return;

	addr_t list = thread->robust_list;
	uint32 count = thread->robust_list_count;
	thread->robust_list = 0;
	thread->robust_list_count = 0;

	// A lock word holds 30 bits of its owner's ID; a thread above that never
	// gets a list registered (_user_set_robust_list()), but its masked ID
	// would name another thread, so check again.
	if ((uint32)thread->id > FUTEX_WORD_TID_MASK)
		return;
	uint32 tid = (uint32)thread->id;
	addr_t entries[64];
	for (uint32 done = 0; done < count && done < FUTEX_ROBUST_LIST_MAX;) {
		uint32 chunk = min_c(count - done, (uint32)B_COUNT_OF(entries));
		if (user_memcpy(entries, (const void*)(list + done * sizeof(addr_t)),
				chunk * sizeof(addr_t)) != B_OK) {
			return;
		}
		for (uint32 i = 0; i < chunk; i++) {
			if (entries[i] != 0)
				release_robust_word(entries[i], tid, done + i == 0);
		}
		done += chunk;
	}
}


// #pragma mark - syscalls


/*!	Renga's native futex(), with Linux's shape (<sys/futex.h>). Returns the
	number of waiters woken (or woken and moved), 0 for a wait that was
	woken, or an error.
*/
int
_user_futex(uint32* userAddress, int op, uint32 value,
	const struct timespec* userTimeout, uint32* userAddress2, uint32 value3)
{
	addr_t address = (addr_t)userAddress;
	if ((address & (sizeof(uint32) - 1)) != 0)
		return B_BAD_VALUE;
	if (!IS_USER_ADDRESS(address))
		return B_BAD_ADDRESS;

	int command = op & ~(FUTEX_PRIVATE_FLAG | FUTEX_CLOCK_REALTIME);
	bool isPrivate = (op & FUTEX_PRIVATE_FLAG) != 0;
	bool realtime = (op & FUTEX_CLOCK_REALTIME) != 0;
	if (realtime && command != FUTEX_WAIT && command != FUTEX_WAIT_BITSET)
		return ENOSYS;

	switch (command) {
		case FUTEX_WAIT:
		case FUTEX_WAIT_BITSET:
		{
			bool bitsetOp = command == FUTEX_WAIT_BITSET;
			uint32 flags = B_CAN_INTERRUPT;
			bigtime_t timeout = 0;
			if (userTimeout != NULL) {
				struct timespec spec;
				if (!IS_USER_ADDRESS(userTimeout)
					|| user_memcpy(&spec, userTimeout, sizeof(spec))
						!= B_OK) {
					return B_BAD_ADDRESS;
				}
				if (spec.tv_sec < 0 || spec.tv_nsec < 0
					|| spec.tv_nsec >= 1000000000) {
					return B_BAD_VALUE;
				}
				if (spec.tv_sec < B_INFINITE_TIMEOUT / 1000000 - 1) {
					timeout = (bigtime_t)spec.tv_sec * 1000000
						+ (spec.tv_nsec + 999) / 1000;
					// FUTEX_WAIT: relative; FUTEX_WAIT_BITSET: absolute, on
					// CLOCK_MONOTONIC or, with FUTEX_CLOCK_REALTIME,
					// CLOCK_REALTIME (as Linux)
					if (!bitsetOp)
						flags |= B_RELATIVE_TIMEOUT;
					else if (realtime)
						flags |= B_ABSOLUTE_REAL_TIME_TIMEOUT;
					else
						flags |= B_ABSOLUTE_TIMEOUT;
				}
					// else: too far away to matter, wait forever
			}
			FutexKeyReference key;
			key.Set(address, isPrivate);
			status_t status = futex_wait(key.Get(), address, value,
				bitsetOp ? value3 : FUTEX_BITSET_MATCH_ANY_WORD, flags,
				timeout);
			return status == B_OK ? 0 : status;
		}

		case FUTEX_WAKE:
		case FUTEX_WAKE_BITSET:
		{
			uint32 bitset = command == FUTEX_WAKE_BITSET
				? value3 : FUTEX_BITSET_MATCH_ANY_WORD;
			if (bitset == 0)
				return B_BAD_VALUE;
			if ((int32)value < 0)
				value = INT32_MAX;
			FutexKeyReference key;
			key.Set(address, isPrivate);
			return futex_wake(key.Get(), (int32)value, bitset);
		}

		case FUTEX_REQUEUE:
		case FUTEX_CMP_REQUEUE:
		{
			// The requeue count travels in the timeout argument, as in
			// Linux.
			addr_t address2 = (addr_t)userAddress2;
			if ((address2 & (sizeof(uint32) - 1)) != 0)
				return B_BAD_VALUE;
			if (!IS_USER_ADDRESS(address2))
				return B_BAD_ADDRESS;
			int32 wakeCount = (int32)value;
			int32 requeueCount = (int32)(addr_t)userTimeout;
			if (wakeCount < 0 || requeueCount < 0)
				return B_BAD_VALUE;
			FutexKeyReference key, key2;
			key.Set(address, isPrivate);
			key2.Set(address2, isPrivate);
			return futex_requeue(key.Get(), address, key2.Get(), wakeCount,
				requeueCount, command == FUTEX_CMP_REQUEUE, value3);
		}

		default:
			return ENOSYS;
	}
}


/*!	Registers the calling thread's native robust list: \a count words'
	addresses at \a list (the first is the entry being locked or unlocked).
	NULL and 0 unregister it. Only the thread itself registers its list;
	a fork()ed child starts without one, and exec releases and clears it.
*/
status_t
_user_set_robust_list(addr_t* list, size_t count)
{
	Thread* thread = thread_get_current_thread();
	if (list == NULL) {
		if (count != 0)
			return B_BAD_VALUE;
		thread->robust_list = 0;
		thread->robust_list_count = 0;
		return B_OK;
	}
	if (count == 0 || count > FUTEX_ROBUST_LIST_MAX
		|| ((addr_t)list & (sizeof(addr_t) - 1)) != 0) {
		return B_BAD_VALUE;
	}
	if (!IS_USER_ADDRESS(list)
		|| !IS_USER_ADDRESS((addr_t)list + count * sizeof(addr_t) - 1)) {
		return B_BAD_ADDRESS;
	}
	// Thread IDs run to INT32_MAX, but a robust lock word has 30 bits for
	// its owner (FUTEX_WORD_TID_MASK, as Linux's FUTEX_TID_MASK): above that
	// the owner would read as another thread, or as none (security review of
	// #144, M2). libroot answers EAGAIN to the lock call.
	if ((uint32)thread->id > FUTEX_WORD_TID_MASK)
		return B_WOULD_BLOCK;
	thread->robust_list = (addr_t)list;
	thread->robust_list_count = (uint32)count;
	return B_OK;
}
