/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_FUTEX_H
#define _KERNEL_FUTEX_H


#include <OS.h>


namespace BKernel {
	struct Thread;
}

using BKernel::Thread;

struct timespec;


/*!	What a futex word is (Renga, R16 PR 3): \a space is the team ID for a
	private futex, or the shared memory's cache with the top bit set; \a offset
	is the address, or the offset in that cache. Native and Renguin futexes
	use the same keys, so their programs share futexes in shared memory.
*/
struct futex_key {
	uint64	space;
	uint64	offset;
	void*	cache;
		// the referenced cache of a shared key (futex_put_key()), NULL for
		// a private one; not part of the key's identity
};

#define FUTEX_BITSET_MATCH_ANY_WORD		0xffffffffu
#define FUTEX_WAITV_MAX_COUNT			128

// The robust futex word: owner TID, FUTEX_WAITERS and FUTEX_OWNER_DIED, as
// Linux's (and Renguin's).
#define FUTEX_WORD_WAITERS				0x80000000u
#define FUTEX_WORD_OWNER_DIED			0x40000000u
#define FUTEX_WORD_TID_MASK				0x3fffffffu

// The most entries of a native robust list (_kern_set_robust_list()).
#define FUTEX_ROBUST_LIST_MAX			1024


#ifdef __cplusplus
extern "C" {
#endif

void		futex_get_key(addr_t address, bool isPrivate, futex_key* _key);
	// the key of the current team's futex word at \a address; a shared
	// key holds a reference to its cache, which futex_put_key() releases
void		futex_put_key(const futex_key* key);

status_t	futex_wait(const futex_key* key, addr_t address, uint32 value,
				uint32 bitset, uint32 flags, bigtime_t timeout);
	// B_OK (woken, or a spurious wakeup), B_WOULD_BLOCK (*address is not
	// \a value), B_TIMED_OUT, B_INTERRUPTED, B_BAD_ADDRESS, B_BAD_VALUE
int32		futex_wake(const futex_key* key, int32 count, uint32 bitset);
	// the number of waiters woken (a count of 0 wakes one)
int32		futex_requeue(const futex_key* key, addr_t address,
				const futex_key* key2, int32 wakeCount, int32 requeueCount,
				bool compare, uint32 value);
	// woken plus moved, or B_WOULD_BLOCK, B_BAD_ADDRESS (negative)

typedef status_t (*futex_wake_op_hook)(void* cookie, bool* _wakeSecond);
int32		futex_wake_op(const futex_key* key, const futex_key* key2,
				int32 count, int32 count2, futex_wake_op_hook hook,
				void* cookie);
	// runs \a hook with both futexes' buckets locked, then wakes; the
	// number woken, or the hook's error (negative)

status_t	futex_wait_multiple(const futex_key* keys, const addr_t* addresses,
				const uint32* values, int32 count, uint32 flags,
				bigtime_t timeout, int32* _index);
	// futex_waitv(): B_OK with the index of a woken futex, or as futex_wait()

int32		futex_wake_address(team_id team, addr_t address, int32 count);
	// wakes waiters of the shared futex at \a address of \a team (thread
	// exits: CLONE_CHILD_CLEARTID, robust lists)

void		futex_thread_exiting(Thread* thread);
	// thread_exit() and exec: releases the thread's native robust futexes

int			_user_futex(uint32* address, int op, uint32 value,
				const struct timespec* timeout, uint32* address2,
				uint32 value3);
status_t	_user_set_robust_list(addr_t* list, size_t count);

#ifdef __cplusplus
}


/*!	A key with its reference: the cache of a shared futex cannot go (and
	its address be reused for another one) while a waiter or a waker uses
	the key.
*/
class FutexKeyReference {
public:
	FutexKeyReference()
		:
		fSet(false)
	{
	}

	~FutexKeyReference()
	{
		Unset();
	}

	void Set(addr_t address, bool isPrivate)
	{
		Unset();
		futex_get_key(address, isPrivate, &fKey);
		fSet = true;
	}

	void Unset()
	{
		if (fSet)
			futex_put_key(&fKey);
		fSet = false;
	}

	const futex_key* Get() const
	{
		return &fKey;
	}

private:
	futex_key	fKey;
	bool		fSet;
};
#endif


#endif	/* _KERNEL_FUTEX_H */
