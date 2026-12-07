/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 signal frames (batch 18, roadmap R13b PR 3), without libc. One
 * line per check, then "ok".
 *
 *  siginfo    rt_sigaction with the i386 struct sigaction; the handler
 *             gets the i386 siginfo (signo, SI_TKILL, pid) and ucontext,
 *             with the signal blocked while it runs
 *  context    the rt_sigframe's sigcontext: a handler for ud2's SIGILL
 *             moves eip past it and sets eax; rt_sigreturn restores both
 *  oldframe   sigaction (67) without SA_SIGINFO: the non-RT sigframe
 *             (signal number, then the sigcontext), and sigreturn (119)
 *  fpstate    the handler's FPU state starts clean; xmm0 written into
 *             the frame's fxsave image (fpstate + 112) is what the
 *             program sees after rt_sigreturn
 *  restart    a read() interrupted by an SA_RESTART handler goes on; one
 *             without SA_RESTART fails with EINTR
 *  mask       sigprocmask (126) and sigpending (73) with 32-bit masks
 *  altstack   sigaltstack with the i386 stack_t and SA_ONSTACK
 *  eflags     sigreturn takes AC from the frame but not IOPL or NT
 *  badcs      a frame naming the kernel's code segment ends the program
 *             with SIGSEGV
 */

#pragma GCC target("sse2")

#include "sys32.h"

#define SI_TKILL	(-6)
#define SA_ONSTACK	0x08000000
#define I386_SIGILL	4

static volatile int sHits;
static volatile int sInfoOk;
static volatile int sMaskOk;
static volatile u32 sEsp;
static char sAltStack[16384] __attribute__((aligned(16)));

static long
set_action(int signal, void* handler, u32 flags)
{
	struct sigaction32 action;
	memset(&action, 0, sizeof(action));
	action.handler = (u32)handler;
	action.flags = flags | SA_RESTORER;
	/* as glibc: the RT frame's trampoline for SA_SIGINFO handlers, the
	   old frame's otherwise (the kernel picks the frame the same way) */
	action.restorer = (flags & SA_SIGINFO) != 0 ? (u32)restore_rt32
		: (u32)restore32;
	return call4(NR_rt_sigaction, signal, &action, 0, 8);
}

static void
info_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	sHits++;
	long pid = call0(NR_getpid);
	sInfoOk = signal == I386_SIGUSR1 && info->si_signo == I386_SIGUSR1
		&& info->si_code == SI_TKILL && info->rt.pid == pid
		&& context->uc_mcontext.eip != 0 && context->uc_sigmask[0] == 0;
	u32 blocked[2] = { 0, 0 };
	call4(NR_rt_sigprocmask, 0, 0, blocked, 8);
	sMaskOk = (blocked[0] & (1u << (I386_SIGUSR1 - 1))) != 0;
}

static int
siginfo_check(void)
{
	if (set_action(I386_SIGUSR1, info_handler, SA_SIGINFO) != 0)
		return 1;
	long pid = call0(NR_getpid);
	if (call3(NR_tgkill, pid, call0(NR_gettid), I386_SIGUSR1) != 0)
		return 2;
	if (sHits != 1)
		return 3;
	if (!sInfoOk)
		return 4;
	if (!sMaskOk)
		return 5;
	/* the old action reads back as set */
	struct sigaction32 old;
	memset(&old, 0, sizeof(old));
	if (call4(NR_rt_sigaction, I386_SIGUSR1, 0, &old, 8) != 0
		|| old.handler != (u32)info_handler
		|| (old.flags & (SA_SIGINFO | SA_RESTORER))
			!= (SA_SIGINFO | SA_RESTORER)
		|| old.restorer != (u32)restore_rt32)
		return 6;
	return 0;
}

static void
ill_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)info;
	if (signal == I386_SIGILL) {
		context->uc_mcontext.eip += 2;
		context->uc_mcontext.eax = 0x1234;
	}
}

static u32
run_ud2(void)
{
	u32 result;
	__asm__ volatile("movl $0, %%eax\n\tud2\n\t" : "=a"(result) : : "memory");
	return result;
}

