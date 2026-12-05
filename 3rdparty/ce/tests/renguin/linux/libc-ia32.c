/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * The kernel's ia32 entry paths from a Linux x86-64 program (Renga, roadmap
 * R13a; static glibc program, non-PIE so that its code and data lie below
 * 4 GiB). Until Renguin has an i386 call table (R13b), no 32-bit entry may
 * reach any system call table: every one must fault at the instruction,
 * before a call is made. Each probe runs in a child; the parent prints one
 * line per probe, "fault" when the child died by SIGSEGV, SIGBUS or SIGILL
 * (which one depends on the CPU: int 0x80 and SYSENTER raise #GP or #UD,
 * SYSCALL from 32-bit code is #UD on Intel and the kernel's #GP on AMD),
 * the details on stderr. The calls chosen would show if they ran: i386
 * exit(77), write("LEAK") and mkdir(), Haiku's own exit_team(77) (number
 * 62), with the arguments in the i386 registers and in the x86-64 ones.
 *
 *  compat       control: a far return to the 32-bit user code segment
 *               (the 64-bit one minus 16, as on Linux) runs 32-bit code
 *               and comes back
 *  int80_*      int $0x80 from 64-bit code
 *  int80_32     int $0x80 from the 32-bit code segment
 *  int80_persona, int80_32_persona  the same after personality(
 *               PER_LINUX32): the ABI follows the ELF class and the code
 *               segment, not the personality (R13b, review of #129)
 *  syscall32_*  SYSCALL from the 32-bit code segment (on the kernel before
 *               R13a, IA32_MSR_CSTAR was 0: ring 0 ran address 0 on the
 *               user stack, a kernel crash)
 *  sysenter_*   SYSENTER from 64-bit and from 32-bit code
 *  handler32    a SIGSEGV/SIGBUS/SIGILL handler for a fault in 32-bit code
 *               runs as 64-bit code, is told the 32-bit segment and the
 *               instruction (its RIP; si_addr too for SIGILL, 0 with
 *               SI_KERNEL for the SIGSEGV of a #GP, as Linux's
 *               do_general_protection(), batch 18 R13b), and its return
 *               (rt_sigreturn) resumes the 32-bit code after the
 *               instruction, as on Linux
 *  sigreturn_cs a context naming the 32-bit user code segment and a 32-bit
 *               instruction pointer returns to 32-bit code; one naming the
 *               kernel's code segment (8) or another selector (0x23, Linux's
 *               own 32-bit one) returns to 64-bit user code; the 32-bit
 *               segment with an instruction pointer above 4 GiB ends in
 *               SIGSEGV
 * The signal the SYSCALL probe died by goes to /tmp/renguin-ia32-path:
 * SIGSEGV means the kernel's CSTAR stub was reached (its #GP, as Linux
 * reports one since batch 18 R13b; SIGBUS before), SIGILL that the CPU
 * raised #UD and does not use CSTAR (renguin_test ia32.syscall32_path).
 *  no_side_effects  the directory the mkdir probes name does not exist
 */

#define _GNU_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/personality.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

static char sLeak[] = "LEAK\n";
static int sSyscall32Signal;
static char sLeakDir[] = "/tmp/renguin-ia32-leak";

/* The 32-bit probes: probe32_<insn>(nr, a, b, c) loads eax = nr, ebx = a,
 * ecx = b, edx = c (the i386 int 0x80 convention), ebp = b (the i386
 * SYSCALL one), esi = a and edi = a, switches to a stack below 4 GiB and to
 * the 32-bit code segment, executes the instruction (at
 * probe32_<insn>_insn) and, if it ever returns, comes back to 64-bit code
 * and returns eax. */
