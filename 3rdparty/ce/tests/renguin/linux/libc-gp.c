/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * General protection and stack faults as Linux reports them (batch 18,
 * roadmap R13b PR 1; decisions log 2026-12-05). Linux x86-64 delivers a
 * #GP in user mode as SIGSEGV with si_code SI_KERNEL (0x80) and si_addr 0
 * (do_general_protection(), force_sig()), and a #SS as SIGBUS. Renguin
 * sent SIGBUS for both until R13b. One line per check, then "ok".
 *
 *  gp_noncanonical  a load from a non-canonical address (#GP): SIGSEGV,
 *                   si_code 0x80, si_addr 0, trapno 13
 *  gp_privileged    a privileged instruction (hlt, #GP): the same
 *  ss_noncanonical  a push through a non-canonical stack pointer (#SS, on
 *                   the alternate signal stack): SIGBUS
 *  segv_unmapped    control: a load from an unmapped page is SIGSEGV with
 *                   SEGV_MAPERR and its address
 */

#define _GNU_SOURCE
#include <setjmp.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#define LINUX_SI_KERNEL	0x80

static sigjmp_buf sJump;
static volatile int sSignal;
static volatile int sCode;
static volatile uintptr_t sAddress;
static volatile long sTrapno;


static void
handler(int signal, siginfo_t* info, void* _context)
{
	ucontext_t* context = _context;
	sSignal = signal;
	sCode = info->si_code;
	sAddress = (uintptr_t)info->si_addr;
	sTrapno = (long)context->uc_mcontext.gregs[REG_TRAPNO];
	siglongjmp(sJump, 1);
}


static void
expect(const char* name, int signal, int code, uintptr_t address,
	long trapno)
{
	if (sSignal == signal && sCode == code && sAddress == address
		&& (trapno < 0 || sTrapno == trapno)) {
		printf("%s\n", name);
	} else {
		printf("%s: signal %d code %#x addr %#lx trapno %ld (want %d %#x "
			"%#lx %ld)\n", name, sSignal, sCode, (unsigned long)sAddress,
			sTrapno, signal, code, (unsigned long)address, trapno);
	}
	sSignal = 0;
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);

	static char altStack[64 * 1024];
	stack_t stack;
	memset(&stack, 0, sizeof(stack));
	stack.ss_sp = altStack;
	stack.ss_size = sizeof(altStack);
	sigaltstack(&stack, NULL);

	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = handler;
	action.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_NODEFER;
	sigaction(SIGSEGV, &action, NULL);
	sigaction(SIGBUS, &action, NULL);

	if (sigsetjmp(sJump, 1) == 0) {
		volatile uint64_t* bad = (volatile uint64_t*)0x8000000000000000UL;
		(void)*bad;
	}
	expect("gp_noncanonical", SIGSEGV, LINUX_SI_KERNEL, 0, 13);

	if (sigsetjmp(sJump, 1) == 0)
		__asm__ volatile("hlt");
	expect("gp_privileged", SIGSEGV, LINUX_SI_KERNEL, 0, 13);

	if (sigsetjmp(sJump, 1) == 0) {
		__asm__ volatile(
			"movq %%rsp, %%rbx\n\t"
			"movabsq $0x8000000000001000, %%rsp\n\t"
			"pushq %%rax\n\t"
			"movq %%rbx, %%rsp\n\t"
			::: "rbx", "memory");
	}
	if (sSignal == SIGBUS)
		printf("ss_noncanonical\n");
	else {
		printf("ss_noncanonical: signal %d code %#x\n", sSignal, sCode);
	}
	sSignal = 0;

	void* page = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS,
		-1, 0);
	munmap(page, 4096);
	if (sigsetjmp(sJump, 1) == 0)
		(void)*(volatile char*)page;
	expect("segv_unmapped", SIGSEGV, SEGV_MAPERR, (uintptr_t)page, 14);

	printf("ok\n");
	return 0;
}
