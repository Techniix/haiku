/*
 * Copyright 2002-2011, The Haiku Team. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Copyright 2002, Travis Geiselbrecht. All rights reserved.
 * Distributed under the terms of the NewOS License.
 */
#ifndef _KERNEL_ARCH_x86_THREAD_H
#define _KERNEL_ARCH_x86_THREAD_H


#include <arch/cpu.h>


#ifdef __cplusplus
extern "C" {
#endif

struct sigaction;


struct iframe* x86_get_user_iframe(void);
struct iframe* x86_get_current_iframe(void);
struct iframe* x86_get_thread_user_iframe(Thread* thread);

phys_addr_t x86_next_page_directory(Thread* from, Thread* to);
void x86_initial_return_to_userland(Thread* thread, struct iframe* iframe);

void x86_restart_syscall(struct iframe* frame);
void x86_set_tls_context(Thread* thread);

#ifdef __x86_64__
bool x86_is_valid_user_ip(addr_t ip, uint16 codeSelector);
	// Renga (roadmap R13a): a user instruction pointer IRET can load from
	// ring 0 without faulting: a user address, below 4 GiB for the 32-bit
	// user code segment
void x86_complete_user_fpu_state(void* state);
	// fills the x87/SSE parts of saved FPU state that XSAVE(C) skipped
	// (components in their initial state) and marks them present, so that
	// the state shows and restores what the registers hold
void x86_syscall_user_fpu_state(void* state, size_t size);
	// Renga: the current thread's user FPU state at a system call frame
	// (frame->fpu NULL): the initial state with the live x87 control word
	// and MXCSR, which a system call keeps
void x86_load_user_initial_fpu_control(Thread* thread);
	// Renga: loads the x87 control word and MXCSR a native thread enters
	// userland with the first time (FNINIT, FLDCW, LDMXCSR)
void x86_sanitize_user_fpu_state(void* state);
	// makes FPU state from userland (the FXSAVE area and, with XSAVE, the
	// header) safe for FXRSTOR/XRSTOR, which fault in the kernel on MXCSR
	// bits the CPU lacks and on an invalid XSAVE header
#endif


static inline Thread*
arch_thread_get_current_thread(void)
{
	addr_t addr;
	__asm__("mov %%gs:0, %0" : "=r"(addr));
	return (Thread*)addr;
}


#ifdef __x86_64__


static inline void
arch_thread_set_current_thread(Thread* t)
{
	// Point GS segment base at thread architecture data.
	t->arch_info.thread = t;
	x86_write_msr(IA32_MSR_GS_BASE, (addr_t)&t->arch_info);
}


#else	// __x86_64__


// override empty macro
#undef arch_syscall_64_bit_return_value
void arch_syscall_64_bit_return_value(void);


static inline void
arch_thread_set_current_thread(Thread* t)
{
	asm volatile("mov %0, %%gs:0" : : "r" (t) : "memory");
}


#endif	// __x86_64__


#ifdef __cplusplus
}
#endif

#endif /* _KERNEL_ARCH_x86_THREAD_H */

