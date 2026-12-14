/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * Linux memory-management system calls: brk, mmap, munmap, mprotect, mremap,
 * msync, madvise.
 *
 * mmap translates Linux flags and protections the way Haiku's own POSIX mmap
 * does (src/system/libroot/posix/sys/mman.cpp), but calls the kernel-side VM
 * functions directly: Haiku's _user_map_file() insists that its name and
 * address arguments are user pointers. Anonymous mappings go through
 * vm_create_anonymous_area() with kernel = false, i.e. with the same checks a
 * Haiku program gets. File mappings use vm_map_file(), which looks the FD up
 * in the kernel's I/O context, so the program's FD is first duplicated into
 * the kernel context with dup_foreign_fd() and closed afterwards.
 *
 * brk maintains a single anonymous area for the program break, since Haiku has
 * no brk syscall of its own (libroot emulates brk() in userland). Compare
 * FreeBSD's linux_brk() in sys/compat/linux/linux_misc.c, which wraps the
 * native obreak.
 *
 * R16 PR 4: an i386 team's unhinted mappings grow top-down below its stack,
 * as Linux's default layout places them (arch_get_unmapped_area_topdown(),
 * mmap_base() 128 MiB below the stack top with 8 random bits for compat
 * tasks); FreeBSD's vm_map_find() with its "find space" search from the top
 * is the model for the walk (BSD-2-Clause; no code taken). Wine's
 * wine-preloader and ntdll need 0x00110000-0x68000000 and
 * 0x7f000000-0x82000000 free, where the bottom-up search from 1 GiB put
 * them (i386.wine_layout).
 */


#include "renguin.h"
#include "linux_defs.h"

#include <KernelExport.h>
#include <OS.h>

#include <fs/fd.h>
#include <kernel.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>
#include <vm/vm.h>
#include <vm/VMAddressSpace.h>
#include <vm/VMArea.h>

#include <syscalls.h>
#include <vm_defs.h>

#include <sys/mman.h>


static const char* const kMmapAreaName = "linux mmap";
static const char* const kHeapAreaName = "linux heap";
// R16 PR 4: an i386 team's top-down search ends here; below it, the
// bottom-up search from its mmap32_base takes over (Linux falls back to
// the bottom-up search too)
static const addr_t kI386MmapFloor = 0x00110000;


static uint32
protection_to_haiku(uint64 prot)
{
	uint32 result = 0;
	if ((prot & LX_PROT_READ) != 0)
		result |= B_READ_AREA;
	if ((prot & LX_PROT_WRITE) != 0)
		result |= B_WRITE_AREA;
	if ((prot & LX_PROT_EXEC) != 0)
		result |= B_EXECUTE_AREA;
	return result;
}


static inline bool
is_user_range(addr_t address, size_t size)
{
	return size > 0 && address + size > address && IS_USER_ADDRESS(address)
		&& IS_USER_ADDRESS(address + size - 1);
}


/*!	R16 PR 4: the highest free range of \a size bytes below \a top and at
	or above \a floor in \a team's address space, or 0 if there is none
	(Linux's unmapped_area_topdown()). Walks down from \a top through the
	areas, by the closest one starting below each candidate's end; the
	kernel-only window (usermem.cpp) counts as taken. The range was free
	when it was looked at: the caller maps at it exactly
	(B_EXACT_ADDRESS without unmapping) and looks again if another thread
	took it in between.
*/
addr_t
renguin_find_free_topdown(team_id team, addr_t top, addr_t floor, size_t size)
{
	if (size == 0 || top <= floor || top - floor < size)
		return 0;
	VMAddressSpace* addressSpace = VMAddressSpace::Get(team);
	if (addressSpace == NULL)
		return 0;
	addressSpace->ReadLock();
	addr_t end = ROUNDDOWN(top, B_PAGE_SIZE);
	addr_t result = 0;
	while (end >= floor + size) {
		const addr_t start = end - size;
		// the area with the highest base below the candidate's end
		VMArea* area = addressSpace->FindClosestArea(end - 1, true);
		if (area != NULL && area->Base() + area->Size() > start) {
			end = area->Base();
			continue;
		}
		if (renguin_in_scratch_window(start, size)) {
			end = ROUNDDOWN(thread_get_current_thread()->team
				->kernel_only_base, B_PAGE_SIZE);
			continue;
		}
		result = start;
		break;
	}
	addressSpace->ReadUnlock();
	addressSpace->Put();
	return result;
}


