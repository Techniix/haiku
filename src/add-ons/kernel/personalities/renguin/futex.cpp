/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux futex(2): the primitive under every glibc and musl lock, condition
 * variable, semaphore, once and join.
 *
 * FreeBSD counterpart: sys/compat/linux/linux_futex.c, which maps futexes
 * onto FreeBSD's umtx queues (linux_futex_wait(), linux_futex_wake(),
 * linux_futex_requeue(), linux_futex_wakeop()). Haiku's user mutexes
 * (src/system/kernel/locks/user_mutex.cpp) implement Haiku's own lock
 * protocol, not the futex one. The futex wait queues, in the shape of
 * Linux's kernel/futex/ (a hash of buckets, each with a lock and a list of
 * waiters, and the "compare under the bucket lock, then sleep" rule that
 * makes FUTEX_WAIT atomic with respect to FUTEX_WAKE), were Renguin's own
 * until R16 PR 3 moved them into the kernel (locks/futex.cpp, <futex.h>),
 * where Renga's native futex() uses them too. Renguin keeps the decoding of
 * Linux's operations, the PI operations and futex_waitv()'s checks.
 *
 * A futex is identified by a key (futex_key): (team, address) for
 * FUTEX_PRIVATE_FLAG operations and for memory only this process maps, and,
 * as Linux's get_futex_key(), (memory object, offset) for a shared futex
 * (no FUTEX_PRIVATE_FLAG) in shared memory: a MAP_SHARED mapping (anonymous
 * ones shared across fork(), files, memfds) or a System V segment. So
 * processes that share memory can wait and wake each other: process-shared
 * pthread mutexes, condition variables, barriers and semaphores
 * (PTHREAD_PROCESS_SHARED, sem_init(pshared)), and robust mutexes in shared
 * memory. Shared memory is recognized as Haiku areas that are B_SHARED_AREA
 * (MAP_SHARED anonymous memory, clones such as shmat()) or map a file's
 * cache directly (REGION_NO_PRIVATE_MAP); the object is the area's cache.
 *
 * Priority-inheritance futexes (FUTEX_LOCK_PI, FUTEX_LOCK_PI2,
 * FUTEX_TRYLOCK_PI, FUTEX_UNLOCK_PI; PTHREAD_PRIO_INHERIT mutexes) follow
 * Linux's protocol on the futex word (owner TID, FUTEX_WAITERS), without
 * the priority boost itself: a waiter blocks until the owner unlocks. musl
 * probes FUTEX_LOCK_PI once before it accepts PTHREAD_PRIO_INHERIT and
 * PulseAudio's client library asserts on the answer (Chromium's
 * single-process mode aborted there). The requeue-PI operations (for
 * condition variables on PI mutexes; glibc only) return ENOSYS.
 *
 * futex_waitv() (R16 PR 2; Wine's and Proton's fsync) waits on up to 128
 * futexes at once. No BSD implements it, so it is written from the
 * futex_waitv(2) manual page and the uapi header's constants (no Linux code
 * was used): the array is copied in once and checked whole here, before
 * the kernel's futex_wait_multiple() queues one waiter per entry under the
 * same rule; the call returns the index of a futex that was woken.
 */


#include "renguin.h"
#include "linux_defs.h"

#include <stdlib.h>
#include <string.h>

#include <AutoDeleter.h>
#include <KernelExport.h>
#include <OS.h>

#include <futex.h>
#include <kernel.h>
#include <lock.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <util/atomic.h>
#include <vm/vm.h>
#include <vm/VMAddressSpace.h>
#include <vm/VMArea.h>
#include <vm/VMCache.h>


// futex() operations and flags (include/uapi/linux/futex.h).
#define LX_FUTEX_WAIT				0
#define LX_FUTEX_WAKE				1
#define LX_FUTEX_FD					2
#define LX_FUTEX_REQUEUE			3
#define LX_FUTEX_CMP_REQUEUE		4
#define LX_FUTEX_WAKE_OP			5
#define LX_FUTEX_LOCK_PI			6
#define LX_FUTEX_UNLOCK_PI			7
#define LX_FUTEX_TRYLOCK_PI			8
#define LX_FUTEX_WAIT_BITSET		9
#define LX_FUTEX_WAKE_BITSET		10
#define LX_FUTEX_WAIT_REQUEUE_PI	11
#define LX_FUTEX_CMP_REQUEUE_PI		12
#define LX_FUTEX_LOCK_PI2			13

