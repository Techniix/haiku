/*
 * Copyright 2002-2008, Axel Dörfler, axeld@pinc-software.de.
 * Distributed under the terms of the MIT License.
 *
 * Copyright 2001, Travis Geiselbrecht. All rights reserved.
 * Distributed under the terms of the NewOS License.
 */


#include <arch/thread.h>

#include <string.h>

#include <arch_cpu.h>
#include <cpu.h>
#include <kernel.h>
#include <ksignal.h>
#include <interrupts.h>
#include <team.h>
#include <thread.h>
#include <vm/vm_types.h>
#include <vm/VMAddressSpace.h>
#ifdef __x86_64__
#	include <arch/x86/64/ia32_segments.h>
#endif

#include "paging/X86PagingStructures.h"
#include "paging/X86VMTranslationMap.h"
#include "x86_syscalls.h"


// from arch_interrupts.S
extern "C" void x86_return_to_userland(iframe* frame);

// from arch_cpu.cpp
#ifndef __x86_64__
extern void (*gX86SwapFPUFunc)(void *oldState, const void *newState);
#endif


static struct iframe*
find_previous_iframe(Thread* thread, addr_t frame)
{
	// iterate backwards through the stack frames, until we hit an iframe
	while (frame >= thread->kernel_stack_base
		&& frame < thread->kernel_stack_top) {
		addr_t previousFrame = *(addr_t*)frame;
		if ((previousFrame & ~(addr_t)IFRAME_TYPE_MASK) == 0) {
			if (previousFrame == 0)
				return NULL;
			return (struct iframe*)frame;
		}

		frame = previousFrame;
	}

	return NULL;
}


static struct iframe*
get_previous_iframe(struct iframe* frame)
{
	if (frame == NULL)
		return NULL;

	return find_previous_iframe(thread_get_current_thread(), frame->bp);
}


/*!
	Returns the current iframe structure of the running thread.
	This function must only be called in a context where it's actually
	sure that such iframe exists; ie. from syscalls, but usually not
	from standard kernel threads.
*/
static struct iframe*
get_current_iframe(void)
{
	return find_previous_iframe(thread_get_current_thread(),
		x86_get_stack_frame());
}


/*!
	\brief Returns the current thread's topmost (i.e. most recent)
	userland->kernel transition iframe (usually the first one, save for
	interrupts in signal handlers).
	\return The iframe, or \c NULL, if there is no such iframe (e.g. when
			the thread is a kernel thread).
*/
struct iframe*
x86_get_user_iframe(void)
{
	struct iframe* frame = get_current_iframe();

	while (frame != NULL) {
		if (IFRAME_IS_USER(frame))
			return frame;
		frame = get_previous_iframe(frame);
	}

	return NULL;
}


/*!	\brief Like x86_get_user_iframe(), just for the given thread.
	The thread must not be running and the threads spinlock must be held.
*/
struct iframe*
x86_get_thread_user_iframe(Thread *thread)
{
	if (thread->state == B_THREAD_RUNNING)
		return NULL;

	// find the user iframe
	struct iframe* frame = find_previous_iframe(thread,
		thread->arch_info.GetFramePointer());

	while (frame != NULL) {
		if (IFRAME_IS_USER(frame))
			return frame;
		frame = get_previous_iframe(frame);
	}

	return NULL;
}


struct iframe*
x86_get_current_iframe(void)
{
	return get_current_iframe();
}


phys_addr_t
x86_next_page_directory(Thread* from, Thread* to)
{
	VMAddressSpace* toAddressSpace = to->team->address_space;
	if (from->team->address_space == toAddressSpace) {
		// don't change the pgdir, same address space
		return 0;
	}

	if (toAddressSpace == NULL)
		toAddressSpace = VMAddressSpace::Kernel();

	return static_cast<X86VMTranslationMap*>(toAddressSpace->TranslationMap())
		->PagingStructures()->pgdir_phys;
}


/*!	Returns to the userland environment given by \a frame for a thread not
	having been userland before.

	Before returning to userland all potentially necessary kernel exit work is
	done.

	\param thread The current thread.
	\param frame The iframe defining the userland environment. Must point to a
		location somewhere on the caller's stack (e.g. a local variable).
*/
void
x86_initial_return_to_userland(Thread* thread, iframe* frame)
{
	// disable interrupts and set up CPU specifics for this thread
	disable_interrupts();

#ifdef __x86_64__
	// Renga: the control words the native thread starts with, before the
	// kernel exit work (a signal frame there records them). Foreign ABI
	// threads get their personality's user_fpu_state on the way out.
	if ((thread->flags & THREAD_FLAGS_FOREIGN_ABI) == 0)
		x86_load_user_initial_fpu_control(thread);
#endif

	get_cpu_struct()->arch.tss.sp0 = thread->kernel_stack_top;
	x86_set_tls_context(thread);
#ifdef __x86_64__
	// Renga (R13b PR 4): an i386 thread's FS and GS selectors again, after
	// the base writes (a clone() or fork() child's selectors name its GDT
	// TLS or LDT entries; their bases are the descriptors')
	if (thread->arch_info.ia32_segments != 0)
		x86_ia32_context_switch_in(thread);
#endif
	x86_set_syscall_stack(thread->kernel_stack_top);

	// return to userland
	x86_return_to_userland(frame);
}


