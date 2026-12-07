/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * modify_ldt of i386 programs (batch 18, roadmap R13b PR 4), without
 * libc. The LDT is per process; Renguin takes only 32-bit writable data
 * descriptors (docs/design/renguin-security-model.md section 7). An LDT
 * selector is (entry << 3) | 7. One line per check, then "ok".
 *
 *  empty     no LDT yet: function 0 reads 0 bytes; function 2 (the
 *            default LDT) reads 128 zero bytes
 *  race      (review of #133) in up to 300 new processes, two threads
 *            write the first LDT entries at once, each from a signal
 *            handler that makes the interrupted code's %gs name its entry:
 *            modify_ldt returns only once the LDT is installed, so the
 *            rt_sigreturn that loads %gs (in ring 0) and the code after it
 *            find the entry. Run on two CPUs by renguin_test --smp 2.
 *  late      a thread started before the LDT existed, spinning on another
 *            CPU without system calls, loads the first entry the moment
 *            it is written (the kernel installs the new LDT on the CPUs
 *            running the process)
 *  read      function 0 gives the descriptors: entry 3 as written (DPL 3,
 *            data, 32-bit), the rest of the buffer zero; a short read
 *  highest   entry 8191 works (selector 0xffff); a read is at most 64 KiB
 *  refused   entry 8192, a byte count other than 16, a conforming code
 *            descriptor (both modes), a 16-bit, code, read-only or
 *            not-present descriptor and the lm bit are EINVAL (16-bit,
 *            code, read-only, not-present: Renguin only, Linux takes them;
 *            security model section 7); function 5
 *            is ENOSYS, a bad pointer EFAULT; every entry read back is a
 *            DPL 3 code/data descriptor without the L bit (no call gate,
 *            system or 64-bit descriptor can be written)
 *  clear     the "empty" descriptor (function 0x11) and base 0 with limit
 *            0 (function 1) clear an entry; loading it or an entry never
 *            written ends a child with SIGSEGV
 *  zero      (review of #133) a writable 32-bit segment of base 0 and
 *            limit 0 written with function 0x11, with and without the
 *            useable (AVL) bit, reads back as written, not as empty
 *  thread    a thread sees the process's LDT and its changes
 *  fork      a fork child has a copy: its change does not reach the parent
 *  switch    this process and a fork child, each with its own entry 3,
 *            yield 3000 times with %fs naming it
 *  signal    rt_sigreturn loads an LDT selector for %fs from the context;
 *            an entry never written ends the program with SIGSEGV (Linux
 *            loads a null selector instead)
 *  dses      (review of #133) %ds naming a flat LDT entry and %es entry 3
 *            stay through 3000 yields beside a fork child that does the
 *            same with its own entry 3 (and inherited them); a signal
 *            handler runs with both the user data segment, and they come
 *            back with rt_sigreturn, which also loads a new %es from the
 *            context; an entry never written in %es ends the program with
 *            SIGSEGV
 *  stack     in a child, %ss naming entry 9 while an int $0x80 clears
 *            entry 9: the kernel returns to the child, or kills it with
 *            SIGSEGV as Linux does
 *  exec      after execve the process has no LDT
 */

#include "sys32.h"

#define NR_modify_ldt		123
#define NR_clone			120
#define NR_sched_yield		158

#define LX_EINVAL	22
#define LX_EFAULT	14
#define LX_ENOSYS	38

#define UD_SEG_32BIT		0x01
#define UD_CONTENTS_CODE	0x04	/* contents 2 */
#define UD_CONTENTS_CONF	0x06	/* contents 3: conforming code */
#define UD_READ_EXEC_ONLY	0x08
#define UD_LIMIT_IN_PAGES	0x10
#define UD_SEG_NOT_PRESENT	0x20
#define UD_USEABLE			0x40
#define UD_LM				0x80

#define FLAT_FLAGS	(UD_SEG_32BIT | UD_LIMIT_IN_PAGES)
#define EMPTY_FLAGS	(UD_READ_EXEC_ONLY | UD_SEG_NOT_PRESENT)

#define LDT_SELECTOR(entry)	(((entry) << 3) | 7)

struct user_desc {
	int		entry_number;
	u32		base_addr;
	u32		limit;
	u32		flags;
};

static volatile u32 sBlockA[4] = { 0xa1a1a1a1, 0, 0, 0 };
static volatile u32 sBlockB[4] = { 0xb2b2b2b2, 0, 0, 0 };
static volatile u32 sBlockC[4] = { 0xc3c3c3c3, 0, 0, 0 };
static u32 sBuffer[8192 * 2 + 16];

static u16
get_fs(void)
{
	u16 value;
	__asm__ volatile("movw %%fs, %0" : "=r"(value));
	return value;
}

static u16
get_gs(void)
{
	u16 value;
	__asm__ volatile("movw %%gs, %0" : "=r"(value));
	return value;
}

static u16
get_ds(void)
{
	u16 value;
	__asm__ volatile("movw %%ds, %0" : "=r"(value));
	return value;
}

static u16
get_es(void)
{
	u16 value;
	__asm__ volatile("movw %%es, %0" : "=r"(value));
	return value;
}

static void
set_ds_es(u16 ds, u16 es)
{
	__asm__ volatile("movw %0, %%ds; movw %1, %%es"
		: : "r"(ds), "r"(es) : "memory");
}

static u32
es_word(void)
{
	u32 value;
	__asm__ volatile("movl %%es:0, %0" : "=r"(value) : : "memory");
	return value;
}

static void
set_fs(u16 value)
{
	__asm__ volatile("movw %0, %%fs" : : "r"(value) : "memory");
}

static void
set_gs(u16 value)
{
	__asm__ volatile("movw %0, %%gs" : : "r"(value) : "memory");
}

static u32
fs_word(void)
{
	u32 value;
	__asm__ volatile("movl %%fs:0, %0" : "=r"(value) : : "memory");
	return value;
}

static u32
gs_word(void)
{
	u32 value;
	__asm__ volatile("movl %%gs:0, %0" : "=r"(value) : : "memory");
	return value;
}

static long
ldt_write(int function, int entry, volatile void* base, u32 limit,
	u32 flags)
{
	struct user_desc desc;
	desc.entry_number = entry;
	desc.base_addr = (u32)base;
	desc.limit = limit;
	desc.flags = flags;
	return call3(NR_modify_ldt, function, &desc, sizeof(desc));
}

static long
ldt_read(u32 bytes)
{
	memset(sBuffer, 0xff, sizeof(sBuffer));
	return call3(NR_modify_ldt, 0, sBuffer, bytes);
}

static int
wait_status(long pid)
{
	int status = -1;
	if (call3(NR_waitpid, pid, &status, 0) != pid)
		return -1;
	return status;
}

static void
yield(void)
{
	call0(NR_sched_yield);
}

static s64
now_ms(void)
{
	struct timespec32 time;
	call2(NR_clock_gettime, 1, &time);
	return (s64)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}

/* the descriptor modify_ldt makes of a flat 32-bit data user_desc
   (base, limit 0xfffff in pages, writable); the accessed bit aside */
static void
flat_descriptor(volatile void* base, u32* low, u32* high)
{
	u32 address = (u32)base;
	*low = (address & 0xffff) << 16 | 0xffff;
	*high = (address & 0xff000000) | 0x000f0000 | 0x00c00000 | 0x8000
		| 0x7000 | 0x0200 | ((address >> 16) & 0xff);
}

/* --- threads --- */

#define CLONE_THREAD_FLAGS	(0x100 | 0x200 | 0x400 | 0x800 | 0x10000 \
	| 0x40000)

static u32 sThreadStack[2048] __attribute__((aligned(16)));
static volatile int sGo;
static volatile int sThreadResult;
static volatile int sThreadDone;

static long
clone_thread(void (*function)(void))
{
	u32* stack = sThreadStack + 2048;
	*--stack = (u32)function;
	long result;
	__asm__ volatile(
		"int $0x80\n\t"
		"testl %%eax, %%eax\n\t"
		"jnz 1f\n\t"
		"popl %%eax\n\t"
		"call *%%eax\n\t"
		"movl $1, %%eax\n\t"
		"xorl %%ebx, %%ebx\n\t"
		"int $0x80\n\t"
		"1:"
		: "=a"(result)
		: "a"(NR_clone), "b"(CLONE_THREAD_FLAGS), "c"(stack), "d"(0),
			"S"(0), "D"(0)
		: "memory");
	return result;
}

static int
wait_thread(void)
{
	s64 end = now_ms() + 10000;
	while (!sThreadDone && now_ms() < end)
		yield();
	return sThreadDone ? 0 : 1;
}

static void
late_body(void)
{
	/* no system call until the entry exists */
	while (!sGo)
		__asm__ volatile("pause");
	set_fs(LDT_SELECTOR(3));
	sThreadResult = fs_word() == 0xa1a1a1a1 ? 0 : 1;
	set_fs(0);
	sThreadDone = 1;
}

/* --- checks --- */

static int
empty_check(void)
{
	if (ldt_read(64) != 0)
		return 1;
	if (call3(NR_modify_ldt, 2, sBuffer, 256) != 128)
		return 2;
	for (int i = 0; i < 32; i++) {
		if (sBuffer[i] != 0)
			return 3;
	}
	if (sBuffer[32] != 0xffffffff)
		return 4;
	return 0;
}

/* race (review of #133): the first LDT entries of a new process, written
   by two threads at once from signal handlers that make %gs name them */
static volatile int sRaceGo;
static volatile long sRaceMainTid;

static void
race_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	const int isMain = call0(NR_gettid) == sRaceMainTid;
	const int entry = isMain ? 4 : 5;
	if (ldt_write(1, entry, isMain ? sBlockA : sBlockB, 0xfffff, FLAT_FLAGS)
			!= 0)
		return;
	/* rt_sigreturn loads it in ring 0 */
	context->uc_mcontext.gs = LDT_SELECTOR(entry);
}

static int
race_raise(int entry, u32 magic)
{
	call3(NR_tgkill, call0(NR_getpid), call0(NR_gettid), I386_SIGUSR1);
	int result = get_gs() != LDT_SELECTOR(entry) ? 1
		: gs_word() != magic ? 2 : 0;
	set_gs(0);
	return result;
}

static void
race_body(void)
{
	while (!sRaceGo)
		__asm__ volatile("pause");
	sThreadResult = race_raise(5, 0xb2b2b2b2);
	sThreadDone = 1;
}

static int
race_child(void)
{
	struct sigaction32 action;
	memset(&action, 0, sizeof(action));
	action.handler = (u32)race_handler;
	action.flags = SA_SIGINFO | SA_RESTORER;
	action.restorer = (u32)restore_rt32;
	if (call4(NR_rt_sigaction, I386_SIGUSR1, &action, 0, 8) != 0)
		return 1;
	sRaceMainTid = call0(NR_gettid);
	sRaceGo = 0;
	sThreadDone = 0;
	sThreadResult = -1;
	if (clone_thread(race_body) <= 0)
		return 2;
	/* let it start spinning, on the other CPU if there is one */
	for (volatile int i = 0; i < 20000; i++)
		__asm__ volatile("pause");
	sRaceGo = 1;
	int result = race_raise(4, 0xa1a1a1a1);
	if (wait_thread() != 0)
		return 3;
	if (result != 0)
		return 10 + result;
	if (sThreadResult != 0)
		return 20 + sThreadResult;
	return 0;
}

static int
race_check(void)
{
	s64 end = now_ms() + 20000;
	for (int i = 0; i < 300 && now_ms() < end; i++) {
		long pid = call0(NR_fork);
		if (pid < 0)
			return 1;
		if (pid == 0)
			quit(race_child());
		int status = wait_status(pid);
		if (status != 0) {
			/* a signal: 100 + its number; an exit: its status */
			return (status & 0x7f) != 0 ? 100 + (status & 0x7f)
				: 10 + ((status >> 8) & 0xff);
		}
	}
	/* this process still has no LDT */
	return ldt_read(64) == 0 ? 0 : 2;
}

static int
late_check(void)
{
	sGo = 0;
	sThreadDone = 0;
	if (clone_thread(late_body) <= 0)
		return 1;
	/* let it start spinning (on another CPU if there is one) */
	for (int i = 0; i < 20; i++)
		yield();
	if (ldt_write(0x11, 3, sBlockA, 0xfffff, FLAT_FLAGS) != 0)
		return 2;
	sGo = 1;
	if (wait_thread() != 0)
		return 3;
	if (sThreadResult != 0)
		return 4;
	set_fs(LDT_SELECTOR(3));
	if (fs_word() != 0xa1a1a1a1)
		return 5;
	set_fs(0);
	return 0;
}

static int
read_check(void)
{
	if (ldt_read(64) != 64)
		return 1;
	u32 low, high;
	flat_descriptor(sBlockA, &low, &high);
	if (sBuffer[6] != low || (sBuffer[7] & ~0x100u) != high)
		return 2;
	for (int i = 0; i < 16; i++) {
		if ((i == 6 || i == 7) ? 0 : sBuffer[i] != 0)
			return 3;
	}
	/* a short read: the first 4 bytes */
	if (ldt_read(4) != 4 || sBuffer[0] != 0 || sBuffer[1] != 0xffffffff)
		return 4;
	return 0;
}

static int
highest_check(void)
{
	if (ldt_write(0x11, 8191, sBlockB, 0xfffff, FLAT_FLAGS) != 0)
		return 1;
	if (ldt_read(65536 + 64) != 65536)
		return 2;
	u32 low, high;
	flat_descriptor(sBlockB, &low, &high);
	if (sBuffer[8191 * 2] != low || (sBuffer[8191 * 2 + 1] & ~0x100u) != high)
		return 3;
	if (sBuffer[8192 * 2] != 0xffffffff)
		return 4;
	set_gs(0xffff);
	u32 value = gs_word();
	set_gs(0);
	if (value != 0xb2b2b2b2)
		return 5;
	return 0;
}

static int
refused_check(void)
{
	if (ldt_write(0x11, 8192, sBlockA, 0xfffff, FLAT_FLAGS) != -LX_EINVAL)
		return 1;
	struct user_desc desc;
	desc.entry_number = 4;
	desc.base_addr = (u32)sBlockA;
	desc.limit = 0xfffff;
	desc.flags = FLAT_FLAGS;
	if (call3(NR_modify_ldt, 0x11, &desc, 8) != -LX_EINVAL)
		return 2;
	if (ldt_write(0x11, 4, sBlockA, 0xfffff, FLAT_FLAGS | UD_CONTENTS_CONF)
			!= -LX_EINVAL)
		return 3;
	if (ldt_write(1, 4, sBlockA, 0xfffff, FLAT_FLAGS | UD_CONTENTS_CONF
			| UD_SEG_NOT_PRESENT) != -LX_EINVAL)
		return 4;
	if (ldt_write(0x11, 4, sBlockA, 0xffff, 0) != -LX_EINVAL)	/* 16-bit */
		return 5;
	if (ldt_write(0x11, 4, sBlockA, 0xfffff, FLAT_FLAGS | UD_CONTENTS_CODE)
			!= -LX_EINVAL)
		return 6;
	if (ldt_write(0x11, 4, sBlockA, 0xfffff, FLAT_FLAGS | UD_READ_EXEC_ONLY)
			!= -LX_EINVAL)
		return 7;
	if (ldt_write(0x11, 4, sBlockA, 0xfffff, FLAT_FLAGS | UD_SEG_NOT_PRESENT)
			!= -LX_EINVAL)
		return 8;
	if (ldt_write(0x11, 4, sBlockA, 0xfffff, FLAT_FLAGS | UD_LM)
			!= -LX_EINVAL)
		return 9;
	if (call3(NR_modify_ldt, 5, sBuffer, 16) != -LX_ENOSYS)
		return 10;
	if (call3(NR_modify_ldt, 0x11, 0x10, 16) != -LX_EFAULT)
		return 11;
	if (call3(NR_modify_ldt, 0, 0x10, 16) != -LX_EFAULT)
		return 12;
	/* every entry: zero, or a present DPL 3 code/data descriptor without
	   the L bit and with D set */
	if (ldt_read(65536) != 65536)
		return 13;
	for (int i = 0; i < 8192; i++) {
		u32 high = sBuffer[i * 2 + 1];
		if (sBuffer[i * 2] == 0 && high == 0)
			continue;
		if ((high & 0xf000) != 0xf000 || (high & 0x00200000) != 0
			|| (high & 0x00400000) == 0 || (high & 0x0800) != 0)
			return 14;
	}
	return 0;
}

static int
load_in_child(int entry)
{
	long pid = call0(NR_fork);
	if (pid == 0) {
		set_fs(LDT_SELECTOR(entry));
		u32 value = fs_word();
		quit(value == 0 ? 1 : 2);
	}
	return wait_status(pid);
}

static int
clear_check(void)
{
	if (ldt_write(0x11, 4, sBlockC, 0xfffff, FLAT_FLAGS) != 0)
		return 1;
	if (ldt_write(0x11, 4, NULL, 0, EMPTY_FLAGS) != 0)
		return 2;
	if (ldt_write(0x11, 5, sBlockC, 0xfffff, FLAT_FLAGS) != 0
		|| ldt_write(1, 5, NULL, 0, FLAT_FLAGS) != 0)
		return 3;
	if (ldt_read(64) != 64 || sBuffer[8] != 0 || sBuffer[9] != 0
		|| sBuffer[10] != 0 || sBuffer[11] != 0)
		return 4;
	if ((load_in_child(4) & 0x7f) != I386_SIGSEGV)
		return 5;
	if ((load_in_child(7) & 0x7f) != I386_SIGSEGV)		/* never written */
		return 6;
	return 0;
}

/* zero (review of #133): base 0 and limit 0, a valid segment of one byte,
   is not the cleared marker; neither with the useable (AVL) bit */
static int
zero_check(void)
{
	if (ldt_write(0x11, 11, NULL, 0, UD_SEG_32BIT) != 0)
		return 1;
	if (ldt_write(0x11, 12, NULL, 0, UD_SEG_32BIT | UD_USEABLE) != 0)
		return 2;
	if (ldt_read(13 * 8) != 13 * 8)
		return 3;
	/* present, DPL 3, data, writable, 32-bit; base and limit 0 */
	const u32 high = 0x00400000 | 0x8000 | 0x7000 | 0x0200;
	if (sBuffer[22] != 0 || (sBuffer[23] & ~0x100u) != high)
		return 4;
	if (sBuffer[24] != 0 || (sBuffer[25] & ~0x100u) != (high | 0x00100000))
		return 5;
	/* and they clear as any other */
	if (ldt_write(0x11, 11, NULL, 0, EMPTY_FLAGS) != 0
		|| ldt_write(0x11, 12, NULL, 0, EMPTY_FLAGS) != 0)
		return 6;
	if (ldt_read(13 * 8) != 13 * 8 || sBuffer[22] != 0 || sBuffer[23] != 0
		|| sBuffer[24] != 0 || sBuffer[25] != 0)
		return 7;
	return 0;
}

static void
thread_body(void)
{
	set_fs(LDT_SELECTOR(3));
	int result = fs_word() == 0xa1a1a1a1 ? 0 : 1;
	set_fs(0);
	if (result == 0 && ldt_write(0x11, 6, sBlockC, 0xfffff, FLAT_FLAGS) != 0)
		result = 2;
	sThreadResult = result;
	sThreadDone = 1;
}

static int
thread_check(void)
{
	sThreadDone = 0;
	if (clone_thread(thread_body) <= 0)
		return 1;
	if (wait_thread() != 0)
		return 2;
	if (sThreadResult != 0)
		return 10 + sThreadResult;
	set_fs(LDT_SELECTOR(6));
	u32 value = fs_word();
	set_fs(0);
	return value == 0xc3c3c3c3 ? 0 : 3;
}

static int
fork_check(void)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		set_fs(LDT_SELECTOR(3));
		if (fs_word() != 0xa1a1a1a1)
			quit(2);
		if (ldt_write(0x11, 3, sBlockB, 0xfffff, FLAT_FLAGS) != 0)
			quit(3);
		set_fs(LDT_SELECTOR(3));
		quit(fs_word() == 0xb2b2b2b2 ? 0 : 4);
	}
	int status = wait_status(pid);
	if (status != 0)
		return 10 + ((status >> 8) & 0xff);
	set_fs(LDT_SELECTOR(3));
	u32 value = fs_word();
	set_fs(0);
	return value == 0xa1a1a1a1 ? 0 : 5;
}

