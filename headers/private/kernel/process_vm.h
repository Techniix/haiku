/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_PROCESS_VM_H
#define _KERNEL_PROCESS_VM_H


/*!	Another team's memory, as a debugger reads and writes it (Renga, batch
	17, R7; roadmap F-69): process_vm_readv() and process_vm_writev() for
	native programs, and the kernel side of Renguin's ptrace() and
	process_vm_*(). Pages are reached through the target team's own
	address space (vm_wire_page_etc() with VM_WIRE_DEBUGGER), never through
	the caller's: areas the kernel keeps for itself in a user team
	(B_KERNEL_AREA, such as Renguin's scratch areas) are refused.
*/


#include <sys/uio.h>

#include <OS.h>


#ifdef __cplusplus
extern "C" {
#endif

/* kernel API */
status_t	vm_team_memory_access(team_id team, int32 generation,
				addr_t address, void* buffer, size_t size, bool write,
				bool force, size_t* _done);
	/* Copies \a size bytes between \a buffer (kernel memory) and \a team's
	   user memory at \a address, page by page, as the team itself may
	   access it; with \a force a write reaches a private read-only page
	   (a breakpoint in program text, Linux's FOLL_FORCE). Stops at the
	   first page that cannot be reached: *_done says how far it got.
	   B_BAD_ADDRESS for an unmapped or kernel address,
	   B_PERMISSION_DENIED for a protected or kernel-only page,
	   B_BAD_TEAM_ID when the team (its address space) is gone;
	   with \a generation >= 0 (vm_team_exec_generation(), taken before
	   the caller checked its rights), B_IO_ERROR once the team has
	   executed another image since. */
ssize_t		process_vm_transfer(team_id team, int32 generation,
				const struct iovec* local, size_t localCount,
				const struct iovec* remote, size_t remoteCount, bool write);
	/* process_vm_readv()/writev() once the caller may access \a team:
	   \a local and \a remote are kernel copies of the vectors; \a local
	   addresses are the current team's user memory. Linux's
	   process_vm_rw_core(): the bytes transferred, which stop at the
	   first remote vector that cannot be transferred whole; an error only
	   when nothing was transferred (B_BAD_ADDRESS for a fault on either
	   side). */

/* system calls (libroot's process_vm_readv() and process_vm_writev()) */
ssize_t		_user_process_vm_readv(pid_t pid, const struct iovec* local,
				size_t localCount, const struct iovec* remote,
				size_t remoteCount, uint32 flags);
ssize_t		_user_process_vm_writev(pid_t pid, const struct iovec* local,
				size_t localCount, const struct iovec* remote,
				size_t remoteCount, uint32 flags);

#ifdef __cplusplus
}
#endif


#endif	/* _KERNEL_PROCESS_VM_H */