// the PI futex word
#define LX_FUTEX_WAITERS			0x80000000u
#define LX_FUTEX_OWNER_DIED			0x40000000u
#define LX_FUTEX_TID_MASK			0x3fffffffu
#define LX_FUTEX_PRIVATE_FLAG		128
#define LX_FUTEX_CLOCK_REALTIME		256
#define LX_FUTEX_CMD_MASK			\
	(~(uint32)(LX_FUTEX_PRIVATE_FLAG | LX_FUTEX_CLOCK_REALTIME))
#define LX_FUTEX_BITSET_MATCH_ANY	0xffffffff

// futex_waitv() (include/uapi/linux/futex.h)
#define LX_FUTEX_WAITV_MAX			128
#define LX_FUTEX2_SIZE_U32			0x02
#define LX_FUTEX2_SIZE_MASK			0x03
#define LX_FUTEX2_PRIVATE			LX_FUTEX_PRIVATE_FLAG

//! struct futex_waitv: the same 24 bytes for x86-64 and i386 callers.
struct linux_futex_waitv {
	uint64	val;
	uint64	uaddr;
	uint32	flags;
	uint32	reserved;
};
STATIC_ASSERT(sizeof(linux_futex_waitv) == 24);

// FUTEX_WAKE_OP encoding.
#define LX_FUTEX_OP_SET				0
#define LX_FUTEX_OP_ADD				1
#define LX_FUTEX_OP_OR				2
#define LX_FUTEX_OP_ANDN			3
#define LX_FUTEX_OP_XOR				4
#define LX_FUTEX_OP_OPARG_SHIFT		8
#define LX_FUTEX_OP_CMP_EQ			0
#define LX_FUTEX_OP_CMP_NE			1
#define LX_FUTEX_OP_CMP_LT			2
#define LX_FUTEX_OP_CMP_LE			3
#define LX_FUTEX_OP_CMP_GT			4
#define LX_FUTEX_OP_CMP_GE			5


//! The Linux result of a futex core status (futex.h).
static int64
lx_status(status_t status)
{
	switch (status) {
		case B_OK:				return 0;
		case B_WOULD_BLOCK:		return -LX_EAGAIN;
		case B_TIMED_OUT:		return -LX_ETIMEDOUT;
		case B_INTERRUPTED:		return -LX_EINTR;
		case B_BAD_ADDRESS:		return -LX_EFAULT;
		case B_BAD_VALUE:		return -LX_EINVAL;
		case B_NO_MEMORY:		return -LX_ENOMEM;
		default:				return renguin_encode(status);
	}
}


status_t
renguin_futex_init()
{
	// R16 PR 3: the queues are the kernel's (locks/futex.cpp)
	return B_OK;
}


void
renguin_futex_uninit()
{
}


/*!	Wakes \a count waiters of the shared futex at \a address (thread exit:
	CLONE_CHILD_CLEARTID and robust lists, which Linux wakes as shared
	futexes). \a team is the current team.
*/
int32
renguin_futex_wake(team_id team, addr_t address, int32 count)
{
	return futex_wake_address(team, address, count);
}


// #pragma mark - operations


static int64
check_address(uint64 address)
{
	if ((address & (sizeof(uint32) - 1)) != 0)
		return -LX_EINVAL;
	if (!IS_USER_ADDRESS((addr_t)address))
		return -LX_EFAULT;
	return 0;
}


/*!	Converts a futex timeout to a Haiku wait timeout. FUTEX_WAIT takes a
	relative timeout; FUTEX_WAIT_BITSET an absolute one, on CLOCK_MONOTONIC
	(Haiku's system_time()) or, with FUTEX_CLOCK_REALTIME, CLOCK_REALTIME.
	No timeout means waiting forever.
*/
static int64
get_timeout(uint64 userTimeout, bool absolute, bool realtime, uint32* _flags,
	bigtime_t* _timeout)
{
	*_flags = B_CAN_INTERRUPT;
	*_timeout = 0;
	if (userTimeout == 0)
		return 0;

	int64 timespec[2];
	if (renguin_copy_in(timespec, userTimeout, sizeof(timespec)) != B_OK)
		return -LX_EFAULT;
	if (timespec[0] < 0 || timespec[1] < 0 || timespec[1] >= 1000000000)
		return -LX_EINVAL;

	if (timespec[0] >= B_INFINITE_TIMEOUT / 1000000 - 1)
		return 0;	// too far away to matter: wait forever
	bigtime_t timeout = timespec[0] * 1000000 + (timespec[1] + 999) / 1000;

	if (!absolute)
		*_flags |= B_RELATIVE_TIMEOUT;
	else if (realtime)
		*_flags |= B_ABSOLUTE_REAL_TIME_TIMEOUT;
	else
		*_flags |= B_ABSOLUTE_TIMEOUT;
	*_timeout = timeout;
	return 0;
}