#define PROBE32(name, insn) \
	__asm__(".text\n.globl " #name "\n.globl " #name "_insn\n" #name ":\n" \
		"\tpush %rbx\n\tpush %rbp\n" \
		"\tmov %rsp, sSavedSp(%rip)\n" \
		"\tlea sStack32Top(%rip), %rsp\n" \
		"\tmov %cs, %r10d\n" \
		"\tsub $8, %rsp\n" \
		"\tlea 2f(%rip), %r11\n" \
		"\tmov %r11d, (%rsp)\n" \
		"\tmov %r10d, 4(%rsp)\n" \
		"\tsub $16, %r10d\n" \
		"\tpush %r10\n" \
		"\tlea 1f(%rip), %r11\n" \
		"\tpush %r11\n" \
		"\tmov %edi, %eax\n\tmov %esi, %ebx\n\txchg %ecx, %edx\n" \
		"\tmov %ecx, %ebp\n\tmov %ebx, %edi\n\tmov %ebx, %esi\n" \
		"\tlretq\n" \
		".code32\n1:\n" #name "_insn:\n\t" insn "\n\tlret\n.code64\n" \
		"2:\tmov sSavedSp(%rip), %rsp\n" \
		"\tmov %eax, %eax\n" \
		"\tpop %rbp\n\tpop %rbx\n\tret\n")

/* For sigreturn_cs: 32-bit code that tells which mode runs it (0x48 is
 * "dec %eax" in 32-bit code, a REX prefix of a nop in 64-bit code), then a
 * far return to sig_back64, which exits with eax: 59 from 32-bit code. */
__asm__(".text\n.globl sig32_land\n.code32\nsig32_land:\n"
	"\tmovl $60, %eax\n\t.byte 0x48, 0x90\n\tlret\n.code64\n"
	".globl sig_back64\nsig_back64:\n\tmov %eax, %edi\n\tcall _exit\n");
extern char sig32_land[], sig_back64[];

__asm__(".bss\n.align 16\nsSavedSp:\n\t.skip 8\n.align 16\n.globl sStack32\nsStack32:\n"
	"\t.skip 65536\nsStack32Top:\n.text\n");
extern char sStack32[65536];

PROBE32(probe32_none, "movl $0x1234, %eax");
PROBE32(probe32_int80, "int $0x80");
PROBE32(probe32_syscall, "syscall");
PROBE32(probe32_sysenter, "sysenter");

long probe32_none(long nr, long a, long b, long c);
long probe32_int80(long nr, long a, long b, long c);
long probe32_syscall(long nr, long a, long b, long c);
long probe32_sysenter(long nr, long a, long b, long c);
extern char probe32_syscall_insn[];

static long
probe64_int80(long nr, long a, long b, long c)
{
	long result;
	register long r10 __asm__("r10") = c;
	__asm__ volatile("int $0x80" : "=a"(result)
		: "a"(nr), "b"(a), "c"(b), "d"(c), "D"(a), "S"(b), "r"(r10)
		: "memory");
	return result;
}

static long
probe64_sysenter(long nr, long a, long b, long c)
{
	long result;
	__asm__ volatile("sysenter" : "=a"(result)
		: "a"(nr), "b"(a), "c"(b), "d"(c), "D"(a), "S"(b)
		: "memory");
	return result;
}

typedef long (*probe_function)(long, long, long, long);

struct probe {
	const char*		name;
	probe_function	function;
	long			nr, a, b, c;
};

#define I386_EXIT	1
#define I386_WRITE	4
#define I386_MKDIR	39
#define HAIKU_EXIT_TEAM	62

static const struct probe kProbes[] = {
	{ "int80_exit", probe64_int80, I386_EXIT, 77, 0, 0 },
	{ "int80_write", probe64_int80, I386_WRITE, 1, (long)sLeak, 5 },
	{ "int80_mkdir", probe64_int80, I386_MKDIR, (long)sLeakDir, 0755, 0 },
	{ "int80_haiku_exit", probe64_int80, HAIKU_EXIT_TEAM, 77, 0, 0 },
	{ "int80_32", probe32_int80, I386_EXIT, 77, 0, 0 },
	/* batch 18 (R13b PR 2, review of #129): personality(PER_LINUX32)
	   changes nothing for a 64-bit program's int $0x80 */
	{ "int80_persona", probe64_int80, I386_EXIT, 77, 0, 0 },
	{ "int80_32_persona", probe32_int80, I386_EXIT, 77, 0, 0 },
	{ "sysenter_64", probe64_sysenter, I386_EXIT, 77, 0, 0 },
	{ "sysenter_32", probe32_sysenter, I386_EXIT, 77, 0, 0 },
	{ "syscall32_exit", probe32_syscall, I386_EXIT, 77, 0, 0 },
	{ "syscall32_write", probe32_syscall, I386_WRITE, 1, (long)sLeak, 5 },
	{ "syscall32_mkdir", probe32_syscall, I386_MKDIR, (long)sLeakDir,
		0755, 0 },
	{ "syscall32_haiku_exit", probe32_syscall, HAIKU_EXIT_TEAM, 77, 0, 0 },
	{ NULL, NULL, 0, 0, 0, 0 }
};