/*!	batch 20: the heap area whose last page is the one below \a top, or
	-1: none (\a top is \a start, the page is unmapped, or another mapping
	holds it). Only an area brk() made counts: another one is never grown.
*/
static area_id
heap_area_at_top(addr_t top, addr_t start)
{
	if (top <= start)
		return -1;
	area_id area = _user_area_for((void*)(top - 1));
	area_info info;
	if (area < 0 || get_area_info(area, &info) != B_OK
		|| (addr_t)info.address + info.size != top
		|| strcmp(info.name, kHeapAreaName) != 0) {
		return -1;
	}
	return area;
}


int64
renguin_sys_brk(uint64 addr)
{
	renguin_team* data = renguin_current_team();
	if (data == NULL)
		return 0;

	// Linux brk() returns the current break on failure or a query, never an
	// errno. Unlike the pages behind it, the break itself is not page
	// aligned: glibc's static TLS setup asks for brk + 0xd00 and expects
	// exactly that back.
	// Threads share the break (glibc's malloc serializes its own calls, but
	// nothing else has to).
	MutexLocker locker(data->lock);

	if (addr == 0 || addr < data->brk_start)
		return data->brk_current;

	addr_t newMappedEnd = ROUNDUP((addr_t)addr, B_PAGE_SIZE);
	if (newMappedEnd < addr || !IS_USER_ADDRESS(newMappedEnd - 1))
		return data->brk_current;
	// R13b: an i386 program's break stays below its top
	if (data->ia32 && newMappedEnd > RENGUIN_I386_TOP)
		return data->brk_current;

	team_id team = thread_get_current_thread()->team->id;

	// batch 20 (LTP brk01): as in Linux, the break is an address and the
	// heap is whatever brk() mapped below it, not one area. A program may
	// map over part of it (musl's malloc puts a PROT_NONE page there with
	// MAP_FIXED), which cuts Haiku's heap area. Growth maps the pages from
	// the old end up (do_brk_flags()); shrinking unmaps the pages above the
	// new end, whatever is mapped there (do_vmi_munmap()). brk_area is
	// only the heap area that ends at brk_mapped_end, grown in place when
	// it can be; -1 when the top page is not one.

	// After fork() the child's areas have new IDs: find the one at the top
	// of the break. Another thread of the parent may have moved the break
	// while fork() was copying the areas: trust the area we got.
	if (data->brk_area == RENGUIN_BRK_AREA_LOOKUP) {
		data->brk_area = heap_area_at_top(data->brk_mapped_end,
			data->brk_start);
		area_info info;
		if (data->brk_area >= 0
			&& get_area_info(data->brk_area, &info) == B_OK) {
			data->brk_mapped_end = (addr_t)info.address + info.size;
			if (data->brk_current > data->brk_mapped_end)
				data->brk_current = data->brk_mapped_end;
		}
	}

	// PR #102 review, finding 4: the heap does not grow into the team's
	// kernel-only window (an area may grow into a reservation): the old
	// break stays, as when another mapping is in the way
	if (newMappedEnd > data->brk_mapped_end
		&& renguin_in_scratch_window(data->brk_mapped_end,
			newMappedEnd - data->brk_mapped_end)) {
		return data->brk_current;
	}

	if (newMappedEnd < data->brk_mapped_end) {
		// Shrink: the pages above the new end go, whichever areas hold
		// them; the heap area at the top is looked up again.
		if (_user_unmap_memory((void*)newMappedEnd,
				data->brk_mapped_end - newMappedEnd) != B_OK) {
			return data->brk_current;
		}
		data->brk_area = heap_area_at_top(newMappedEnd, data->brk_start);
	} else if (newMappedEnd > data->brk_mapped_end) {
		// Grow in place when the heap area is at the top; otherwise (first
		// growth, or the top page is another mapping now) a new heap area
		// right above. This fails if another mapping is in the way; Linux
		// returns the old break then, and libc falls back to mmap.
		bool grown = false;
		if (data->brk_area >= 0) {
			area_info info;
			if (get_area_info(data->brk_area, &info) == B_OK
				&& (addr_t)info.address + info.size == data->brk_mapped_end
				&& _user_resize_area(data->brk_area,
					newMappedEnd - (addr_t)info.address) == B_OK) {
				grown = true;
			}
		}
		if (!grown) {
			void* address = (void*)data->brk_mapped_end;
			virtual_address_restrictions virtualRestrictions = {};
			virtualRestrictions.address = address;
			virtualRestrictions.address_specification = B_EXACT_ADDRESS;
			physical_address_restrictions physicalRestrictions = {};
			area_id area = vm_create_anonymous_area(team, kHeapAreaName,
				newMappedEnd - data->brk_mapped_end, B_NO_LOCK,
				B_READ_AREA | B_WRITE_AREA | B_OVERCOMMITTING_AREA, 0, 0,
				&virtualRestrictions, &physicalRestrictions, false, &address);
			if (area < 0)
				return data->brk_current;
			data->brk_area = area;
		}
	}

	data->brk_mapped_end = newMappedEnd;
	data->brk_current = addr;
	return data->brk_current;
}


