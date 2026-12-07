/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * i386 thread areas (batch 18, roadmap R13b PR 4), without libc: the three
 * per-thread GDT TLS entries of x86-64 Linux, 12-14 (selectors 0x63, 0x6b,
 * 0x73; an i386 Linux kernel has 6-8). One
 * line per check, then "ok".
 *
 *  alloc     set_thread_area with entry -1 takes entry 12; %gs = 0x63
 *            reads and writes the block through it
 *  get       get_thread_area gives back base, limit and flags
 *  slots     -1 takes 13, then 14, then fails with ESRCH; an empty
 *            descriptor clears 14 (read back empty) and -1 takes it again
 *  zero      (review of #133) a writable 32-bit segment of base 0 and
 *            limit 0, with and without the useable (AVL) bit, reads back
 *            as written, not as empty, and entry -1 does not take it
 *  refused   entries 11 and 15, a 16-bit, code, not-present or read-only
 *            descriptor and the lm bit are EINVAL (read-only: Renguin
 *            only, Linux takes it; security model section 7);
 *            get_thread_area of 15 is EINVAL, a bad pointer EFAULT
 *  switch    this process and a fork child, each with its own block in
 *            entry 12, yield 3000 times: each keeps %gs and its own block
 *  fork      a fork child has the parent's %gs and entries
 *  thread    a clone(CLONE_SETTLS) thread has the parent's %gs and entry 12,
 *            its own entry 13 from the user_desc; the parent's 13 is as it was
 *  signal    the sigcontext has the thread's %fs and %gs; a handler's new
 *            %gs (another entry) is loaded by rt_sigreturn; a kernel
 *            selector (0x10) in it ends the program with SIGSEGV (Linux
 *            loads a null selector instead; section 7)
 *  inuse     clearing the entry %fs names leaves %fs null, as on Linux
 *  stack     in a child, %ss naming entry 14 while an int $0x80 clears
 *            entry 14: the kernel returns to the child, or kills it with
 *            SIGSEGV as Linux does (an IRET that faulted in ring 0 would be
 *            a kernel panic)
 *  exec      after execve, %gs is null and the entries are empty
 *
 * "spin <seconds>" (used by renguin_test's ia32.native_segments): this
 * process and a fork child keep switching %gs between entries 12 and 13
 * (each with its own blocks) and yielding; prints "spin" once set up,
 * "spin ok" at the end.
 */

#include "sys32.h"

#define NR_clone			120
#define NR_sched_yield		158
#define NR_set_thread_area	243
#define NR_get_thread_area	244

#define LX_EINVAL	22
#define LX_EFAULT	14
#define LX_ESRCH	3

/* the TLS entries' selectors */
#define SEL_A	0x63
#define SEL_B	0x6b
#define SEL_C	0x73

/* struct user_desc's flag bits */
#define UD_SEG_32BIT		0x01
#define UD_CONTENTS_CODE	0x04	/* contents 2 */
#define UD_READ_EXEC_ONLY	0x08
#define UD_LIMIT_IN_PAGES	0x10
#define UD_SEG_NOT_PRESENT	0x20
#define UD_USEABLE			0x40
#define UD_LM				0x80

struct user_desc {
	int		entry_number;
	u32		base_addr;
	u32		limit;
	u32		flags;
};

#define FLAT_FLAGS	(UD_SEG_32BIT | UD_LIMIT_IN_PAGES)
#define EMPTY_FLAGS	(UD_READ_EXEC_ONLY | UD_SEG_NOT_PRESENT)

static volatile u32 sBlockA[4] = { 0xa1a1a1a1, 0, 0, 0 };
static volatile u32 sBlockB[4] = { 0xb2b2b2b2, 0, 0, 0 };
static volatile u32 sBlockC[4] = { 0xc3c3c3c3, 0, 0, 0 };
static volatile u32 sBlockD[4] = { 0xd4d4d4d4, 0, 0, 0 };

static u16
get_gs(void)
{
	u16 value;
	__asm__ volatile("movw %%gs, %0" : "=r"(value));
	return value;
}

static u16
get_fs(void)
{
	u16 value;
	__asm__ volatile("movw %%fs, %0" : "=r"(value));
	return value;
}

static void
set_gs(u16 value)
{
	__asm__ volatile("movw %0, %%gs" : : "r"(value) : "memory");
}

static void
set_fs(u16 value)
{
	__asm__ volatile("movw %0, %%fs" : : "r"(value) : "memory");
}

static u32
gs_word(u32 offset)
{
	u32 value;
	__asm__ volatile("movl %%gs:(%1), %0" : "=r"(value) : "r"(offset)
		: "memory");
	return value;
}

static void
set_gs_word(u32 offset, u32 value)
{
	__asm__ volatile("movl %0, %%gs:(%1)" : : "r"(value), "r"(offset)
		: "memory");
}

static long
set_area(int entry, volatile void* base, u32 limit, u32 flags,
	int* _entry)
{
	struct user_desc desc;
	desc.entry_number = entry;
	desc.base_addr = (u32)base;
	desc.limit = limit;
	desc.flags = flags;
	long result = call1(NR_set_thread_area, &desc);
	if (_entry != NULL)
		*_entry = desc.entry_number;
	return result;
}

static long
get_area(int entry, struct user_desc* desc)
{
	memset(desc, 0x5a, sizeof(*desc));
	desc->entry_number = entry;
	return call1(NR_get_thread_area, desc);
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

/* --- alloc, get, slots, refused --- */

static int
alloc_check(void)
{
	int entry = 0;
	if (set_area(-1, sBlockA, 0xfffff, FLAT_FLAGS, &entry) != 0)
		return 1;
	if (entry != 12)
		return 2;
	set_gs(SEL_A);
	if (get_gs() != SEL_A)
		return 3;
	if (gs_word(0) != 0xa1a1a1a1)
		return 4;
	set_gs_word(4, 0x12345678);
	if (sBlockA[1] != 0x12345678)
		return 5;
	return 0;
}

static int
get_check(void)
{
	struct user_desc desc;
	if (get_area(12, &desc) != 0)
		return 1;
	if (desc.entry_number != 12 || desc.base_addr != (u32)sBlockA
		|| desc.limit != 0xfffff)
		return 2;
	if ((desc.flags & 0x7f) != FLAT_FLAGS)
		return 3;
	return 0;
}

static int
slots_check(void)
{
	int entry = 0;
	if (set_area(-1, sBlockC, 0xfffff, FLAT_FLAGS, &entry) != 0 || entry != 13)
		return 1;
	if (set_area(-1, sBlockD, 0xfffff, FLAT_FLAGS, &entry) != 0 || entry != 14)
		return 2;
	if (set_area(-1, sBlockD, 0xfffff, FLAT_FLAGS, &entry) != -LX_ESRCH)
		return 3;
	/* Linux's "empty" descriptor clears an entry */
	if (set_area(14, NULL, 0, EMPTY_FLAGS, NULL) != 0)
		return 4;
	struct user_desc desc;
	if (get_area(14, &desc) != 0 || desc.base_addr != 0 || desc.limit != 0
		|| (desc.flags & 0x7f) != EMPTY_FLAGS)
		return 5;
	if (set_area(-1, sBlockD, 0xfffff, FLAT_FLAGS, &entry) != 0 || entry != 14)
		return 6;
	return 0;
}

static int
zero_check(void)
{
	/* entries 12-14 are in use; 14 becomes a one-byte segment at 0 */
	static const u32 kFlags[2] = { UD_SEG_32BIT, UD_SEG_32BIT | UD_USEABLE };
	for (int i = 0; i < 2; i++) {
		if (set_area(14, NULL, 0, kFlags[i], NULL) != 0)
			return 1 + i * 10;
		struct user_desc desc;
		if (get_area(14, &desc) != 0 || desc.base_addr != 0
			|| desc.limit != 0 || (desc.flags & 0x7f) != kFlags[i])
			return 2 + i * 10;
		int entry = 0;
		if (set_area(-1, sBlockD, 0xfffff, FLAT_FLAGS, &entry) != -LX_ESRCH)
			return 3 + i * 10;
	}
	if (set_area(14, sBlockD, 0xfffff, FLAT_FLAGS, NULL) != 0)
		return 30;
	return 0;
}

static int
refused_check(void)
{
	if (set_area(11, sBlockA, 0xfffff, FLAT_FLAGS, NULL) != -LX_EINVAL)
		return 1;
	if (set_area(15, sBlockA, 0xfffff, FLAT_FLAGS, NULL) != -LX_EINVAL)
		return 2;
	if (set_area(14, sBlockA, 0xffff, 0, NULL) != -LX_EINVAL)	/* 16-bit */
		return 3;
	if (set_area(14, sBlockA, 0xfffff, FLAT_FLAGS | UD_CONTENTS_CODE, NULL)
			!= -LX_EINVAL)
		return 4;
	if (set_area(14, sBlockA, 0xfffff, FLAT_FLAGS | UD_SEG_NOT_PRESENT, NULL)
			!= -LX_EINVAL)
		return 5;
	if (set_area(14, sBlockA, 0xfffff, FLAT_FLAGS | UD_READ_EXEC_ONLY, NULL)
			!= -LX_EINVAL)
		return 6;
	if (set_area(14, sBlockA, 0xfffff, FLAT_FLAGS | UD_LM, NULL) != -LX_EINVAL)
		return 7;
	struct user_desc desc;
	if (get_area(15, &desc) != -LX_EINVAL)
		return 8;
	if (call1(NR_set_thread_area, 0x10) != -LX_EFAULT)
		return 9;
	/* entry 14 is still what slots set */
	if (get_area(14, &desc) != 0 || desc.base_addr != (u32)sBlockD)
		return 10;
	return 0;
}

/* --- switch, fork --- */

static int
keep_block(int rounds, u32 magic)
{
	for (int i = 0; i < rounds; i++) {
		yield();
		if (get_gs() != SEL_A)
			return 1;
		if (gs_word(0) != magic)
			return 2;
	}
	return 0;
}

static int
switch_check(void)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		/* the child's own block in its entry 12 */
		sBlockB[0] = 0xbeefbeef;
		if (set_area(12, sBlockB, 0xfffff, FLAT_FLAGS, NULL) != 0)
			quit(10);
		set_gs(SEL_A);
		quit(10 + keep_block(3000, 0xbeefbeef));
	}
	int failed = keep_block(3000, 0xa1a1a1a1);
	int status = wait_status(pid);
	if (failed != 0)
		return 1 + failed;
	if (status != 10 << 8)
		return 10 + ((status >> 8) & 0xff);
	return 0;
}

static int
fork_check(void)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		struct user_desc desc;
		if (get_gs() != SEL_A || gs_word(0) != 0xa1a1a1a1)
			quit(2);
		if (get_area(13, &desc) != 0 || desc.base_addr != (u32)sBlockC)
			quit(3);
		quit(0);
	}
	int status = wait_status(pid);
	return status == 0 ? 0 : 10 + ((status >> 8) & 0xff);
}