static int
keep_fs(int rounds, u32 magic)
{
	set_fs(LDT_SELECTOR(3));
	for (int i = 0; i < rounds; i++) {
		yield();
		if (get_fs() != LDT_SELECTOR(3))
			return 1;
		if (fs_word() != magic)
			return 2;
	}
	set_fs(0);
	return 0;
}

static int
switch_check(void)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		if (ldt_write(0x11, 3, sBlockB, 0xfffff, FLAT_FLAGS) != 0)
			quit(10);
		quit(10 + keep_fs(3000, 0xb2b2b2b2));
	}
	int failed = keep_fs(3000, 0xa1a1a1a1);
	int status = wait_status(pid);
	if (failed != 0)
		return 1 + failed;
	if (status != 10 << 8)
		return 10 + ((status >> 8) & 0xff);
	return 0;
}

static volatile u16 sNewFs;

static void
fs_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	context->uc_mcontext.fs = sNewFs;
}

static int
signal_check(void)
{
	struct sigaction32 action;
	memset(&action, 0, sizeof(action));
	action.handler = (u32)fs_handler;
	action.flags = SA_SIGINFO | SA_RESTORER;
	action.restorer = (u32)restore_rt32;
	if (call4(NR_rt_sigaction, I386_SIGUSR1, &action, 0, 8) != 0)
		return 1;
	sNewFs = LDT_SELECTOR(3);
	call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
	if (get_fs() != LDT_SELECTOR(3) || fs_word() != 0xa1a1a1a1)
		return 2;
	set_fs(0);

	long pid = call0(NR_fork);
	if (pid < 0)
		return 3;
	if (pid == 0) {
		sNewFs = LDT_SELECTOR(7);		/* never written */
		call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
		quit(4);
	}
	int status = wait_status(pid);
	if ((status & 0x7f) != I386_SIGSEGV)
		return 10 + ((status >> 8) & 0xff);
	return 0;
}