int64
renguin_sys_mmap(uint64 addr, uint64 length, uint64 prot, uint64 flags,
	int64 fd, int64 offset)
{
	if (length == 0 || (offset % B_PAGE_SIZE) != 0)
		return -LX_EINVAL;
	if ((prot & ~(uint64)(LX_PROT_READ | LX_PROT_WRITE | LX_PROT_EXEC
			| LX_PROT_GROWSDOWN | LX_PROT_GROWSUP)) != 0) {
		return -LX_EINVAL;
	}

	size_t size = PAGE_ALIGN((size_t)length);
	if (size < length)
		return -LX_ENOMEM;

	bool shared;
	switch (flags & LX_MAP_TYPE) {
		case LX_MAP_SHARED:
		case LX_MAP_SHARED_VALIDATE:
			shared = true;
			break;
		case LX_MAP_PRIVATE:
			shared = false;
			break;
		default:
			return -LX_EINVAL;
	}
	bool anonymous = (flags & LX_MAP_ANONYMOUS) != 0;
	if (!anonymous && fd < 0)
		return -LX_EBADF;
	// R3a: a file opened through a noexec mount is not mapped executable
	// (Linux's do_mmap(): path_noexec() gives EPERM)
	// (a first answer; the mapping's own is from its kernel descriptor
	// below: PR #108 review, third round)
	bool noexec = !anonymous
		&& (renguin_fd_mount_flags((int)fd) & RENGUIN_MNT_NOEXEC) != 0;
	if (noexec && (prot & LX_PROT_EXEC) != 0)
		return -LX_EPERM;

	// Address placement.
	// R13b: an i386 program's mappings lie below RENGUIN_I386_TOP, by its
	// image's class (renguin_team::ia32), never by personality()
	renguin_team* teamData = renguin_current_team();
	const bool ia32 = teamData != NULL && teamData->ia32;
	if (ia32 && (size > RENGUIN_I386_TOP
		|| ((flags & (LX_MAP_FIXED | LX_MAP_FIXED_NOREPLACE)) != 0
			&& (addr > RENGUIN_I386_TOP || addr + size > RENGUIN_I386_TOP)))) {
		return -LX_ENOMEM;
	}
	// where a mapping without a usable hint goes: anywhere for a 64-bit
	// program; for an i386 one (R16 PR 4) the highest free range below
	// the team's mmap32_top (top-down, as Linux), and only when nothing
	// is free there any more, the lowest free range from its mmap32_base
	// (1 GiB, i386 ASLR) up (checked against the top below)
	void* const anyAddress = ia32 ? (void*)(teamData->mmap32_base != 0
		? teamData->mmap32_base : (addr_t)0x40000000) : NULL;
	const uint32 anySpec = ia32 ? B_BASE_ADDRESS : B_RANDOMIZED_ANY_ADDRESS;
	const addr_t topDown = ia32 ? teamData->mmap32_top : 0;
	bool fixed = (flags & LX_MAP_FIXED) != 0;
	bool noReplace = !fixed && (flags & LX_MAP_FIXED_NOREPLACE) != 0;
	uint32 addressSpec;
	void* address = (void*)(addr_t)addr;
	if (fixed || noReplace) {
		if ((addr % B_PAGE_SIZE) != 0)
			return -LX_EINVAL;
		if (!is_user_range((addr_t)addr, size))
			return -LX_ENOMEM;
		// fix/scratch-window-hardening: the kernel-only window is reserved,
		// and a mapping at an exact address may land in a reservation; the
		// program has no memory there (ENOMEM, as for a range outside its
		// address space)
		if (renguin_in_scratch_window(addr, size))
			return -LX_ENOMEM;
		addressSpec = B_EXACT_ADDRESS;
	} else if (addr != 0 && is_user_range(ROUNDDOWN((addr_t)addr, B_PAGE_SIZE),
			size)) {
		// A hint. Linux treats it loosely; B_BASE_ADDRESS means "at or
		// above", and we retry anywhere if that fails. R16 PR 4: an i386
		// program's hint is taken only where the range is free, as on
		// Linux; otherwise the mapping goes where an unhinted one would
		// (Wine's reservations would otherwise pull it in above the hint).
		address = (void*)ROUNDDOWN((addr_t)addr, B_PAGE_SIZE);
		addressSpec = ia32 && topDown != 0 ? B_EXACT_ADDRESS : B_BASE_ADDRESS;
		if (ia32 && topDown != 0
			&& ((addr_t)address + size > RENGUIN_I386_TOP
				|| renguin_in_scratch_window((addr_t)address, size))) {
			address = NULL;
			addressSpec = B_ANY_ADDRESS;
		}
	} else {
		address = NULL;
		addressSpec = B_ANY_ADDRESS;
	}
	// (B_ANY_ADDRESS here: no usable hint, placed below)

	uint32 protection = protection_to_haiku(prot);
	// Linux overcommits: programs reserve large ranges (ld.so, thread stacks,
	// language runtimes) and touch little of them. Commit on use, as Linux
	// does, for private and inaccessible mappings.
	if ((flags & LX_MAP_NORESERVE) != 0 || (!shared && anonymous)
		|| protection == 0) {
		protection |= B_OVERCOMMITTING_AREA;
	}

	team_id team = thread_get_current_thread()->team->id;
	area_id area;

	// map(): the mapping at \a at by \a spec, its address in \a address
	int kernelFD = -1;
	auto map = [&](void* at, uint32 spec) -> area_id {
		address = at;
		if (anonymous) {
			uint32 areaFlags = fixed ? CREATE_AREA_UNMAP_ADDRESS_RANGE : 0;
			virtual_address_restrictions virtualRestrictions = {};
			virtualRestrictions.address = at;
			virtualRestrictions.address_specification = spec;
			physical_address_restrictions physicalRestrictions = {};
			return vm_create_anonymous_area(team, kMmapAreaName, size,
				B_NO_LOCK, protection, areaFlags, 0, &virtualRestrictions,
				&physicalRestrictions, false, &address);
		}
		uint32 mapping = shared ? REGION_NO_PRIVATE_MAP : REGION_PRIVATE_MAP;
		// R3b: a noexec file's mapping may not become executable later
		// either, by mprotect() (EACCES, Linux's VM_MAYEXEC); the area is
		// created so (security review: not changed after it is published,
		// when another thread's mprotect() could come first)
		area_id (*mapFile)(team_id, const char*, void**, uint32, addr_t,
			uint32, uint32, bool, int, off_t)
			= noexec ? vm_map_file_deny_execute : vm_map_file;
		return mapFile(team, kMmapAreaName, &address, spec, size, protection,
			mapping, false, kernelFD, offset);
	};
	// anywhere(): where a mapping without a usable hint goes
	auto anywhere = [&]() -> area_id {
		area_id result = B_NO_MEMORY;
		// R16 PR 4: top-down for an i386 program; another thread may take
		// the range between the look and the mapping (B_EXACT_ADDRESS
		// fails then, it never replaces): look again, a few times
		for (int attempt = 0; topDown != 0 && attempt < 4; attempt++) {
			addr_t slot = renguin_find_free_topdown(team, topDown,
				kI386MmapFloor, size);
			if (slot == 0)
				break;
			result = map((void*)slot, B_EXACT_ADDRESS);
			if (result >= 0)
				return result;
		}
		return map(anyAddress, anySpec);
	};

	if (anonymous) {
		if (shared)
			protection |= B_SHARED_AREA;
	} else {
		// vm_map_file() works on kernel FDs (it is the kernel's own entry
		// point), so give the kernel its own reference to the open file.
		kernelFD = dup_foreign_fd(team, (int)fd, true);
		if (kernelFD < 0)
			return -LX_EBADF;
		// PR #108 review, third round: noexec of the description that is
		// mapped (a sibling thread can dup2() another onto the number
		// after the first look)
		noexec = (renguin_fd_mount_flags(kernelFD, true)
			& RENGUIN_MNT_NOEXEC) != 0;
		if (noexec && (prot & LX_PROT_EXEC) != 0) {
			_kern_close(kernelFD);
			return -LX_EPERM;
		}

		// MAP_FIXED replaces what is there. Unmap with the program's own
		// rights first, so that it cannot replace kernel-protected areas;
		// vm_map_file()'s own unmapping runs with kernel rights.
		if (fixed) {
			status_t status = _user_unmap_memory(address, size);
			if (status != B_OK) {
				_kern_close(kernelFD);
				return renguin_encode(status);
			}
		}
	}

	if (addressSpec == B_ANY_ADDRESS)
		area = anywhere();
	else {
		void* const wanted = address;
		area = map(wanted, addressSpec);
		// a hint that cannot be had: anywhere
		if (area < 0 && !fixed && !noReplace)
			area = anywhere();
	}
	if (kernelFD >= 0)
		_kern_close(kernelFD);

	if (area < 0) {
		if (noReplace)
			return -LX_EEXIST;
		return renguin_encode(area);
	}
	// R13b: an i386 program has no memory at or above its top
	if (ia32 && (addr_t)address + size > RENGUIN_I386_TOP) {
		vm_delete_area(team, area, true);
		return -LX_ENOMEM;
	}

	return (int64)(addr_t)address;
}