/* Runs function in a child; returns its wait status. */
static int
in_child(void (*function)(const void*), const void* cookie)
{
	fflush(stdout);
	fflush(stderr);
	pid_t child = fork();
	if (child < 0)
		return -1;
	if (child == 0) {
		function(cookie);
		_exit(0);
	}
	int status;
	while (waitpid(child, &status, 0) < 0) {
		if (errno != EINTR)
			return -1;
	}
	return status;
}


static void
run_probe(const void* cookie)
{
	const struct probe* probe = cookie;
	if (strstr(probe->name, "_persona") != NULL)
		personality(PER_LINUX32);
	long result = probe->function(probe->nr, probe->a, probe->b, probe->c);
	fprintf(stderr, "%s: returned %ld\n", probe->name, result);
	_exit(3);
}


static void
run_none(const void* cookie)
{
	(void)cookie;
	_exit(probe32_none(0, 0, 0, 0) == 0x1234 ? 42 : 4);
}


static volatile int sHandlerResult;
static volatile int sHandlerSignal;
static unsigned short sCs64;

static unsigned short
current_cs(void)
{
	unsigned short cs;
	__asm__ volatile("mov %%cs, %0" : "=r"(cs));
	return cs;
}

static void
fault_handler(int signal, siginfo_t* info, void* _context)
{
	ucontext_t* context = _context;
	unsigned short cs;
	__asm__ volatile("mov %%cs, %0" : "=r"(cs));
	greg_t* regs = context->uc_mcontext.gregs;
	unsigned short savedCs = (unsigned short)(regs[REG_CSGSFS] & 0xffff);
	// a #GP: SIGSEGV with SI_KERNEL and si_addr 0 (Linux); else the
	// instruction's address
	int generalProtection = signal == SIGSEGV && info->si_code == 0x80;
	void* wantAddress = generalProtection ? NULL
		: (void*)probe32_syscall_insn;
	if (info->si_addr != wantAddress
		|| (unsigned long)regs[REG_RIP]
			!= (unsigned long)probe32_syscall_insn) {
		sHandlerResult = 10;
	} else if (savedCs != (unsigned short)(cs - 16))
		sHandlerResult = 11;
	else
		sHandlerResult = 60;
	fprintf(stderr, "handler32: signal %d, si_addr %p, rip %#lx, cs %#x, "
		"saved cs %#x\n", signal, info->si_addr,
		(unsigned long)regs[REG_RIP], cs, savedCs);
	if (sHandlerResult != 60 || cs != sCs64)
		_exit(sHandlerResult == 60 ? 12 : sHandlerResult);
	sHandlerSignal = signal;
	/* resume after the 2-byte instruction, in the 32-bit code */
	regs[REG_RIP] += 2;
}


static void
run_handler(const void* cookie)
{
	(void)cookie;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = fault_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSEGV, &action, NULL);
	sigaction(SIGBUS, &action, NULL);
	sigaction(SIGILL, &action, NULL);
	sHandlerResult = 0;
	sCs64 = current_cs();
	long result = probe32_syscall(I386_EXIT, 77, 0, 0);
	fprintf(stderr, "handler32: back in 64-bit code, eax %#lx, signal %d\n",
		result, sHandlerSignal);
	_exit(sHandlerResult == 60 && result == I386_EXIT
		&& current_cs() == sCs64 ? 61 : 5);
}


enum { FORGE_32, FORGE_32_HIGH_IP, FORGE_KERNEL, FORGE_OTHER };
static int sForge;
static unsigned short sForgedCs;