/*!	A wait for the futex at \a address of \a key while it holds \a value,
	with the Linux result.
*/
static int64
lx_futex_wait(const futex_key& key, uint64 address, uint32 value,
	uint32 flags, bigtime_t timeout, uint32 bitset)
{
	return lx_status(futex_wait(&key, (addr_t)address, value, bitset, flags,
		timeout));
}


/*!	futex_waitv(waiters, nr_futexes, flags, timeout, clockid): waits until
	one of the futexes is woken and returns its index. The timeout is
	absolute, on CLOCK_MONOTONIC or CLOCK_REALTIME; none means forever.
*/
int64
renguin_sys_futex_waitv(uint64 userWaiters, uint64 count, uint64 flags,
	uint64 userTimeout, uint64 clock)
{
	// Everything is checked before anything is allocated or queued.
	if (flags != 0)
		return -LX_EINVAL;
	if (userWaiters == 0 || count == 0 || count > LX_FUTEX_WAITV_MAX)
		return -LX_EINVAL;

	uint32 waitFlags = B_CAN_INTERRUPT;
	bigtime_t timeout = 0;
	if (userTimeout != 0) {
		if ((int32)clock != LX_CLOCK_MONOTONIC
			&& (int32)clock != LX_CLOCK_REALTIME) {
			return -LX_EINVAL;
		}
		int64 error = get_timeout(userTimeout, true,
			(int32)clock == LX_CLOCK_REALTIME, &waitFlags, &timeout);
		if (error != 0)
			return error;
	}

	// The array is copied in once; the checks and the waits use the copy.
	struct waitv_block {
		linux_futex_waitv	entries[LX_FUTEX_WAITV_MAX];
		futex_key			keys[LX_FUTEX_WAITV_MAX];
		addr_t				addresses[LX_FUTEX_WAITV_MAX];
		uint32				values[LX_FUTEX_WAITV_MAX];
	};
	waitv_block* block = (waitv_block*)malloc(sizeof(waitv_block));
	if (block == NULL)
		return -LX_ENOMEM;
	MemoryDeleter blockDeleter(block);
	linux_futex_waitv* entries = block->entries;

	if (renguin_copy_in(entries, userWaiters,
			count * sizeof(linux_futex_waitv)) != B_OK) {
		return -LX_EFAULT;
	}

	// An i386 caller's addresses end at 4 GiB, as its pointers do.
	Thread* thread = thread_get_current_thread();
	uint64 addressEnd = renguin_call_is_i386(
			(renguin_thread*)thread->personality_data)
		? RENGUIN_I386_TOP : ~(uint64)0;
	for (uint32 i = 0; i < count; i++) {
		const linux_futex_waitv& entry = entries[i];
		if ((entry.flags & ~(uint32)(LX_FUTEX2_SIZE_MASK | LX_FUTEX2_PRIVATE))
				!= 0
			|| (entry.flags & LX_FUTEX2_SIZE_MASK) != LX_FUTEX2_SIZE_U32
			|| entry.reserved != 0 || entry.val > 0xffffffffULL) {
			return -LX_EINVAL;
		}
		int64 error = check_address(entry.uaddr);
		if (error == 0 && entry.uaddr >= addressEnd)
			error = -LX_EFAULT;
		if (error != 0)
			return error;
	}

	// R16 PR 3: the queueing is the kernel's futex_wait_multiple()
	for (uint32 i = 0; i < count; i++) {
		futex_get_key((addr_t)entries[i].uaddr,
			(entries[i].flags & LX_FUTEX2_PRIVATE) != 0, &block->keys[i]);
		block->addresses[i] = (addr_t)entries[i].uaddr;
		block->values[i] = (uint32)entries[i].val;
	}

	int32 index;
	status_t status = futex_wait_multiple(block->keys, block->addresses,
		block->values, (int32)count, waitFlags, timeout, &index);
	for (uint32 i = 0; i < count; i++)
		futex_put_key(&block->keys[i]);
	if (status != B_OK)
		return lx_status(status);
	return index;
}