int64
renguin_sys_munmap(uint64 addr, uint64 length)
{
	if (length == 0 || (addr % B_PAGE_SIZE) != 0)
		return -LX_EINVAL;
	size_t size = PAGE_ALIGN((size_t)length);
	if (!is_user_range((addr_t)addr, size))
		return -LX_EINVAL;

	return renguin_encode(_user_unmap_memory((void*)(addr_t)addr, size));
}


int64
renguin_sys_mprotect(uint64 addr, uint64 length, uint64 prot)
{
	if ((addr % B_PAGE_SIZE) != 0)
		return -LX_EINVAL;
	if (length == 0)
		return 0;
	// PROT_GROWSDOWN/UP: Haiku stacks do not grow; ignore the flags.
	if ((prot & ~(uint64)(LX_PROT_READ | LX_PROT_WRITE | LX_PROT_EXEC
			| LX_PROT_GROWSDOWN | LX_PROT_GROWSUP)) != 0) {
		return -LX_EINVAL;
	}

	status_t status = _user_set_memory_protection((void*)(addr_t)addr,
		(size_t)length, protection_to_haiku(prot));
	if (status == B_NO_MEMORY)
		return -LX_ENOMEM;		// part of the range is not mapped
	if (status == B_NOT_ALLOWED)
		return -LX_EACCES;
	return renguin_encode(status);
}


