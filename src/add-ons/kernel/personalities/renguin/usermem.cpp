/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Access to the Linux program's memory.
 *
 * Haiku's user_memcpy() only rejects ranges that straddle the user/kernel
 * boundary; a pointer that lies entirely in kernel space is accepted. Haiku's
 * own _user_* syscalls therefore check IS_USER_ADDRESS() themselves before
 * calling it. Every Renguin handler that touches a pointer supplied by a Linux
 * program goes through renguin_copy_in()/renguin_copy_out(), which do the same
 * checks, so a program cannot read or write kernel memory through a syscall
 * argument. This is the job FreeBSD's copyin()/copyout() do in the
 * Linuxulator.
 *
 * Scratch space: many Haiku _user_* calls take pointers that must be in user
 * space (a size_t* for readlink, a struct for an ioctl, a translated path). The
 * kernel-side equivalents that take kernel buffers are mostly static in
 * vfs.cpp. Rather than add more exports to Haiku, Renguin places such data in
 * user space, where the _user_* calls read it with user_memcpy().
 *
 * PR C (security model section 6.4): that space was the calling thread's
 * user stack, below the red zone, where any other thread of the program
 * could rewrite a checked or translated value (a path inside a namespace
 * or a chroot(), a name below a directory) between Renguin's check and the
 * kernel's read. It is now an area per thread that only the kernel may
 * access: B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA | B_KERNEL_AREA, no user
 * protection. Its pages are supervisor pages (no U/S bit), which
 * user_memcpy() reads and writes like any kernel memory, with or without
 * SMAP (stac/clac only lift SMAP's block on user pages); the program's
 * threads fault on them. B_KERNEL_AREA keeps the program's munmap(),
 * mmap(MAP_FIXED), mprotect() and madvise() off it (vm.cpp refuses them
 * for user callers). 128 KiB, B_NO_LOCK and overcommitting, so only the
 * pages touched are committed.
 *
 * PR #101 review: the kernel itself could still write another thread's
 * area for the program, through any system call that takes a user buffer
 * (pread(), readlink(), recv(), a futex op): user_memcpy() checks only
 * USER_TOP, and the area's address is in /proc/self/maps. So every area
 * lies in one kernel-only window per team, reserved once (4 GiB, 32767
 * slots and one left empty), which the kernel's user copy functions refuse
 * (Team::kernel_only_base, vm.cpp), except within the calling thread's
 * permit: its own area, for the length of one system call (set here,
 * cleared by foreign_personality_syscall() when the call returns, and by
 * exec). The window is placed at a randomised address from 0x7a0000000000,
 * below Haiku's stack region (0x7f0000000000): inside the application
 * ranges ASan, TSan and MSan all leave to the program on x86_64, out of
 * their shadow and meta ranges. A thread's area goes back to the window
 * (deleted, its slot reserved again for the next thread) when the thread's
 * data goes; exec removes every area and the window; a fork()ed child's
 * copies are removed in the fork hook (exec.cpp), so the child shares and
 * keeps none, and makes a window of its own when it first needs one.
 */


#include "renguin.h"

#include <string.h>

#include <KernelExport.h>

#include <arch/x86/arch_thread.h>
#include <arch/x86/64/iframe.h>
#include <kernel.h>
#include <lock.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <vm/vm.h>


static const size_t kRedZoneSize = 128;
static const size_t kStackGuardSize = 4 * B_PAGE_SIZE;
	// Haiku's USER_STACK_GUARD_SIZE (headers/private/system/thread_defs.h)
static const size_t kMaxScratch = 64 * 1024;
static const size_t kScratchAreaSize = 128 * 1024;
static const size_t kScratchWindowSize = 4UL * 1024 * 1024 * 1024;
static const addr_t kScratchWindowBase = 0x7a0000000000UL;
static const int32 kScratchSlots = kScratchWindowSize / kScratchAreaSize - 1;
	// the last slot stays reserved, never an area: its last page is the
	// address renguin_syscall() puts in place of a program argument that
	// points into the window (renguin_scratch_window_poison())
const char* const kRenguinScratchName = "renguin scratch";

static mutex sScratchLock = MUTEX_INITIALIZER("renguin scratch");
	// guards the teams' windows and slot lists (taken before the VM's locks)


static inline bool
is_user_range(uint64 address, size_t size)
{
	if (size == 0)
		return true;
	if (address + size < address)
		return false;
	return IS_USER_ADDRESS((addr_t)address)
		&& IS_USER_ADDRESS((addr_t)(address + size - 1));
}


status_t
renguin_copy_in(void* to, uint64 userFrom, size_t size)
{
	if (!is_user_range(userFrom, size))
		return B_BAD_ADDRESS;
	if (user_memcpy(to, (const void*)(addr_t)userFrom, size) != B_OK)
		return B_BAD_ADDRESS;
	return B_OK;
}


/*!	Whether [\a address, \a address + \a size) touches the calling team's
	kernel-only window (the scratch areas, below; Team::kernel_only_base).
	The program never owns memory there, so no pointer it gives may point
	there (fix/scratch-window-hardening): the kernel's user copies refuse
	the window already, except within the calling thread's permit for its
	own area during a call that uses scratch space, and such a call must
	not write the program's bytes into its own scratch. renguin_syscall()
	replaces such arguments (renguin_scratch_window_poison()); nested
	pointers are checked where a program structure goes to the kernel.
*/
bool
renguin_in_scratch_window(uint64 address, uint64 size)
{
	const Team* team = thread_get_current_thread()->team;
	const addr_t base = team->kernel_only_base;
	if (base == 0)
		return false;
	uint64 end = address + (size != 0 ? size : 1);
	if (end < address)
		end = ~(uint64)0;
	if (address >= team->kernel_only_end || end <= base)
		return false;
	// R13b PR 3: the structures an i386 call's conversion made for the
	// x86-64 handler (ia32.cpp) point at each other, at the top of the
	// calling thread's own area; only the kernel wrote them, and only for
	// a call whose converter allows it (a msghdr's iovec array)
	const renguin_thread* data = renguin_current_thread_data(false);
	if (data != NULL && data->compat_nested_ok && data->scratch_base != 0
		&& data->compat_scratch_used != 0) {
		const uint64 top = data->scratch_base + kScratchAreaSize;
		if (address >= top - data->compat_scratch_used && end <= top)
			return false;
	}
	return true;
}


static addr_t scratch_window(Team* team);


/*!	PR #102 review, finding 1: the calling Linux team's window, reserved
	now if it has none yet (once per program: exec clears it). Called by
	renguin_syscall() before it rewrites the arguments: the window used to
	be reserved inside the first call that needed scratch space, after the
	arguments were looked at, so that call's pointers into the new window
	(predictable without ASLR) were not rewritten. False if there is no
	window (no team data, or no address space left).
*/
bool
renguin_scratch_window_ensure(void)
{
	Thread* thread = thread_get_current_thread();
	if (thread->team->kernel_only_base != 0)
		return true;
	if (renguin_current_team() == NULL)
		return false;
	// When the reservation fails (the address space has no 4 GiB range
	// left), every system call of the team comes back here and tries again
	// under the global lock: a cost only in that state, in which every
	// call that needs scratch space fails with EFAULT anyway.
	MutexLocker locker(sScratchLock);
	return scratch_window(thread->team) != 0;
}


/*!	An address of the calling team's window where Renguin never puts an
	area and the program cannot map anything (the last page of the last
	slot, which stays reserved): any copy to or from it fails (vm.cpp
	refuses the window outside the thread's own area), so a call given it
	fails with EFAULT, as with any address the program has no memory at.
*/
uint64
renguin_scratch_window_poison(void)
{
	return thread_get_current_thread()->team->kernel_only_end - B_PAGE_SIZE;
}


status_t
renguin_copy_out(uint64 userTo, const void* from, size_t size)
{
	if (!is_user_range(userTo, size))
		return B_BAD_ADDRESS;
	if (user_memcpy((void*)(addr_t)userTo, from, size) != B_OK)
		return B_BAD_ADDRESS;
	return B_OK;
}


ssize_t
renguin_copy_string_in(char* to, uint64 userFrom, size_t size)
{
	if (userFrom == 0 || !IS_USER_ADDRESS((addr_t)userFrom))
		return B_BAD_ADDRESS;
	ssize_t length = user_strlcpy(to, (const char*)(addr_t)userFrom, size);
	if (length < 0)
		return B_BAD_ADDRESS;
	if ((size_t)length >= size)
		return B_NAME_TOO_LONG;
	return length;
}


/*!	The team's kernel-only window (PR #101), reserved the first time; its
	base, or 0. sScratchLock must be held. Called only by
	renguin_scratch_window_ensure() (PR #102 review, round 2).
*/
static addr_t
scratch_window(Team* team)
{
	if (team->kernel_only_base != 0)
		return team->kernel_only_base;
	void* address = (void*)kScratchWindowBase;
	status_t status = vm_reserve_address_range(team->id, &address,
		B_RANDOMIZED_BASE_ADDRESS, kScratchWindowSize, 0);
	if (status != B_OK)
		return 0;
	// the end first: a reader that sees the base sees the end (vm.cpp reads
	// them without a lock)
	team->kernel_only_end = (addr_t)address + kScratchWindowSize;
	memory_write_barrier();
	team->kernel_only_base = (addr_t)address;
	return (addr_t)address;
}


/*!	A free slot of the window: one an earlier thread gave back, or the next
	one never used; 0 if none is left. sScratchLock must be held.
*/
static addr_t
scratch_slot(renguin_team* teamData, addr_t window)
{
	if (teamData->scratch_free_count > 0)
		return teamData->scratch_free_slots[--teamData->scratch_free_count];
	if (teamData->scratch_next_slot >= kScratchSlots)
		return 0;
	return window + (addr_t)teamData->scratch_next_slot++ * kScratchAreaSize;
}


/*!	The calling thread's scratch area (PR C), made the first time in a slot
	of the team's window (PR #101); 0 if there is none (no thread data, or no
	memory). Sets the thread's permit for it: the current system call may
	copy to and from it.
*/
static addr_t
scratch_area_top(void)
{
	Thread* thread = thread_get_current_thread();
	renguin_thread* data = renguin_current_thread_data(true);
	renguin_team* teamData = renguin_current_team();
	if (data == NULL || teamData == NULL)
		return 0;
	if (data->scratch_base == 0) {
		MutexLocker locker(sScratchLock);
		// PR #102 review, round 2: only renguin_scratch_window_ensure()
		// makes the window, before renguin_syscall() rewrites the
		// arguments. Made here, mid-call (after an ensure that failed and a
		// sibling thread freeing address space), it would lie at a
		// predictable base after the arguments were looked at. No window:
		// no scratch space, and the call fails with EFAULT.
		addr_t window = thread->team->kernel_only_base;
		area_id area = B_NO_MEMORY;
		void* address = NULL;
		// a slot the program has taken (_kern_unreserve_address_range()
		// and a mapping of its own) is skipped, a few times at most
		for (int32 tries = 0; window != 0 && area < 0 && tries < 8;
				tries++) {
			addr_t slot = scratch_slot(teamData, window);
			if (slot == 0)
				break;
			address = (void*)slot;
			virtual_address_restrictions virtualRestrictions = {};
			virtualRestrictions.address = address;
			virtualRestrictions.address_specification = B_EXACT_ADDRESS;
			physical_address_restrictions physicalRestrictions = {};
			area = vm_create_anonymous_area(thread->team->id,
				kRenguinScratchName, kScratchAreaSize, B_NO_LOCK,
				B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA | B_KERNEL_AREA
					| B_OVERCOMMITTING_AREA,
				0, 0, &virtualRestrictions, &physicalRestrictions, true,
				&address);
		}
		if (area < 0) {
			static int32 sLogged = 0;
			if (atomic_add(&sLogged, 1) < 4) {
				dprintf("renguin: no scratch area for thread %" B_PRId32
					": %s\n", thread->id, strerror(area));
			}
			return 0;
		}
		data->scratch_area = area;
		data->scratch_team = thread->team->id;
		data->scratch_base = (addr_t)address;
	}
	thread->kernel_only_permit_end = data->scratch_base + kScratchAreaSize;
	thread->kernel_only_permit_base = data->scratch_base;
	return data->scratch_base + kScratchAreaSize;
}


/*!	The lowest address stack scratch space may use (native teams only):
	inside the memory area the stack pointer is in, above the guard pages at
	its bottom.
*/
static addr_t
stack_scratch_limit(addr_t stackPointer)
{
	area_id area = area_for((void*)stackPointer);
	area_info info;
	if (area < 0 || get_area_info(area, &info) != B_OK)
		return (addr_t)-1;
	addr_t base = (addr_t)info.address;
	addr_t limit = base + kStackGuardSize;
	return limit < base ? (addr_t)-1 : limit;
}


void
renguin_scratch_init(renguin_scratch* scratch)
{
	if (renguin_current_team() == NULL) {
		// A native team using Renguin's /proc (renguin_native_proc_open()):
		// it is confined by nothing Renguin checks, so its own stack serves,
		// as before PR C.
		iframe* frame = x86_get_user_iframe();
		scratch->next = frame != NULL
			? (addr_t)frame->user_sp - kRedZoneSize : 0;
		scratch->limit = scratch->next != 0
			? stack_scratch_limit(scratch->next) : 0;
		return;
	}
	addr_t top = scratch_area_top();
	scratch->next = top;
	scratch->limit = top != 0 ? top - kScratchAreaSize : 0;
	// R13b PR 3: an i386 call's converted structures (ia32.cpp) lie at the
	// top; the handler's own scratch space goes below them
	renguin_thread* data = renguin_current_thread_data(false);
	if (top != 0 && data != NULL)
		scratch->next = top - data->compat_scratch_used;
}


/*!	R13b PR 3: \a size bytes (16-byte aligned) at the top of the calling
	thread's scratch area for an i386 call's converted structures
	(ia32.cpp), below those it holds already. They stay until the thread's
	next system call (renguin_syscall() and renguin_syscall32() reset the
	count); renguin_scratch_init() starts below them. At most half the
	area; returns 0 when there is no room or no area.
*/
uint64
renguin_compat_scratch(size_t size)
{
	renguin_thread* data = renguin_current_thread_data(false);
	if (data == NULL || renguin_current_team() == NULL
		|| size > kScratchAreaSize / 2) {
		return 0;
	}
	addr_t top = scratch_area_top();
	if (top == 0)
		return 0;
	size_t used = ROUNDUP(data->compat_scratch_used + size, 16);
	if (used > kScratchAreaSize / 2)
		return 0;
	data->compat_scratch_used = used;
	return top - used;
}


/*!	The thread's scratch area goes with its data (threads.cpp). With
	\a reuse (a thread's exit; its team lives on) its slot is reserved again
	and kept for the team's next thread; otherwise (the team's data goes:
	its end, or exec, which has removed the areas already) only the area
	goes.
*/
void
renguin_scratch_free(renguin_team* teamData, renguin_thread* data, bool reuse)
{
	if (data->scratch_base == 0)
		return;
	MutexLocker locker(sScratchLock);
	if (vm_delete_area(data->scratch_team, data->scratch_area, true) == B_OK
		&& reuse) {
		void* address = (void*)data->scratch_base;
		if (vm_reserve_address_range(data->scratch_team, &address,
				B_EXACT_ADDRESS, kScratchAreaSize, 0) == B_OK) {
			if (teamData->scratch_free_count
					== teamData->scratch_free_capacity) {
				int32 capacity = teamData->scratch_free_capacity > 0
					? teamData->scratch_free_capacity * 2 : 16;
				addr_t* slots = (addr_t*)realloc(
					teamData->scratch_free_slots, capacity * sizeof(addr_t));
				if (slots != NULL) {
					teamData->scratch_free_slots = slots;
					teamData->scratch_free_capacity = capacity;
				}
			}
			// with no memory for the list the slot stays reserved, unused
			if (teamData->scratch_free_count
					< teamData->scratch_free_capacity) {
				teamData->scratch_free_slots[teamData->scratch_free_count++]
					= data->scratch_base;
			}
		}
	}
	data->scratch_base = 0;
	data->scratch_area = -1;
}


/*!	fork(): fork_team() copied every area, the parent's threads' scratch
	areas too (reservations are not copied). One pass over the child's areas
	removes every kernel-only area of that name, so that the child shares
	none and keeps none; the child starts with no window and no slots (its
	team data was copied from the parent's) and reserves a window of its own
	when it first needs one.
*/
void
renguin_scratch_forked(Team* child, renguin_team* childData)
{
	childData->scratch_free_slots = NULL;
	childData->scratch_free_count = 0;
	childData->scratch_free_capacity = 0;
	childData->scratch_next_slot = 0;

	ssize_t cookie = 0;
	area_info info;
	while (_get_next_area_info(child->id, &cookie, &info, sizeof(info))
			== B_OK) {
		if ((info.protection & B_KERNEL_AREA) != 0
			&& strcmp(info.name, kRenguinScratchName) == 0) {
			vm_delete_area(child->id, info.area, true);
		}
	}
}


//! The team's data goes: its list of free slots
void
renguin_scratch_team_free(renguin_team* teamData)
{
	free(teamData->scratch_free_slots);
	teamData->scratch_free_slots = NULL;
	teamData->scratch_free_count = 0;
	teamData->scratch_free_capacity = 0;
}


uint64
renguin_scratch_alloc(renguin_scratch* scratch, size_t size)
{
	if (scratch->next == 0 || size > kMaxScratch)
		return 0;

	addr_t address = (scratch->next - size) & ~(addr_t)15;
	if (!is_user_range(address, size) || address > scratch->next)
		return 0;
	if (address < scratch->limit)
		return 0;

	scratch->next = address;
	return address;
}


uint64
renguin_scratch_put(renguin_scratch* scratch, const void* data, size_t size)
{
	uint64 address = renguin_scratch_alloc(scratch, size);
	if (address == 0)
		return 0;
	if (user_memcpy((void*)(addr_t)address, data, size) != B_OK)
		return 0;
	return address;
}


/*!	Compare-and-swap on a 32-bit word of the Linux program's memory, for
	futexes. Done by the kernel (see foreign_personality.cpp): a module cannot
	open up user memory itself.
*/
status_t
renguin_user_atomic_cmpxchg(uint64 address, uint32 expected, uint32 newValue,
	uint32* _oldValue)
{
	int32 oldValue;
	status_t status = foreign_personality_user_atomic_test_and_set(
		(int32*)(addr_t)address, (int32)newValue, (int32)expected, &oldValue);
	if (status != B_OK)
		return status;
	*_oldValue = (uint32)oldValue;
	return B_OK;
}