static int64
lx_futex_requeue(bool isPrivate, uint64 address, uint64 address2,
	int32 wakeCount, int32 requeueCount, bool compare, uint32 value)
{
	int64 error = check_address(address2);
	if (error != 0)
		return error;
	if (wakeCount < 0 || requeueCount < 0)
		return -LX_EINVAL;

	FutexKeyReference key, key2;
	key.Set((addr_t)address, isPrivate);
	key2.Set((addr_t)address2, isPrivate);
	int32 result = futex_requeue(key.Get(), (addr_t)address, key2.Get(),
		wakeCount,
		requeueCount, compare, value);
	return result < 0 ? lx_status(result) : result;
}



//! Applies a FUTEX_WAKE_OP operation to *address, atomically.
static status_t
apply_wake_op(uint64 address, uint32 encoded, uint32* _oldValue)
{
	uint32 op = (encoded >> 28) & 0xf;
	int32 oparg = ((int32)(encoded << 8)) >> 20;		// bits 12-23, signed
	if ((op & LX_FUTEX_OP_OPARG_SHIFT) != 0) {
		op &= ~(uint32)LX_FUTEX_OP_OPARG_SHIFT;
		oparg = (int32)(1u << (oparg & 31));
	}
	if (op > LX_FUTEX_OP_XOR)
		return B_NOT_SUPPORTED;

	for (int attempt = 0; attempt < 1000; attempt++) {
		uint32 oldValue;
		if (renguin_copy_in(&oldValue, address, sizeof(oldValue)) != B_OK)
			return B_BAD_ADDRESS;

		uint32 newValue;
		switch (op) {
			case LX_FUTEX_OP_SET:	newValue = (uint32)oparg; break;
			case LX_FUTEX_OP_ADD:	newValue = oldValue + (uint32)oparg; break;
			case LX_FUTEX_OP_OR:	newValue = oldValue | (uint32)oparg; break;
			case LX_FUTEX_OP_ANDN:	newValue = oldValue & ~(uint32)oparg; break;
			default:				newValue = oldValue ^ (uint32)oparg; break;
		}

		uint32 seen;
		status_t status = renguin_user_atomic_cmpxchg(address, oldValue,
			newValue, &seen);
		if (status != B_OK)
			return status;
		if (seen == oldValue) {
			*_oldValue = oldValue;
			return B_OK;
		}
	}
	return B_BUSY;
}


static bool
wake_op_compare(uint32 encoded, uint32 oldValue)
{
	uint32 cmp = (encoded >> 24) & 0xf;
	int32 cmparg = ((int32)(encoded << 20)) >> 20;		// bits 0-11, signed
	int32 value = (int32)oldValue;
	switch (cmp) {
		case LX_FUTEX_OP_CMP_EQ:	return value == cmparg;
		case LX_FUTEX_OP_CMP_NE:	return value != cmparg;
		case LX_FUTEX_OP_CMP_LT:	return value < cmparg;
		case LX_FUTEX_OP_CMP_LE:	return value <= cmparg;
		case LX_FUTEX_OP_CMP_GT:	return value > cmparg;
		case LX_FUTEX_OP_CMP_GE:	return value >= cmparg;
		default:					return false;
	}
}


struct wake_op_cookie {
	uint64		address;
	uint32		encoded;
};


//! Runs with both buckets locked (futex_wake_op()).
static status_t
wake_op_hook(void* data, bool* _wakeSecond)
{
	wake_op_cookie* cookie = (wake_op_cookie*)data;
	uint32 oldValue = 0;
	status_t status = apply_wake_op(cookie->address, cookie->encoded,
		&oldValue);
	if (status != B_OK)
		return status;
	*_wakeSecond = wake_op_compare(cookie->encoded, oldValue);
	return B_OK;
}