//! Whether [address, address + size) is mapped, in one or more areas.
static bool
range_is_mapped(addr_t address, size_t size)
{
	addr_t end = address + size;
	if (end < address)
		return false;
	while (address < end) {
		area_id area = area_for((void*)address);
		area_info info;
		if (area < 0 || get_area_info(area, &info) != B_OK)
			return false;
		addr_t areaEnd = (addr_t)info.address + info.size;
		if (areaEnd <= address)
			return false;
		address = areaEnd;
	}
	return true;
}


/*!	mremap: only shrinking in place, as in FreeBSD's linux_mremap(). glibc's
	realloc() falls back to allocate-copy-free when growing fails.
	As on Linux, an old range that is not mapped gives EFAULT, not ENOMEM:
	musl's pthread_getattr_np() finds the main thread's stack size by
	growing one page after another below the stack until mremap() fails
	with something else than ENOMEM. With ENOMEM for everything it walked
	down the whole address space (Chromium's renderer hung there, with its
	main thread busy and no connection to the browser after 15 seconds).
*/
int64
renguin_sys_mremap(uint64 oldAddr, uint64 oldSize, uint64 newSize,
	uint64 flags, uint64 newAddr)
{
	(void)newAddr;
	if ((oldAddr % B_PAGE_SIZE) != 0
		|| (flags & ~(uint64)(LX_MREMAP_MAYMOVE | LX_MREMAP_FIXED)) != 0) {
		return -LX_EINVAL;
	}
	if ((flags & LX_MREMAP_FIXED) != 0)
		return -LX_EINVAL;

	oldSize = PAGE_ALIGN(oldSize);
	newSize = PAGE_ALIGN(newSize);
	if (newSize == 0)
		return -LX_EINVAL;
	if (!IS_USER_ADDRESS((addr_t)oldAddr)
		|| !range_is_mapped((addr_t)oldAddr,
			oldSize != 0 ? (size_t)oldSize : B_PAGE_SIZE)) {
		return -LX_EFAULT;
	}

	if (newSize < oldSize) {
		status_t status = _user_unmap_memory(
			(void*)(addr_t)(oldAddr + newSize), oldSize - newSize);
		if (status != B_OK)
			return renguin_encode(status);
		return oldAddr;
	}
	if (newSize == oldSize)
		return oldAddr;

	return -LX_ENOMEM;
}