static int
context_check(void)
{
	if (set_action(I386_SIGILL, ill_handler, SA_SIGINFO) != 0)
		return 1;
	if (run_ud2() != 0x1234)
		return 2;
	return 0;
}

static volatile int sOldSignal;

static void
old_handler(int signal)
{
	/* the sigcontext follows the signal number on the stack; laundered
	   through asm, so the compiler cannot treat the access as outside
	   the argument */
	u32 address = (u32)&signal + 4;
	__asm__ volatile("" : "+r"(address));
	struct sigcontext32* context = (struct sigcontext32*)address;
	sOldSignal = signal;
	context->eip += 2;
	context->eax = 0x5678;
}

static int
oldframe_check(void)
{
	struct old_sigaction32 action = { (u32)old_handler, 0, SA_RESTORER,
		(u32)restore32 };
	if (call3(NR_sigaction, I386_SIGILL, &action, 0) != 0)
		return 1;
	if (run_ud2() != 0x5678 || sOldSignal != I386_SIGILL)
		return 2;
	struct old_sigaction32 old;
	memset(&old, 0, sizeof(old));
	if (call3(NR_sigaction, I386_SIGILL, 0, &old) != 0
		|| old.handler != (u32)old_handler || old.restorer != (u32)restore32)
		return 3;
	return 0;
}

static volatile u32 sCleanMxcsr;

static void
fp_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	u32 mxcsr;
	__asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
	sCleanMxcsr = mxcsr;
	/* clobber xmm0 here; the frame's image decides what comes back */
	__asm__ volatile("pxor %%xmm0, %%xmm0" : : : "xmm0");
	u8* fx = (u8*)context->uc_mcontext.fpstate + 112;
	u32* xmm0 = (u32*)(fx + 160);
	xmm0[0] = 0xc0ffee00;
	xmm0[3] = 0x00c0ffee;
	context->uc_mcontext.eip += 2;
}

static int
fpstate_check(void)
{
	if (set_action(I386_SIGILL, fp_handler, SA_SIGINFO) != 0)
		return 1;
	u32 pattern[4] __attribute__((aligned(16))) = { 1, 2, 3, 4 };
	u32 after[4] __attribute__((aligned(16)));
	u32 mxcsr = 0x1f80 | 0x6000;	/* round toward zero */
	__asm__ volatile(
		"ldmxcsr %2\n\t"
		"movdqa %1, %%xmm0\n\t"
		"ud2\n\t"
		"movdqa %%xmm0, %0\n\t"
		: "=m"(after) : "m"(pattern), "m"(mxcsr) : "xmm0", "memory");
	u32 restored;
	__asm__ volatile("stmxcsr %0" : "=m"(restored));
	u32 normal = 0x1f80;
	__asm__ volatile("ldmxcsr %0" : : "m"(normal));
	if (sCleanMxcsr != 0x1f80)
		return 2;
	if (after[0] != 0xc0ffee00 || after[1] != 2 || after[3] != 0x00c0ffee)
		return 3;
	if (restored != (0x1f80 | 0x6000))
		return 4;
	return 0;
}

static void
count_handler(int signal)
{
	(void)signal;
	sHits++;
}

static int
interrupted_read(u32 flags)
{
	if (set_action(I386_SIGUSR2, count_handler, flags) != 0)
		return -100;
	int fds[2];
	if (call1(NR_pipe, fds) != 0)
		return -101;
	long parent = call0(NR_getpid);
	long child = call0(NR_fork);
	if (child == 0) {
		struct timespec32 pause = { 0, 150000000 };
		call2(NR_nanosleep, &pause, 0);
		call2(NR_kill, parent, I386_SIGUSR2);
		call2(NR_nanosleep, &pause, 0);
		call3(NR_write, fds[1], "w", 1);
		quit(0);
	}
	sHits = 0;
	char c = 0;
	long result = call3(NR_read, fds[0], &c, 1);
	int status;
	call4(NR_wait4, child, &status, 0, 0);
	call1(NR_close, fds[0]);
	call1(NR_close, fds[1]);
	if (sHits != 1)
		return -102;
	return (int)result;
}