/*!	FUTEX_WAKE_OP: change *address2, wake waiters on address, and also on
	address2 if its old value passes the encoded comparison. glibc's
	condition variables used it before glibc 2.25.
*/
static int64
lx_futex_wake_op(bool isPrivate, uint64 address, uint64 address2,
	int32 wakeCount, int32 wakeCount2, uint32 encoded)
{
	int64 error = check_address(address2);
	if (error != 0)
		return error;

	uint32 cmp = (encoded >> 24) & 0xf;
	if (cmp > LX_FUTEX_OP_CMP_GE)
		return -LX_ENOSYS;

	FutexKeyReference key, key2;
	key.Set((addr_t)address, isPrivate);
	key2.Set((addr_t)address2, isPrivate);
	wake_op_cookie cookie = { address2, encoded };
	int32 result = futex_wake_op(key.Get(), key2.Get(), wakeCount, wakeCount2,
		wake_op_hook, &cookie);
	if (result >= 0)
		return result;
	if (result == B_NOT_SUPPORTED)
		return -LX_ENOSYS;
	if (result == B_BUSY)
		return -LX_EAGAIN;
	return -LX_EFAULT;
}


/*!	FUTEX_LOCK_PI, FUTEX_LOCK_PI2 and (with \a tryOnly) FUTEX_TRYLOCK_PI:
	takes the lock word for the calling thread (word = TID, keeping
	FUTEX_OWNER_DIED clear: a dead owner's lock is simply taken over), or,
	when it is held, sets FUTEX_WAITERS (so the owner's unlock comes to the
	kernel) and waits for the unlock.
*/
static int64
futex_lock_pi(bool isPrivate, uint64 address, uint64 userTimeout,
	bool realtime, bool tryOnly)
{
	FutexKeyReference key;
	key.Set((addr_t)address, isPrivate);

	uint32 flags = B_CAN_INTERRUPT;
	bigtime_t timeout = 0;
	if (!tryOnly) {
		// FUTEX_LOCK_PI's timeout is absolute, on CLOCK_REALTIME
		// (FUTEX_LOCK_PI2: CLOCK_MONOTONIC unless FUTEX_CLOCK_REALTIME)
		int64 error = get_timeout(userTimeout, true, realtime, &flags,
			&timeout);
		if (error != 0)
			return error;
	}

	uint32 tid = (uint32)renguin_self_tid(thread_get_current_thread())
		& LX_FUTEX_TID_MASK;	// R4: the namespace's number
	for (int attempt = 0; attempt < 100000; attempt++) {
		uint32 value;
		if (renguin_copy_in(&value, address, sizeof(value)) != B_OK)
			return -LX_EFAULT;
		uint32 owner = value & LX_FUTEX_TID_MASK;
		if (owner == tid)
			return -LX_EDEADLK;

		uint32 seen;
		if (owner == 0) {
			// free (or its owner died): take it, keeping the waiters bit
			uint32 newValue = tid | (value & LX_FUTEX_WAITERS);
			if (renguin_user_atomic_cmpxchg(address, value, newValue, &seen)
					!= B_OK) {
				return -LX_EFAULT;
			}
			if (seen == value)
				return 0;
			continue;
		}
		if (tryOnly)
			return -LX_EAGAIN;

		if ((value & LX_FUTEX_WAITERS) == 0) {
			if (renguin_user_atomic_cmpxchg(address, value,
					value | LX_FUTEX_WAITERS, &seen) != B_OK) {
				return -LX_EFAULT;
			}
			if (seen != value)
				continue;
			value |= LX_FUTEX_WAITERS;
		}

		// Wait while the word still says "held, with waiters"; the unlock
		// changes it and wakes every waiter, which then try again.
		int64 result = lx_futex_wait(*key.Get(), address, value, flags, timeout,
			LX_FUTEX_BITSET_MATCH_ANY);
		if (result == -LX_ETIMEDOUT || result == -LX_EINTR)
			return result;
		// 0 (woken) or EAGAIN (the word changed): try again
	}
	return -LX_EAGAIN;
}