int64
renguin_sys_msync(uint64 addr, uint64 length, uint64 flags)
{
	if ((addr % B_PAGE_SIZE) != 0)
		return -LX_EINVAL;
	if ((flags & ~(uint64)(LX_MS_ASYNC | LX_MS_INVALIDATE | LX_MS_SYNC)) != 0
		|| ((flags & LX_MS_ASYNC) != 0 && (flags & LX_MS_SYNC) != 0)) {
		return -LX_EINVAL;
	}
	if (length == 0)
		return 0;

	uint32 haikuFlags = 0;
	if ((flags & LX_MS_ASYNC) != 0)
		haikuFlags |= MS_ASYNC;
	if ((flags & LX_MS_SYNC) != 0)
		haikuFlags |= MS_SYNC;
	if ((flags & LX_MS_INVALIDATE) != 0)
		haikuFlags |= MS_INVALIDATE;
	if (haikuFlags == 0)
		haikuFlags = MS_ASYNC;

	status_t status = _user_sync_memory((void*)(addr_t)addr,
		PAGE_ALIGN((size_t)length), haikuFlags);
	if (status == B_NO_MEMORY)
		return -LX_ENOMEM;
	return renguin_encode(status);
}


/*!	Batch 11: mincore(). Chromium's memory dumps call it for every
	mapping (a flood of "CountResidentBytes: Function not implemented" on
	the maintainer's machine). Haiku keeps no per-page residency a program
	could ask for, so every page of a mapped range is reported resident;
	a range with an unmapped page is ENOMEM, as on Linux.
*/
int64
renguin_sys_mincore(uint64 addr, uint64 length, uint64 vector)
{
	if ((addr % B_PAGE_SIZE) != 0)
		return -LX_EINVAL;
	if (length == 0)
		return 0;
	uint64 pages = (length + B_PAGE_SIZE - 1) / B_PAGE_SIZE;
	if (addr + pages * B_PAGE_SIZE < addr)
		return -LX_ENOMEM;
	// every page must lie in an area of the team
	for (uint64 page = 0; page < pages;) {
		area_id area = _user_area_for((void*)(addr_t)(addr + page * B_PAGE_SIZE));
		if (area < 0)
			return -LX_ENOMEM;
		area_info info;
		if (get_area_info(area, &info) != B_OK)
			return -LX_ENOMEM;
		addr_t end = (addr_t)info.address + info.size;
		page = (end - addr + B_PAGE_SIZE - 1) / B_PAGE_SIZE;
	}
	uint8 resident[256];
	memset(resident, 1, sizeof(resident));
	for (uint64 done = 0; done < pages; done += sizeof(resident)) {
		size_t chunk = (size_t)min_c((uint64)sizeof(resident), pages - done);
		if (renguin_copy_out(vector + done, resident, chunk) != B_OK)
			return -LX_EFAULT;
	}
	return 0;
}