/* --- thread --- */

#define CLONE_THREAD_FLAGS	(0x100 | 0x200 | 0x400 | 0x800 | 0x10000 \
	| 0x40000)
#define CLONE_SETTLS		0x80000

static u32 sThreadStack[2048] __attribute__((aligned(16)));
static volatile int sThreadResult;
static volatile int sThreadDone;

static long
clone_thread(u32 flags, u32* stack, struct user_desc* tls)
{
	long result;
	/* i386 clone(flags, stack, parent_tid, tls, child_tid); the child
	   pops the function from its new stack, runs it and exits */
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
		: "a"(NR_clone), "b"(flags), "c"(stack), "d"(0), "S"(tls), "D"(0)
		: "memory");
	return result;
}

static void
thread_body(void)
{
	int result = 0;
	if (get_gs() != SEL_A || gs_word(0) != 0xa1a1a1a1)
		result = 1;		/* the parent's %gs and entry 12 */
	set_gs(SEL_B);
	if (result == 0 && gs_word(0) != 0xb2b2b2b2)
		result = 2;		/* its own entry 13 */
	set_gs(SEL_A);
	sThreadResult = result;
	sThreadDone = 1;
}

static int
thread_check(void)
{
	struct user_desc desc;
	desc.entry_number = 13;
	desc.base_addr = (u32)sBlockB;
	desc.limit = 0xfffff;
	desc.flags = FLAT_FLAGS;
	sBlockB[0] = 0xb2b2b2b2;
	u32* stack = sThreadStack + 2048;
	*--stack = (u32)thread_body;
	sThreadDone = 0;
	long tid = clone_thread(CLONE_THREAD_FLAGS | CLONE_SETTLS, stack, &desc);
	if (tid <= 0)
		return 1;
	s64 end = now_ms() + 10000;
	while (!sThreadDone && now_ms() < end)
		yield();
	if (!sThreadDone)
		return 2;
	if (sThreadResult != 0)
		return 10 + sThreadResult;
	/* the parent's entry 13 is still C */
	set_gs(SEL_B);
	u32 value = gs_word(0);
	set_gs(SEL_A);
	if (value != 0xc3c3c3c3)
		return 3;
	return 0;
}

