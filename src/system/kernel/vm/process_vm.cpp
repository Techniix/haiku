/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


/*!	Another team's memory, as a debugger reads and writes it (Renga, batch
	17, R7; roadmap F-69, decision A-8): process_vm_readv() and
	process_vm_writev() for native programs, and the kernel side of
	Renguin's ptrace() PEEK/POKE requests and process_vm_*() calls.

	The target's pages are wired through its own address space
	(vm_wire_page_etc() with VM_WIRE_DEBUGGER) and copied through their
	physical address, as Linux's access_remote_vm() and FreeBSD's
	proc_rwmem() do; the caller's own buffers are its user memory, reached
	with user_memcpy(). Nothing of the target is ever read through the
	caller's address space, and areas the kernel keeps for itself in a
	user team (B_KERNEL_AREA: Renguin's scratch areas) are refused.

	Reuse (M-6): the semantics are Linux's mm/process_vm_access.c
	(process_vm_rw_core(): vectors up to IOV_MAX, partial transfers stop at
	the first remote vector that fails, an error only when nothing was
	transferred); FreeBSD's proc_rwmem() (sys/kern/sys_process.c, BSD-2)
	is the model for the page loop. No code was copied: both are written
	against their own VM; this one uses Haiku's vm_wire_page().
*/


#include <process_vm.h>

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>

#include <kernel.h>
#include <team.h>
#include <thread.h>
#include <util/ThreadAutoLock.h>
#include <vm/vm.h>
#include <vm/VMArea.h>


/*!	Whether [address, address + size) touches \a team's kernel-only window
	(PR #101, Team::kernel_only_base): Renguin's scratch areas and the
	address range kept for them. A debugger never reaches it: these copies
	do not go through the target's user_memcpy() guard, so the range is
	refused here, before any page is wired (the areas themselves are also
	B_KERNEL_AREA, which vm_wire_page_etc() refuses).
*/
static bool
touches_kernel_only_window(Team* team, addr_t address, size_t size)
{
	// (read as vm.cpp's own check does: the end is set before the base)
	const addr_t base = team->kernel_only_base;
	if (base == 0 || size == 0)
		return false;
	const addr_t end = team->kernel_only_end;
	addr_t last = address + size;
	if (last < address)
		last = ~(addr_t)0;
	return last > base && address < end;
}


status_t
vm_team_memory_access(team_id teamID, int32 generation, addr_t address,
	void* _buffer, size_t size, bool write, bool force, size_t* _done)
{
	uint8* buffer = (uint8*)_buffer;
	*_done = 0;
	Team* team = Team::Get(teamID);
	if (team == NULL)
		return B_BAD_TEAM_ID;
	BReference<Team> teamReference(team, true);
	while (size > 0) {
		if (!IS_USER_ADDRESS(address))
			return B_BAD_ADDRESS;
		size_t chunk = B_PAGE_SIZE - address % B_PAGE_SIZE;
		if (chunk > size)
			chunk = size;
		if (touches_kernel_only_window(team, address, chunk))
			return B_PERMISSION_DENIED;

		VMPageWiringInfo info;
		status_t status;
		for (int attempt = 0;; attempt++) {
			status = vm_wire_page_etc(teamID, address, write,
				VM_WIRE_DEBUGGER | (force ? VM_WIRE_FORCE : 0), generation,
				&info);
			if (status != B_BUSY || attempt >= 8)
				break;
		}
		if (status != B_OK) {
			if (status == B_ERROR)
				return B_BAD_TEAM_ID;	// no address space any more
			if (status == B_IO_ERROR)
				return B_IO_ERROR;		// the team executed another image
			return status == B_PERMISSION_DENIED ? status : B_BAD_ADDRESS;
		}
		if (write) {
			status = vm_memcpy_to_physical(info.physicalAddress, buffer,
				chunk, false);
		} else {
			status = vm_memcpy_from_physical(buffer, info.physicalAddress,
				chunk, false);
		}
		vm_unwire_page(&info);
		if (status != B_OK)
			return B_BAD_ADDRESS;

		*_done += chunk;
		buffer += chunk;
		address += chunk;
		size -= chunk;
	}
	return B_OK;
}


ssize_t
process_vm_transfer(team_id team, int32 generation, const iovec* local,
	size_t localCount, const iovec* remote, size_t remoteCount, bool write)
{
	uint8* buffer = (uint8*)malloc(B_PAGE_SIZE);
	if (buffer == NULL)
		return B_NO_MEMORY;

	size_t localIndex = 0;
	size_t localOffset = 0;
	size_t total = 0;
	status_t error = B_OK;
	for (size_t i = 0; i < remoteCount && error == B_OK; i++) {
		addr_t remoteAddress = (addr_t)remote[i].iov_base;
		size_t remoteLeft = remote[i].iov_len;
		while (remoteLeft > 0) {
			while (localIndex < localCount
				&& localOffset == local[localIndex].iov_len) {
				localIndex++;
				localOffset = 0;
			}
			if (localIndex == localCount)
				break;

			size_t chunk = B_PAGE_SIZE - remoteAddress % B_PAGE_SIZE;
			if (chunk > remoteLeft)
				chunk = remoteLeft;
			if (chunk > local[localIndex].iov_len - localOffset)
				chunk = local[localIndex].iov_len - localOffset;
			void* localAddress
				= (uint8*)local[localIndex].iov_base + localOffset;

			size_t done = 0;
			if (write) {
				if (!IS_USER_ADDRESS(localAddress)
					|| user_memcpy(buffer, localAddress, chunk) != B_OK) {
					error = B_BAD_ADDRESS;
					break;
				}
				error = vm_team_memory_access(team, generation, remoteAddress,
					buffer, chunk, true, false, &done);
			} else {
				error = vm_team_memory_access(team, generation, remoteAddress,
					buffer, chunk, false, false, &done);
				if (error == B_OK && (!IS_USER_ADDRESS(localAddress)
						|| user_memcpy(localAddress, buffer, chunk)
							!= B_OK)) {
					done = 0;
					error = B_BAD_ADDRESS;
				}
			}
			total += done;
			if (error != B_OK)
				break;
			remoteAddress += chunk;
			remoteLeft -= chunk;
			localOffset += chunk;
		}
		if (localIndex == localCount)
			break;
	}

	free(buffer);
	if (total > 0)
		return (ssize_t)total;
	if (error == B_PERMISSION_DENIED)
		error = B_BAD_ADDRESS;	// EFAULT, as Linux's get_user_pages()
	if (error == B_IO_ERROR)
		error = B_BAD_TEAM_ID;	// the process it was checked for is gone
	return error;
}