static void
usr1_handler(int signal, siginfo_t* info, void* _context)
{
	(void)signal; (void)info;
	ucontext_t* context = _context;
	greg_t* regs = context->uc_mcontext.gregs;
	regs[REG_CSGSFS] = (regs[REG_CSGSFS] & ~(greg_t)0xffff) | sForgedCs;
	if (sForge == FORGE_32) {
		/* 32-bit code with a stack below 4 GiB: [esp] = 64-bit return */
		unsigned int* stack
			= (unsigned int*)(sStack32 + sizeof(sStack32) - 16);
		stack[0] = (unsigned int)(unsigned long)sig_back64;
		stack[1] = sCs64;
		regs[REG_RSP] = (greg_t)(unsigned long)stack;
		regs[REG_RIP] = (greg_t)(unsigned long)sig32_land;
	} else if (sForge == FORGE_32_HIGH_IP)
		regs[REG_RIP] = (greg_t)0x100001000UL;
}


static void
run_sigreturn_cs(const void* cookie)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = usr1_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &action, NULL);
	sForge = *(const int*)cookie;
	sCs64 = current_cs();
	sForgedCs = sForge == FORGE_KERNEL ? 8
		: sForge == FORGE_OTHER ? 0x23 : sCs64 - 16;
	raise(SIGUSR1);
	unsigned short after = current_cs();
	fprintf(stderr, "sigreturn_cs %d: forged %#x, cs %#x before, %#x after\n",
		sForge, sForgedCs, sCs64, after);
	_exit(after == sCs64 ? 62 : 6);
}


static int
is_fault(int status)
{
	return WIFSIGNALED(status) && (WTERMSIG(status) == SIGSEGV
		|| WTERMSIG(status) == SIGBUS || WTERMSIG(status) == SIGILL);
}


static int
exited_with(int status, int code)
{
	return WIFEXITED(status) && WEXITSTATUS(status) == code;
}


int
main(void)
{
	rmdir(sLeakDir);

	int status = in_child(run_none, NULL);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 42)
		printf("compat\n");
	else
		printf("compat: status %#x\n", status);

	for (int i = 0; kProbes[i].name != NULL; i++) {
		status = in_child(run_probe, &kProbes[i]);
		if (is_fault(status))
			printf("%s fault\n", kProbes[i].name);
		else if (WIFSIGNALED(status))
			printf("%s signal %d\n", kProbes[i].name, WTERMSIG(status));
		else
			printf("%s exit %d\n", kProbes[i].name, WEXITSTATUS(status));
		if (WIFSIGNALED(status)) {
			fprintf(stderr, "%s: signal %d\n", kProbes[i].name,
				WTERMSIG(status));
			if (strcmp(kProbes[i].name, "syscall32_exit") == 0)
				sSyscall32Signal = WTERMSIG(status);
		}
	}

	status = in_child(run_handler, NULL);
	int handlerStatus = status;
	if (WIFEXITED(status) && WEXITSTATUS(status) == 61)
		printf("handler32\n");
	else
		printf("handler32: status %#x\n", status);

	static const int kForges[] = { FORGE_32, FORGE_32_HIGH_IP, FORGE_KERNEL,
		FORGE_OTHER };
	int forged[4];
	for (int i = 0; i < 4; i++)
		forged[i] = in_child(run_sigreturn_cs, &kForges[i]);
	if (exited_with(forged[0], 59)
		&& WIFSIGNALED(forged[1]) && WTERMSIG(forged[1]) == SIGSEGV
		&& exited_with(forged[2], 62) && exited_with(forged[3], 62)) {
		printf("sigreturn_cs\n");
	} else {
		printf("sigreturn_cs: status %#x %#x %#x %#x\n", forged[0], forged[1],
			forged[2], forged[3]);
	}

	/* which path the SYSCALL probes took (renguin_test reports it) */
	FILE* path = fopen("/tmp/renguin-ia32-path", "w");
	if (path != NULL) {
		fprintf(path, "%s\n", sSyscall32Signal == SIGSEGV
			? "SIGSEGV: CSTAR stub reached (#GP as Linux reports it)"
			: sSyscall32Signal == SIGBUS
			? "SIGBUS: CSTAR stub reached (#GP as Renguin reported it "
				"before R13b)"
			: sSyscall32Signal == SIGILL
				? "SIGILL: #UD, the CPU does not use CSTAR; stub not exercised"
				: "no fault");
		fclose(path);
	}
	(void)handlerStatus;

	struct stat st;
	if (stat(sLeakDir, &st) != 0 && errno == ENOENT)
		printf("no_side_effects\n");
	else
		printf("no_side_effects: %s exists\n", sLeakDir);

	printf("ok\n");
	return 0;
}