/* --- signal --- */

static volatile u16 sSeenFs, sSeenGs;
static volatile u16 sNewGs;

static void
gs_handler(int signal, struct siginfo32* info, struct ucontext32* context)
{
	(void)signal;
	(void)info;
	sSeenFs = context->uc_mcontext.fs;
	sSeenGs = context->uc_mcontext.gs;
	context->uc_mcontext.gs = sNewGs;
}

static long
set_handler(int signal, void* handler)
{
	struct sigaction32 action;
	memset(&action, 0, sizeof(action));
	action.handler = (u32)handler;
	action.flags = SA_SIGINFO | SA_RESTORER;
	action.restorer = (u32)restore_rt32;
	return call4(NR_rt_sigaction, signal, &action, 0, 8);
}

static int
signal_check(void)
{
	if (set_handler(I386_SIGUSR1, gs_handler) != 0)
		return 1;
	set_fs(SEL_C);
	set_gs(SEL_A);
	sNewGs = SEL_B;
	call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
	if (sSeenFs != SEL_C || sSeenGs != SEL_A)
		return 2;
	if (get_gs() != SEL_B || gs_word(0) != 0xc3c3c3c3)
		return 3;
	set_gs(SEL_A);
	set_fs(0);

	long pid = call0(NR_fork);
	if (pid < 0)
		return 4;
	if (pid == 0) {
		sNewGs = 0x10;		/* the kernel's data segment */
		call2(NR_kill, call0(NR_getpid), I386_SIGUSR1);
		quit(5);
	}
	int status = wait_status(pid);
	if ((status & 0x7f) != I386_SIGSEGV)
		return 10 + ((status >> 8) & 0xff);
	return 0;
}