// #pragma mark - system calls


//! Haiku's rule of who may debug whom: root, or the user of all of the
//! team's IDs (as _user_pidfd_getfd()).
static bool
may_access_team(Team* team)
{
	Team* current = thread_get_current_thread()->team;
	uid_t uid;
	gid_t gid;
	{
		TeamLocker teamLocker(current);
		uid = current->effective_uid;
		gid = current->effective_gid;
	}
	if (uid == 0 || team == current)
		return true;
	TeamLocker teamLocker(team);
	return team->real_uid == uid && team->effective_uid == uid
		&& team->saved_set_uid == uid && team->real_gid == gid
		&& team->effective_gid == gid && team->saved_set_gid == gid;
}


//! A kernel copy of a user vector array; the total length checked.
static status_t
copy_vectors(const iovec* userVectors, size_t count, iovec** _vectors,
	size_t* _total)
{
	*_vectors = NULL;
	*_total = 0;
	if (count == 0)
		return B_OK;
	if (userVectors == NULL || !IS_USER_ADDRESS(userVectors))
		return B_BAD_ADDRESS;
	iovec* vectors = (iovec*)malloc(count * sizeof(iovec));
	if (vectors == NULL)
		return B_NO_MEMORY;
	if (user_memcpy(vectors, userVectors, count * sizeof(iovec)) != B_OK) {
		free(vectors);
		return B_BAD_ADDRESS;
	}
	size_t total = 0;
	for (size_t i = 0; i < count; i++) {
		if (vectors[i].iov_len > (size_t)SSIZE_MAX - total) {
			free(vectors);
			return B_BAD_VALUE;
		}
		total += vectors[i].iov_len;
	}
	*_vectors = vectors;
	*_total = total;
	return B_OK;
}


static ssize_t
process_vm_rw(pid_t pid, const iovec* userLocal, size_t localCount,
	const iovec* userRemote, size_t remoteCount, uint32 flags, bool write)
{
	if (flags != 0 || localCount > IOV_MAX || remoteCount > IOV_MAX)
		return EINVAL;

	iovec* local;
	iovec* remote;
	size_t localTotal;
	size_t remoteTotal;
	status_t status = copy_vectors(userLocal, localCount, &local,
		&localTotal);
	if (status != B_OK)
		return status == B_BAD_VALUE ? EINVAL : status;
	status = copy_vectors(userRemote, remoteCount, &remote, &remoteTotal);
	if (status != B_OK) {
		free(local);
		return status == B_BAD_VALUE ? EINVAL : status;
	}
	// nothing to transfer: 0, before the process is looked up (Linux)
	if (localTotal == 0 || remoteTotal == 0) {
		free(local);
		free(remote);
		return 0;
	}

	// a process ID, or the ID of one of its threads (Linux's task)
	team_id teamID = -1;
	if (pid > 0) {
		Thread* thread = Thread::Get(pid);
		if (thread != NULL) {
			teamID = thread->team->id;
			thread->ReleaseReference();
		}
	}
	ssize_t result;
	Team* team = teamID >= 0 ? Team::Get(teamID) : NULL;
	if (team == NULL)
		result = ESRCH;
	else {
		BReference<Team> teamReference(team, true);
		// the image is the one checked (an exec in between ends it)
		int32 generation = vm_team_exec_generation(teamID);
		if (teamID == team_get_kernel_team_id() || generation < 0
			|| !may_access_team(team))
			result = generation == B_BAD_TEAM_ID ? ESRCH : EPERM;
		else {
			result = process_vm_transfer(teamID, generation, local,
				localCount, remote, remoteCount, write);
			if (result == B_BAD_TEAM_ID)
				result = ESRCH;
		}
	}
	free(local);
	free(remote);
	return result;
}


ssize_t
_user_process_vm_readv(pid_t pid, const iovec* local, size_t localCount,
	const iovec* remote, size_t remoteCount, uint32 flags)
{
	return process_vm_rw(pid, local, localCount, remote, remoteCount, flags,
		false);
}


ssize_t
_user_process_vm_writev(pid_t pid, const iovec* local, size_t localCount,
	const iovec* remote, size_t remoteCount, uint32 flags)
{
	return process_vm_rw(pid, local, localCount, remote, remoteCount, flags,
		true);
}