/*!	FUTEX_UNLOCK_PI: the owner releases the lock word and wakes all its
	waiters (they compete again; the winner sets FUTEX_WAITERS again if
	others still wait, so no wake-up is lost).
*/
static int64
futex_unlock_pi(bool isPrivate, uint64 address)
{
	uint32 tid = (uint32)renguin_self_tid(thread_get_current_thread())
		& LX_FUTEX_TID_MASK;	// R4: the namespace's number
	for (int attempt = 0; attempt < 100000; attempt++) {
		uint32 value;
		if (renguin_copy_in(&value, address, sizeof(value)) != B_OK)
			return -LX_EFAULT;
		if ((value & LX_FUTEX_TID_MASK) != tid)
			return -LX_EPERM;
		uint32 seen;
		if (renguin_user_atomic_cmpxchg(address, value, 0, &seen) != B_OK)
			return -LX_EFAULT;
		if (seen != value)
			continue;
		if ((value & LX_FUTEX_WAITERS) != 0) {
			FutexKeyReference key;
			key.Set((addr_t)address, isPrivate);
			futex_wake(key.Get(), INT32_MAX, LX_FUTEX_BITSET_MATCH_ANY);
		}
		return 0;
	}
	return -LX_EAGAIN;
}


static void
log_unsupported(uint32 command)
{
	static team_id sLastTeam = -1;
	team_id team = thread_get_current_thread()->team->id;
	if (atomic_get_and_set(&sLastTeam, team) == team)
		return;
	dprintf("renguin: team %" B_PRId32 ": futex operation %" B_PRIu32
		" not supported\n", team, command);
}


/*!	futex(uaddr, op, val, timeout_or_val2, uaddr2, val3). */
int64
renguin_sys_futex(uint64 address, uint64 op, uint64 value, uint64 timeout,
	uint64 address2, uint64 value3)
{
	uint32 command = (uint32)op & LX_FUTEX_CMD_MASK;
	bool realtime = (op & LX_FUTEX_CLOCK_REALTIME) != 0;
	if (realtime && command != LX_FUTEX_WAIT
		&& command != LX_FUTEX_WAIT_BITSET && command != LX_FUTEX_LOCK_PI
		&& command != LX_FUTEX_LOCK_PI2) {
		return -LX_ENOSYS;
	}

	int64 error = check_address(address);
	if (error != 0)
		return error;

	bool isPrivate = (op & LX_FUTEX_PRIVATE_FLAG) != 0;

	switch (command) {
		case LX_FUTEX_WAIT:
		case LX_FUTEX_WAIT_BITSET:
		{
			bool bitsetOp = command == LX_FUTEX_WAIT_BITSET;
			uint32 flags;
			bigtime_t waitTimeout;
			error = get_timeout(timeout, bitsetOp, realtime, &flags,
				&waitTimeout);
			if (error != 0)
				return error;
			FutexKeyReference key;
			key.Set((addr_t)address, isPrivate);
			return lx_futex_wait(*key.Get(), address, (uint32)value, flags,
				waitTimeout, bitsetOp
					? (uint32)value3 : LX_FUTEX_BITSET_MATCH_ANY);
		}

		case LX_FUTEX_WAKE:
		case LX_FUTEX_WAKE_BITSET:
		{
			uint32 bitset = command == LX_FUTEX_WAKE_BITSET
				? (uint32)value3 : LX_FUTEX_BITSET_MATCH_ANY;
			if (bitset == 0)
				return -LX_EINVAL;
			FutexKeyReference key;
			key.Set((addr_t)address, isPrivate);
			return futex_wake(key.Get(), (int32)value, bitset);
		}

		case LX_FUTEX_REQUEUE:
		case LX_FUTEX_CMP_REQUEUE:
			// The requeue count travels in the timeout argument.
			return lx_futex_requeue(isPrivate, address, address2, (int32)value,
				(int32)timeout, command == LX_FUTEX_CMP_REQUEUE,
				(uint32)value3);

		case LX_FUTEX_WAKE_OP:
			return lx_futex_wake_op(isPrivate, address, address2, (int32)value,
				(int32)timeout, (uint32)value3);

		case LX_FUTEX_LOCK_PI:
			// always CLOCK_REALTIME
			return futex_lock_pi(isPrivate, address, timeout, true, false);
		case LX_FUTEX_LOCK_PI2:
			return futex_lock_pi(isPrivate, address, timeout, realtime, false);
		case LX_FUTEX_TRYLOCK_PI:
			return futex_lock_pi(isPrivate, address, 0, false, true);
		case LX_FUTEX_UNLOCK_PI:
			return futex_unlock_pi(isPrivate, address);

		case LX_FUTEX_FD:
		case LX_FUTEX_WAIT_REQUEUE_PI:
		case LX_FUTEX_CMP_REQUEUE_PI:
			log_unsupported(command);
			return -LX_ENOSYS;

		default:
			return -LX_ENOSYS;
	}
}
