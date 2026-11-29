/*
 * Copyright 2018, Jérôme Duval, jerome.duval@gmail.com.
 * Copyright 2010, Ingo Weinhold, ingo_weinhold@gmx.de.
 * Distributed under the terms of the MIT License.
 */
#ifndef _KERNEL_ARCH_X86_SYSCALLS_H
#define _KERNEL_ARCH_X86_SYSCALLS_H


#include <SupportDefs.h>


void	x86_initialize_syscall();
#if defined(__x86_64__) && defined(_COMPAT_MODE_NATIVE_ABI)
void	x86_compat_initialize_syscall();
#endif


extern void (*gX86SetSyscallStack)(addr_t stackTop);


static inline void
x86_set_syscall_stack(addr_t stackTop)
{
#if !defined(__x86_64__) || defined(_COMPAT_MODE_NATIVE_ABI)
	// TODO on x86_64, only necessary for 32-bit threads. SYSENTER is armed
	// only for Haiku's own ia32 ABI: Renga's ia32 entry paths (_COMPAT_MODE
	// alone, roadmap R13a) leave IA32_MSR_SYSENTER_CS at 0, so SYSENTER
	// raises #GP.
	if (gX86SetSyscallStack != NULL)
		gX86SetSyscallStack(stackTop);
#endif
}


#endif	// _KERNEL_ARCH_X86_SYSCALLS_H
