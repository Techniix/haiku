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
 * kernel's read. It is now an area of the team that only the kernel may
 * access: B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA | B_KERNEL_AREA, no
 * user protection. Its pages are supervisor pages (no U/S bit), which
 * user_memcpy() reads and writes like any kernel memory, with or without
 * SMAP (stac/clac only lift SMAP's block on user pages); the program's
 * threads fault on them. B_KERNEL_AREA keeps the program's munmap(),
 * mmap(MAP_FIXED) and mprotect() off it (vm.cpp refuses them for user
 * callers). One area per thread, made the first time the thread needs
 * scratch space: 128 KiB, B_NO_LOCK and overcommitting, so only the pages
 * touched are committed; at a randomised address from 0x600000000000 up,
 * above Linux programs' PIE and brk region (0x55...) and below the top-down
 * mmap() region (0x7f...), so that a MAP_FIXED of a program's own range
 * never meets it. It goes when the thread's data goes (its exit, or the
 * team's); exec removes every area of the team, and a fork()ed child's
 * copies are removed in the fork hook (exec.cpp), so the child never shares
 * or keeps one.
 */


#include "renguin.h"

#include <string.h>

#include <KernelExport.h>

#include <arch/x86/arch_thread.h>
#include <arch/x86/64/iframe.h>
#include <kernel.h>
#include <vm/vm.h>


static const size_t kRedZoneSize = 128;
static const size_t kStackGuardSize = 4 * B_PAGE_SIZE;
	// Haiku's USER_STACK_GUARD_SIZE (headers/private/system/thread_defs.h)
static const size_t kMaxScratch = 64 * 1024;
static const size_t kScratchAreaSize = 128 * 1024;
static const addr_t kScratchAreaBase = 0x600000000000UL;
const char* const kRenguinScratchName = "renguin scratch";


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


/*!	The calling thread's scratch area (PR C), made the first time; 0 if
	there is none (no thread data, or no memory).
*/
static addr_t
scratch_area_top(void)
{
	Thread* thread = thread_get_current_thread();
	renguin_thread* data = renguin_current_thread_data(true);
	if (data == NULL)
		return 0;
	if (data->scratch_base == 0) {
		void* address = (void*)kScratchAreaBase;
		virtual_address_restrictions virtualRestrictions = {};
		virtualRestrictions.address = address;
		virtualRestrictions.address_specification
			= B_RANDOMIZED_BASE_ADDRESS;
		physical_address_restrictions physicalRestrictions = {};
		area_id area = vm_create_anonymous_area(thread->team->id,
			kRenguinScratchName, kScratchAreaSize, B_NO_LOCK,
			B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA | B_KERNEL_AREA
				| B_OVERCOMMITTING_AREA,
			0, 0, &virtualRestrictions, &physicalRestrictions, true,
			&address);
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
	scratch->next = scratch_area_top();
	scratch->limit = scratch->next != 0
		? scratch->next - kScratchAreaSize : 0;
}


//! The thread's scratch area goes with its data (threads.cpp)
void
renguin_scratch_free(renguin_thread* data)
{
	if (data->scratch_base == 0)
		return;
	vm_delete_area(data->scratch_team, data->scratch_area, true);
	data->scratch_base = 0;
	data->scratch_area = -1;
}


/*!	fork(): the child got a copy of every scratch area of the parent's
	threads (fork_team() copies all areas); they are removed, so that the
	child shares none and keeps none (its threads make their own).
*/
void
renguin_scratch_forked(Team* child, const addr_t* bases, int32 count)
{
	for (int32 i = 0; i < count; i++) {
		ssize_t cookie = 0;
		area_info info;
		while (_get_next_area_info(child->id, &cookie, &info, sizeof(info))
				== B_OK) {
			if ((addr_t)info.address == bases[i]
				&& strcmp(info.name, kRenguinScratchName) == 0) {
				vm_delete_area(child->id, info.area, true);
				break;
			}
		}
	}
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
