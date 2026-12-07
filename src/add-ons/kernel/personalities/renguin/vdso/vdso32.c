/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The i386 vDSO of Renguin (batch 18, roadmap R13b PR 5), for i386 Linux
 * programs: what Linux's 32-bit vDSO (arch/x86/entry/vdso/vdso32) names,
 * so that glibc and musl find the entry points they look for:
 *
 *  - __kernel_vsyscall, which AT_SYSINFO names and i386 glibc calls for
 *    every system call (through %gs:0x10): "int $0x80; ret". SYSENTER and
 *    32-bit SYSCALL stay refused (security model section 7);
 *  - __kernel_sigreturn and __kernel_rt_sigreturn, the signal return
 *    trampolines;
 *  - __vdso_clock_gettime, __vdso_clock_gettime64, __vdso_gettimeofday,
 *    __vdso_time, __vdso_clock_getres, __vdso_clock_getres_time64 and
 *    __vdso_getcpu (version LINUX_2.6, vdso32.ld).
 *
 * Unlike the x86-64 vDSO (vdso.c) these make the system call: the team's
 * commpage, where the time data is, lies above 4 GiB, out of an i386
 * program's reach. They return what the call returns (a negative errno on
 * failure), as Linux's fallbacks do and the C libraries expect. FreeBSD's
 * linux32 vDSO (sys/amd64/linux32/linux32_vdso.lds.s, BSD-2-Clause) is
 * the model for the layout; nothing is copied.
 *
 * Built freestanding with -m32 as a position-independent shared object
 * without relocations or data, embedded in the renguin module (VDSO32.h)
 * and copied by vdso.cpp into an area below 4 GiB at exec.
 */


#define I386_NR_sigreturn				119
#define I386_NR_rt_sigreturn			173
#define I386_NR_time					13
#define I386_NR_gettimeofday			78
#define I386_NR_clock_gettime			265
#define I386_NR_clock_getres			266
#define I386_NR_getcpu					318
#define I386_NR_clock_gettime64			403
#define I386_NR_clock_getres_time64		406


static inline long
call3(long number, long a, long b, long c)
{
	long result;
	__asm__ volatile("int $0x80"
		: "=a"(result)
		: "0"(number), "b"(a), "c"(b), "d"(c)
		: "memory");
	return result;
}


/*	The system call entry: eax the number, ebx, ecx, edx, esi, edi, ebp the
	arguments, as for int $0x80 itself, which keeps every register but eax.
	Linux's saves ecx, edx and ebp around SYSENTER; int $0x80 needs none.
*/
__asm__(
	".text\n"
	".globl __kernel_vsyscall\n"
	".type __kernel_vsyscall, @function\n"
	".p2align 4\n"
	"__kernel_vsyscall:\n"
	"	int $0x80\n"
	"	ret\n"
	".size __kernel_vsyscall, . - __kernel_vsyscall\n"
	"\n"
	".globl __kernel_sigreturn\n"
	".type __kernel_sigreturn, @function\n"
	".p2align 4\n"
	"__kernel_sigreturn:\n"
	"	popl %eax\n"
	"	movl $119, %eax\n"
	"	int $0x80\n"
	".size __kernel_sigreturn, . - __kernel_sigreturn\n"
	"\n"
	".globl __kernel_rt_sigreturn\n"
	".type __kernel_rt_sigreturn, @function\n"
	".p2align 4\n"
	"__kernel_rt_sigreturn:\n"
	"	movl $173, %eax\n"
	"	int $0x80\n"
	".size __kernel_rt_sigreturn, . - __kernel_rt_sigreturn\n");


long
__vdso_clock_gettime(long clock, void* timespec32)
{
	return call3(I386_NR_clock_gettime, clock, (long)timespec32, 0);
}


long
__vdso_clock_gettime64(long clock, void* timespec64)
{
	return call3(I386_NR_clock_gettime64, clock, (long)timespec64, 0);
}


long
__vdso_gettimeofday(void* timeval32, void* timezone)
{
	return call3(I386_NR_gettimeofday, (long)timeval32, (long)timezone, 0);
}


long
__vdso_time(long* seconds)
{
	return call3(I386_NR_time, (long)seconds, 0, 0);
}


long
__vdso_clock_getres(long clock, void* timespec32)
{
	return call3(I386_NR_clock_getres, clock, (long)timespec32, 0);
}


long
__vdso_clock_getres_time64(long clock, void* timespec64)
{
	return call3(I386_NR_clock_getres_time64, clock, (long)timespec64, 0);
}


long
__vdso_getcpu(unsigned* cpu, unsigned* node, void* cache)
{
	return call3(I386_NR_getcpu, (long)cpu, (long)node, (long)cache);
}