/*!	madvise() with Linux semantics (batch 13).

	Until batch 13 every advice was accepted and ignored. MADV_DONTNEED is
	not a hint on Linux: private pages read back as zero (anonymous memory)
	or as the file's contents (private file mappings) afterwards. V8 and
	PartitionAlloc decommit with it and take the pages to be zero when they
	commit them again; Linux Chromium replaces malloc with PartitionAlloc,
	so every library in it allocated from pages that still held a freed
	allocation's pointers and lengths. That is the libxkbcommon (a parser
	buffer pointer reloaded from its state as NULL) and libbrotlidec
	crashes of batch 12, and the --single-process segfault seen on real
	hardware has the same signature.

	The work is Haiku's own madvise (vm.cpp, dontneed_area_range(), which
	Renga gave Linux semantics for the native Chromium port): DONTNEED and
	DONTNEED_LOCKED go to MADV_DONTNEED, FREE to MADV_FREE (the pages may
	be dropped, which Linux allows). Hints that change nothing a program
	can see return 0. Advice whose effect a program relies on and that
	Haiku cannot give (WIPEONFORK, REMOVE, HWPOISON, ...) is EINVAL, as on
	a Linux kernel without it, so callers take their fallback: BoringSSL,
	for one, then reseeds after fork() itself. As on Linux, an unaligned
	address is EINVAL and a range with unmapped pages ENOMEM.
*/
int64
renguin_sys_madvise(uint64 addr, uint64 length, uint64 advice)
{
	if ((addr % B_PAGE_SIZE) != 0)
		return -LX_EINVAL;

	uint32 haikuAdvice = 0;
	switch (advice) {
		case LX_MADV_DONTNEED:
		case LX_MADV_DONTNEED_LOCKED:
			haikuAdvice = MADV_DONTNEED;
			break;
		case LX_MADV_FREE:
			haikuAdvice = MADV_FREE;
			break;
		case LX_MADV_NORMAL:
		case LX_MADV_RANDOM:
		case LX_MADV_SEQUENTIAL:
		case LX_MADV_WILLNEED:
		case LX_MADV_DONTFORK:
		case LX_MADV_DOFORK:
		case LX_MADV_MERGEABLE:
		case LX_MADV_UNMERGEABLE:
		case LX_MADV_HUGEPAGE:
		case LX_MADV_NOHUGEPAGE:
		case LX_MADV_DONTDUMP:
		case LX_MADV_DODUMP:
		case LX_MADV_KEEPONFORK:
		case LX_MADV_COLD:
		case LX_MADV_PAGEOUT:
		case LX_MADV_POPULATE_READ:
		case LX_MADV_POPULATE_WRITE:
		case LX_MADV_COLLAPSE:
			// hints: nothing a program can observe changes
			break;
		default:
			// LX_MADV_REMOVE, LX_MADV_WIPEONFORK, LX_MADV_HWPOISON, ...
			return -LX_EINVAL;
	}

	if (length == 0)
		return 0;
	size_t size = PAGE_ALIGN((size_t)length);
	if (size < length || !is_user_range((addr_t)addr, size))
		return -LX_ENOMEM;
	// PR #101: the kernel-only window (the scratch areas, usermem.cpp) is
	// not the program's: EINVAL, as Linux for a range it may not advise
	if (renguin_in_scratch_window(addr, size))
		return -LX_EINVAL;
	if (!range_is_mapped((addr_t)addr, size))
		return -LX_ENOMEM;
	if (haikuAdvice == 0)
		return 0;

	status_t status = _user_memory_advice((void*)(addr_t)addr, size,
		haikuAdvice);
	if (status == B_NO_MEMORY)
		return -LX_ENOMEM;
	return renguin_encode(status);
}