//	#pragma mark -


status_t
arch_team_init_team_struct(Team* p, bool kernel)
{
#ifdef __x86_64__
	// Renga (R13b PR 4): no LDT (ia32_segments.cpp)
	p->arch_info.ldt = NULL;
	p->arch_info.ldt_entries = 0;
#endif
	return B_OK;
}


status_t
arch_thread_init_tls(Thread *thread)
{
	thread->user_local_storage =
		thread->user_stack_base + thread->user_stack_size;
	return B_OK;
}


void
arch_thread_context_switch(Thread* from, Thread* to)
{
	cpu_ent* cpuData = to->cpu;

	cpuData->arch.tss.sp0 = to->kernel_stack_top;
	x86_set_syscall_stack(to->kernel_stack_top);

#ifdef __x86_64__
	// Renga (batch 18, R13b PR 4): the GDT TLS entries, LDT and FS/GS
	// selectors of a foreign ABI's i386 threads (ia32_segments.cpp). Any
	// other switch only tests the two flags.
	const bool ia32Segments = (from->arch_info.ia32_segments
		| to->arch_info.ia32_segments) != 0;
	if (ia32Segments)
		x86_ia32_context_switch_out(from, to);
#endif

	// set TLS GDT entry to the current thread - since this action is
	// dependent on the current CPU, we have to do it here. Threads of foreign
	// ABI teams manage their TLS base themselves, and it may well be 0.
	if (to->user_local_storage != 0
		|| (to->flags & THREAD_FLAGS_FOREIGN_ABI) != 0)
		x86_set_tls_context(to);
#ifdef __x86_64__
	// Renga (batch 18, R13b): a foreign ABI's 32-bit code (Renguin's i386
	// programs) addresses memory through DS and ES, which must hold the
	// flat user data segment there (long mode ignores them; an IRET to
	// user mode nulls a kernel one). Loaded at every switch to a foreign
	// thread, so that what another thread put into them on this CPU
	// never reaches it. An i386 thread (R13b PR 4) gets its own DS and ES
	// back instead, as Linux keeps them (review of #133), each checked
	// (x86_ia32_context_switch_in()).
	if ((to->flags & THREAD_FLAGS_FOREIGN_ABI) != 0
		&& to->arch_info.ia32_segments == 0) {
		asm volatile("movw %w0, %%ds; movw %w0, %%es"
			: : "r"(USER_DATA_SELECTOR));
	}
	// after the FS/GS base writes, which a non-null selector overrides
	if (to->arch_info.ia32_segments != 0)
		x86_ia32_context_switch_in(to);
#endif

	X86PagingStructures* activePagingStructures
		= cpuData->arch.active_paging_structures;
	VMAddressSpace* toAddressSpace = to->team->address_space;

	X86PagingStructures* toPagingStructures;
	if (toAddressSpace != NULL
		&& (toPagingStructures = static_cast<X86VMTranslationMap*>(
				toAddressSpace->TranslationMap())->PagingStructures())
					!= activePagingStructures) {
		// update on which CPUs the address space is used
		int cpu = cpuData->cpu_num;
		activePagingStructures->active_on_cpus.ClearBitAtomic(cpu);
		toPagingStructures->active_on_cpus.SetBitAtomic(cpu);

		// assign the new paging structures to the CPU
		toPagingStructures->AddReference();
		cpuData->arch.active_paging_structures = toPagingStructures;

		// set the new page directory
		addr_t newPageDirectory = toPagingStructures->pgdir_phys;
		x86_swap_pgdir(newPageDirectory);

		// This CPU no longer uses the previous paging structures.
		activePagingStructures->RemoveReference();
	}

#ifndef __x86_64__
	gX86SwapFPUFunc(from->arch_info.fpu_state, to->arch_info.fpu_state);
#endif
	x86_context_switch(&from->arch_info, &to->arch_info);
}


bool
arch_on_signal_stack(Thread *thread)
{
	struct iframe* frame = get_current_iframe();

	return frame->user_sp >= thread->signal_stack_base
		&& frame->user_sp < thread->signal_stack_base
			+ thread->signal_stack_size;
}


/*!	Saves everything needed to restore the frame in the child fork in the
	arch_fork_arg structure to be passed to arch_restore_fork_frame().
	Also makes sure to return the right value.
*/
void
arch_store_fork_frame(struct arch_fork_arg* arg)
{
	struct iframe* frame = x86_get_current_iframe();

	// we need to copy the threads current iframe
	arg->iframe = *frame;

	// we also want fork() to return 0 for the child
	arg->iframe.ax = 0;
}


/*!	Restores the frame from a forked team as specified by the provided
	arch_fork_arg structure.
	Needs to be called from within the child team, i.e. instead of
	arch_thread_enter_userspace() as thread "starter".
	This function does not return to the caller, but will enter userland
	in the child team at the same position where the parent team left of.

	\param arg The architecture specific fork arguments including the
		environment to restore. Must point to a location somewhere on the
		caller's stack.
*/
void
arch_restore_fork_frame(struct arch_fork_arg* arg)
{
	x86_initial_return_to_userland(thread_get_current_thread(), &arg->iframe);
}