/* dses (review of #133): %ds and %es naming LDT entries */
static u16 sUserDs;
static volatile u16 sSeenDs, sSeenEs, sNewEs;

static void
dses_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	sSeenDs = get_ds();
	sSeenEs = get_es();
	if (sNewEs != 0)
		context->uc_mcontext.es = sNewEs;
}

static int
keep_ds_es(int rounds, u32 magic)
{
	for (int i = 0; i < rounds; i++) {
		yield();
		if (get_ds() != LDT_SELECTOR(10) || get_es() != LDT_SELECTOR(3))
			return 1;
		if (es_word() != magic)
			return 2;
	}
	return 0;
}

static int
dses_check(void)
{
	/* a flat data segment for %ds, so that the code goes on working */
	if (ldt_write(0x11, 10, NULL, 0xfffff, FLAT_FLAGS) != 0)
		return 1;
	struct sigaction32 action;
	memset(&action, 0, sizeof(action));
	action.handler = (u32)dses_handler;
	action.flags = SA_SIGINFO | SA_RESTORER;
	action.restorer = (u32)restore_rt32;
	if (call4(NR_rt_sigaction, I386_SIGUSR1, &action, 0, 8) != 0)
		return 2;

	set_ds_es(LDT_SELECTOR(10), LDT_SELECTOR(3));
	long pid = call0(NR_fork);
	if (pid < 0) {
		set_ds_es(sUserDs, sUserDs);
		return 3;
	}
	if (pid == 0) {
		if (get_ds() != LDT_SELECTOR(10) || get_es() != LDT_SELECTOR(3))
			quit(11);
		if (ldt_write(0x11, 3, sBlockB, 0xfffff, FLAT_FLAGS) != 0)
			quit(12);
		/* a loaded selector keeps the old descriptor until it is loaded
		   again (or the thread is switched; security model section 7) */
		set_ds_es(LDT_SELECTOR(10), LDT_SELECTOR(3));
		quit(20 + keep_ds_es(3000, 0xb2b2b2b2));
	}
	int failed = keep_ds_es(3000, 0xa1a1a1a1);
	int status = wait_status(pid);

	/* a signal handler: the user data segment; then they come back */
	sNewEs = 0;
	call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
	u16 ds = get_ds(), es = get_es();
	u16 seenDs = sSeenDs, seenEs = sSeenEs;
	/* a new %es from the context */
	sNewEs = LDT_SELECTOR(6);
	call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
	u16 newEs = get_es();
	u32 newWord = es_word();
	set_ds_es(sUserDs, sUserDs);

	if (failed != 0)
		return 3 + failed;
	if (status != 20 << 8)
		return 10 + ((status >> 8) & 0xff);
	if (seenDs != sUserDs || seenEs != sUserDs)
		return 6;
	if (ds != LDT_SELECTOR(10) || es != LDT_SELECTOR(3))
		return 7;
	if (newEs != LDT_SELECTOR(6) || newWord != 0xc3c3c3c3)
		return 8;

	/* an entry never written */
	pid = call0(NR_fork);
	if (pid < 0)
		return 9;
	if (pid == 0) {
		sNewEs = LDT_SELECTOR(7);
		call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
		quit(4);
	}
	status = wait_status(pid);
	if ((status & 0x7f) != I386_SIGSEGV)
		return 40 + ((status >> 8) & 0xff);
	return 0;
}

