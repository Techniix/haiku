/*
 * Copyright 2018-2020, Jérôme Duval, jerome.duval@gmail.com.
 * Distributed under the terms of the MIT License.
 */


#include <asm_defs.h>

#include "asm_offsets.h"


.section .rodata

FUNCTION(_stac):
	stac
FUNCTION_END(_stac)

FUNCTION(_clac):
	clac
FUNCTION_END(_clac)

FUNCTION(_xsave):
	xsave64		(%rdi)
FUNCTION_END(_xsave)

FUNCTION(_xsavec):
	xsavec64	(%rdi)
FUNCTION_END(_xsavec)

FUNCTION(_xrstor):
	xrstor64	(%rdi)
FUNCTION_END(_xrstor)

FUNCTION(_vzeroall):
	vzeroall
FUNCTION_END(_vzeroall)

// Clears the user FPU data registers at a system call's return (CLEAR_FPU,
// when there is state beyond AVX), keeping the x87 control word and MXCSR:
// they are callee-saved in the SysV ABI, also across a system call (Renga;
// before, every native system call reset them to their defaults on such
// CPUs). Copied inline into the CLEAR_FPU code patches; interrupts are
// disabled there and the stack below RSP is free.
FUNCTION(_xrstor_initial):
	leaq		-8(%rsp), %rsp
	fnstcw		(%rsp)
	stmxcsr		4(%rsp)
	movabsq		$gInitialState + ARCH_THREAD_user_fpu_state, %rdi
	mov 		$0xFFFFFFFF, %eax
	mov 		$0xFFFFFFFF, %edx
	xrstor64	(%rdi)
	fldcw		(%rsp)
	ldmxcsr		4(%rsp)
	leaq		8(%rsp), %rsp
FUNCTION_END(_xrstor_initial)
SYMBOL(_xrstor_initial_end):