/* --- inuse, stack --- */

static int
inuse_check(void)
{
	set_fs(SEL_C);
	if (get_fs() != SEL_C)
		return 1;
	if (set_area(14, NULL, 0, EMPTY_FLAGS, NULL) != 0)
		return 2;
	if (get_fs() != 0)
		return 3;
	return 0;
}

static int
stack_child(void)
{
	/* entry 14: a flat writable data segment, as the user data segment */
	if (set_area(14, NULL, 0xfffff, FLAT_FLAGS, NULL) != 0)
		return 1;
	struct user_desc empty;
	empty.entry_number = 14;
	empty.base_addr = 0;
	empty.limit = 0;
	empty.flags = EMPTY_FLAGS;
	long result;
	u32 savedSs;
	/* no stack access between loading %ss and restoring it */
	__asm__ volatile(
		"movl %%ss, %%edx\n\t"
		"movw %w3, %%ss\n\t"
		"int $0x80\n\t"
		"movw %%dx, %%ss\n\t"
		: "=a"(result), "=&d"(savedSs)
		: "a"(NR_set_thread_area), "r"(SEL_C), "b"(&empty)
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

/* --- exec --- */

static int
after_exec(void)
{
	struct user_desc desc;
	if (get_gs() != 0 || get_fs() != 0)
		return 1;
	for (int entry = 12; entry <= 14; entry++) {
		if (get_area(entry, &desc) != 0 || desc.base_addr != 0
			|| (desc.flags & 0x7f) != EMPTY_FLAGS)
			return 2;
	}
	return 0;
}

static int
exec_check(char** argv, char** envp)
{
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		set_gs(SEL_A);
		char* args[3] = { argv[0], "after_exec", NULL };
		call3(NR_execve, argv[0], args, envp);
		quit(9);
	}
	int status = wait_status(pid);
	return status == 0 ? 0 : 10 + ((status >> 8) & 0xff);
}

/* --- spin --- */

static int
spin(int seconds)
{
	volatile u32* first = sBlockA;
	volatile u32* second = sBlockB;
	sBlockA[0] = 0x11111111;
	sBlockB[0] = 0x22222222;
	long pid = call0(NR_fork);
	if (pid < 0)
		return 1;
	if (pid == 0) {
		/* the child's own blocks: the same entries, other contents */
		first = sBlockC;
		second = sBlockD;
		sBlockC[0] = 0x33333333;
		sBlockD[0] = 0x44444444;
	}
	if (set_area(12, first, 0xfffff, FLAT_FLAGS, NULL) != 0
		|| set_area(13, second, 0xfffff, FLAT_FLAGS, NULL) != 0)
		quit(pid == 0 ? 2 : 1);
	if (pid != 0)
		say("spin");
	int failed = 0;
	s64 end = now_ms() + seconds * 1000;
	while (failed == 0 && now_ms() < end) {
		for (int i = 0; i < 100 && failed == 0; i++) {
			set_gs(SEL_A);
			yield();
			if (get_gs() != SEL_A || gs_word(0) != first[0])
				failed = 3;
			set_gs(SEL_B);
			yield();
			if (get_gs() != SEL_B || gs_word(0) != second[0])
				failed = 4;
		}
	}
	if (pid == 0)
		quit(failed);
	int status = wait_status(pid);
	if (failed == 0 && status != 0)
		failed = 10 + ((status >> 8) & 0xff);
	check("spin ok", failed);
	return failed;
}

static int
number(const char* text)
{
	int value = 0;
	while (*text >= '0' && *text <= '9')
		value = value * 10 + *text++ - '0';
	return value;
}

void
start(unsigned long* stack)
{
	int argc = (int)stack[0];
	char** argv = (char**)(stack + 1);
	char** envp = argv + argc + 1;

	if (argc > 1 && same(argv[1], "after_exec"))
		quit(after_exec());
	if (argc > 2 && same(argv[1], "spin"))
		quit(spin(number(argv[2])));

	int failed = 0;
	int step;
	#define CHECK(name, expression) \
		step = (expression); \
		check(name, step); \
		failed |= step != 0;

	CHECK("alloc", alloc_check());
	if (failed)
		quit(1);
	CHECK("get", get_check());
	CHECK("slots", slots_check());
	CHECK("zero", zero_check());
	CHECK("refused", refused_check());
	CHECK("switch", switch_check());
	CHECK("fork", fork_check());
	CHECK("thread", thread_check());
	CHECK("signal", signal_check());
	CHECK("inuse", inuse_check());
	CHECK("stack", stack_check());
	CHECK("exec", exec_check(argv, envp));
	if (failed)
		quit(1);
	say("ok");
	quit(0);
}