static int
stack_child(void)
{
	if (ldt_write(0x11, 9, NULL, 0xfffff, FLAT_FLAGS) != 0)
		return 1;
	struct user_desc empty;
	empty.entry_number = 9;
	empty.base_addr = 0;
	empty.limit = 0;
	empty.flags = EMPTY_FLAGS;
	long result;
	u32 savedSs;
	/* no stack access between loading %ss and restoring it */
	__asm__ volatile(
		"movl %%ss, %%esi\n\t"
		"movw %w3, %%ss\n\t"
		"int $0x80\n\t"
		"movw %%si, %%ss\n\t"
		: "=a"(result), "=&S"(savedSs)
		: "a"(NR_modify_ldt), "D"(LDT_SELECTOR(9)), "b"(0x11), "c"(&empty),
			"d"(sizeof(empty))
		: "memory");
	(void)savedSs;
	return result != 0 ? 2 : 0;
}

/* the kernel returns to the child (Renguin), or Linux kills it with
   SIGSEGV for the segment its IRET could not load */
static int
stack_check(void)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0)
		quit(stack_child());
	int status = wait_status(pid);
	if (status == 0 || (status & 0x7f) == I386_SIGSEGV)
		return 0;
	return 10 + ((status >> 8) & 0xff);
}

static int
exec_check(char** argv, char** envp)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		char* args[3] = { argv[0], "after_exec", NULL };
		call3(NR_execve, argv[0], args, envp);
		quit(9);
	}
	int status = wait_status(pid);
	return status == 0 ? 0 : 10 + ((status >> 8) & 0xff);
}

void
start(unsigned long* stack)
{
	int argc = (int)stack[0];
	char** argv = (char**)(stack + 1);
	char** envp = argv + argc + 1;

	if (argc > 1 && same(argv[1], "after_exec"))
		quit(ldt_read(64) == 0 && get_fs() == 0 ? 0 : 1);

	int failed = 0;
	int step;
	#define CHECK(name, expression) \
		step = (expression); \
		check(name, step); \
		failed |= step != 0;

	sUserDs = get_ds();
	CHECK("empty", empty_check());
	CHECK("race", race_check());
	CHECK("late", late_check());
	if (failed)
		quit(1);
	CHECK("read", read_check());
	CHECK("highest", highest_check());
	CHECK("refused", refused_check());
	CHECK("clear", clear_check());
	CHECK("zero", zero_check());
	CHECK("thread", thread_check());
	CHECK("fork", fork_check());
	CHECK("switch", switch_check());
	CHECK("signal", signal_check());
	CHECK("dses", dses_check());
	CHECK("stack", stack_check());
	CHECK("exec", exec_check(argv, envp));
	if (failed)
		quit(1);
	say("ok");
	quit(0);
}