static int
restart_check(void)
{
	if (interrupted_read(SA_RESTART) != 1)
		return 1;
	if (interrupted_read(0) != -4)
		return 2;
	return 0;
}

static int
mask_check(void)
{
	if (set_action(I386_SIGUSR2, count_handler, 0) != 0)
		return 1;
	u32 block = 1u << (I386_SIGUSR2 - 1);
	u32 old = 0xffffffff;
	if (call3(NR_sigprocmask, 0, &block, &old) != 0 || old != 0)
		return 2;
	sHits = 0;
	call2(NR_kill, call0(NR_getpid), I386_SIGUSR2);
	u32 pending = 0;
	if (sHits != 0 || call1(NR_sigpending, &pending) != 0
		|| pending != block)
		return 3;
	if (call3(NR_sigprocmask, 1, &block, 0) != 0 || sHits != 1)
		return 4;
	return 0;
}

static void
alt_handler(int signal)
{
	(void)signal;
	u32 esp;
	__asm__ volatile("movl %%esp, %0" : "=r"(esp));
	sEsp = esp;
}

static int
altstack_check(void)
{
	struct { u32 sp; int flags; u32 size; } stack = { (u32)sAltStack, 0,
		sizeof(sAltStack) }, old;
	memset(&old, 0xaa, sizeof(old));
	if (call2(NR_sigaltstack, &stack, &old) != 0 || old.flags != 2)
		return 1;
	if (set_action(I386_SIGUSR2, alt_handler, SA_ONSTACK) != 0)
		return 2;
	call2(NR_kill, call0(NR_getpid), I386_SIGUSR2);
	if (sEsp < (u32)sAltStack || sEsp >= (u32)sAltStack + sizeof(sAltStack))
		return 3;
	memset(&old, 0xaa, sizeof(old));
	if (call2(NR_sigaltstack, 0, &old) != 0 || old.sp != (u32)sAltStack
		|| old.size != sizeof(sAltStack) || old.flags != 0)
		return 4;
	stack.flags = 2;	/* SS_DISABLE */
	call2(NR_sigaltstack, &stack, 0);
	return 0;
}

static void
flags_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	context->uc_mcontext.eflags |= 0x3000 | 0x4000 | 0x40000;
	context->uc_mcontext.eip += 2;
}

static int
eflags_check(void)
{
	if (set_action(I386_SIGILL, flags_handler, SA_SIGINFO) != 0)
		return 1;
	u32 flags;
	__asm__ volatile("ud2\n\tpushfl\n\tpopl %0" : "=r"(flags) : : "memory");
	/* clear AC again */
	__asm__ volatile("pushfl\n\tandl $~0x40000, (%%esp)\n\tpopfl" : : :
		"cc");
	if ((flags & 0x3000) != 0)
		return 2;
	if ((flags & 0x4000) != 0)
		return 3;
	if ((flags & 0x40000) == 0)
		return 4;
	return 0;
}

static void
cs_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	context->uc_mcontext.cs = 0x8;
	context->uc_mcontext.eip += 2;
}

static int
badcs_check(void)
{
	long child = call0(NR_fork);
	if (child == 0) {
		set_action(I386_SIGILL, cs_handler, SA_SIGINFO);
		run_ud2();
		quit(3);
	}
	int status = 0;
	if (call4(NR_wait4, child, &status, 0, 0) != child)
		return 1;
	if ((status & 0x7f) != I386_SIGSEGV)
		return 2;
	return 0;
}

void
start(unsigned long* stack)
{
	(void)stack;
	check("siginfo", siginfo_check());
	check("context", context_check());
	check("oldframe", oldframe_check());
	check("fpstate", fpstate_check());
	check("restart", restart_check());
	check("mask", mask_check());
	check("altstack", altstack_check());
	check("eflags", eflags_check());
	check("badcs", badcs_check());
	say("ok");
	quit(0);
}
