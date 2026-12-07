/*
 * Copyright 2002-2006, The Haiku Team. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Copyright 2001-2002, Travis Geiselbrecht. All rights reserved.
 * Distributed under the terms of the NewOS License.
 */
#ifndef _KERNEL_ARCH_x86_THREAD_TYPES_H
#define _KERNEL_ARCH_x86_THREAD_TYPES_H


#include <SupportDefs.h>

#ifdef __x86_64__
#	include <arch/x86/64/iframe.h>
#else
#	include <arch/x86/32/iframe.h>
#endif


namespace BKernel {
    struct Thread;
}


#define _ALIGNED(bytes) __attribute__((aligned(bytes)))
	// move this to somewhere else, maybe BeBuild.h?


#ifndef __x86_64__
struct farcall {
	uint32* esp;
	uint32* ss;
};
#endif


// architecture specific thread info
struct arch_thread {
#ifdef __x86_64__
	// Back pointer to the containing Thread structure. The GS segment base is
	// pointed here, used to get the current thread.
	BKernel::Thread* thread;

	// RSP for kernel entry used by SYSCALL, and temporary scratch space.
	uint64*			syscall_rsp;
	uint64*			user_rsp;

	uintptr_t*		current_stack;
	uintptr_t		instruction_pointer;

	uint64			user_gs_base;

	// Renga: the x87 control word and MXCSR a native thread enters userland
	// with the first time: its creator's for spawn_thread() and fork() (as
	// POSIX and Linux), the initial ones for a team's start and exec
	uint32			user_initial_mxcsr;
	uint16			user_initial_fpu_control;

	// Renga (batch 18, R13b PR 4): the 32-bit segments of a foreign ABI's
	// i386 thread (ia32_segments.cpp). Its GDT TLS entries (0: never used)
	// and, while it is not running, its FS and GS selectors; the context
	// switch handles them only when ia32_segments is set.
	uint16			ia32_fs;
	uint16			ia32_gs;
	uint8			ia32_segments;
	uint64			ia32_tls[3];
	// review of #133: its DS and ES selectors while it is not running, and
	// which TLS entries were cleared (bit n: entry n holds the loadable
	// placeholder, read back as empty)
	uint16			ia32_ds;
	uint16			ia32_es;
	uint8			ia32_tls_cleared;
#else
	struct farcall	current_stack;
	struct farcall	interrupt_stack;
#endif

#ifndef __x86_64__
	// 512 byte floating point save point - this must be 16 byte aligned
	uint8			fpu_state[512] _ALIGNED(16);
#else
	// floating point save point - this must be 64 byte aligned for xsave and
	// have enough space for all the registers.
	// This is sufficient for AVX, AVX-512 (which we conditionally enable)
	// and PT (may be force-enabled by the host when we are running under VMs).
	uint8			user_fpu_state[2688] _ALIGNED(64);
#endif

	addr_t			GetFramePointer() const;
} _ALIGNED(16);


struct arch_team {
	// gcc treats empty structures as zero-length in C, but as if they contain
	// a char in C++. So we have to put a dummy in to be able to use the struct
	// from both in a consistent way.
	char			dummy;
#ifdef __x86_64__
	// Renga (batch 18, R13b PR 4): the team's LDT (modify_ldt() of its i386
	// threads; ia32_segments.cpp): IA32_LDT_ENTRY_COUNT descriptors, then a
	// bitmap of the cleared ones; or NULL
	uint64*			ldt;
	int32			ldt_entries;	// the highest entry written + 1
#endif
};


struct arch_fork_arg {
	struct iframe	iframe;
};


#ifdef __x86_64__


inline addr_t
arch_thread::GetFramePointer() const
{
	return current_stack[0];
}


#else


inline addr_t
arch_thread::GetFramePointer() const
{
	return current_stack.esp[2];
}


#endif	// __x86_64__

#endif	// _KERNEL_ARCH_x86_THREAD_TYPES_H
