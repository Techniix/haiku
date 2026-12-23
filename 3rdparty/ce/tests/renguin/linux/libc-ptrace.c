/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * ptrace() and process_vm_readv()/writev() for Linux programs (batch 17,
 * R7; docs/design/renguin-security-model.md section 4.7). Static glibc
 * program; ptrace through the raw system call, so that PEEK* store their
 * word where data points (the kernel's ABI, not glibc's wrapper). One line
 * per part, then "ok". The expectations were written from the Linux 6.1
 * sources (kernel/ptrace.c, arch/x86/kernel/ptrace.c, kernel/signal.c's
 * ptrace_signal() and do_jobctl_trap(), mm/process_vm_access.c,
 * fs/proc/base.c's mem_rw(), security/yama/yama_lsm.c) and checked by
 * running this program on a Linux host (ptrace_scope 1, not root: "uid"
 * and "setuid" then print "unchecked").
 *
 *  traceme     PTRACE_TRACEME: a raise()d signal stops the child, siginfo
 *              SI_TKILL; CONT 0 suppresses it; a second TRACEME EPERM
 *  peekpoke    PEEKDATA/POKEDATA of a global; PEEKTEXT of code; POKETEXT
 *              into read-only text (a private copy: the tracer's own code
 *              is unchanged); an unmapped address EIO; an untraced pid
 *              ESRCH
 *  regs        at an int3: SIGTRAP with SI_KERNEL, rip after the int3,
 *              cs 0x33; GETREGS/SETREGS, PEEKUSER/POKEUSER of rbx and of
 *              a debug register, GETREGSET NT_PRSTATUS (and a short one),
 *              PTRACE_ARCH_PRCTL's FS base; bad user offsets EIO
 *  fpregs      GETFPREGS and SETFPREGS (xmm0 read, xmm1 written),
 *              GETREGSET NT_PRFPREG and NT_X86_XSTATE (x87 and SSE in the
 *              mask at sw_reserved)
 *  singlestep  two steps over nops: SIGTRAP with TRAP_TRACE, rip one
 *              further each, no TF in the flags the tracer sees
 *  syscall     PTRACE_SYSCALL with TRACESYSGOOD: enter and exit stops
 *              (SIGTRAP|0x80), PTRACE_GET_SYSCALL_INFO's op and number; a
 *              getpid() skipped (orig_rax -1) whose result the tracer sets
 *  events      TRACEFORK, TRACECLONE, TRACEEXEC, TRACEEXIT: the events
 *              and their messages; the new child and thread start stopped
 *              and their ends reach the tracer (__WALL), which is not the
 *              grandchild's parent
 *  vfork       TRACEVFORK and TRACEVFORKDONE
 *  seize       PTRACE_SEIZE (no stop), INTERRUPT (PTRACE_EVENT_STOP,
 *              SIGTRAP), a SIGSTOP's signal-delivery-stop, the group-stop
 *              (PTRACE_EVENT_STOP, SIGSTOP), LISTEN until SIGCONT; SEIZE
 *              with addr EIO, INTERRUPT of a TRACEME child EIO, LISTEN in
 *              a signal-delivery-stop EIO
 *  attach      PTRACE_ATTACH's SIGSTOP, a second ATTACH EPERM, the
 *              caller itself EPERM, a bad signal EIO, DETACH, then ESRCH
 *  kill        PTRACE_KILL
 *  siginfo     GETSIGINFO (SI_USER, the sender), SETSIGINFO, a signal
 *              replaced by another at CONT
 *  exitkill    a sibling named with PR_SET_PTRACER seizes with
 *              PTRACE_O_EXITKILL and exits: the tracee is killed
 *  nonparent   a tracer that is not the parent waits for the tracee's end;
 *              the parent still reaps it
 *  process_vm  process_vm_readv()/writev(): a transfer, a partial one, a
 *              fault EFAULT, flags EINVAL, too many vectors EINVAL, no
 *              such process ESRCH, a non-descendant EPERM
 *  procmem     /proc/<pid>/mem: pread and pwrite, an unmapped address EIO,
 *              a non-descendant's EACCES
 *  seccomp     SECCOMP_RET_TRACE with PTRACE_O_TRACESECCOMP:
 *              PTRACE_EVENT_SECCOMP with the filter's data, a call the
 *              tracer skips, one it lets run
 *  perm        ptrace_scope 1: a sibling EPERM; pid 1 EPERM; the parent
 *              (on Renga a native program) EPERM
 *  dumpable    PR_SET_DUMPABLE 0: ATTACH, process_vm_readv() EPERM,
 *              /proc/<pid>/mem EACCES; PR_GET_DUMPABLE; 2 EINVAL
 *  uid         (as root; on Renga with RENGUIN_ROOT=1) a tracer of another
 *              uid EPERM, of the same uid allowed
 *  setuid      (as root) a team running a set-uid program: Renga refuses
 *              even root (stricter than Linux, where CAP_SYS_PTRACE may)
 *  pidns       inside a new PID namespace a process outside is ESRCH (for
 *              ATTACH and process_vm_readv()), one inside may be traced
 *  review fix round of PR #103:
 *  memexec     /proc/self/mem opened before an exec reaches nothing of the
 *              new program (Mempodipper); _suid (as root) a set-uid one,
 *              _native (Renga) a native one
 *  forkpoke    POKETEXT into a tracee that forked: its child keeps the
 *              original text
 *  exitkill_many  PTRACE_O_EXITKILL kills all of 24 tracees
 *  exitkill_stopped  and all of 40 in a ptrace-stop, the tracer ending at
 *              once (follow-up of PR #103)
 *  filters     a filtered tracer may not attach to an unfiltered child
 *              (Renga's rule; Linux allows it)
 *  traceme_suid (as root) a set-uid program's TRACEME is refused to a
 *              parent without CAP_SYS_PTRACE
 *  dumpdrop    (as root) a daemon that dropped to uid 1000 is not dumpable:
 *              another uid 1000 process cannot read its /proc files
 *  unreadable  a --x program's process is not dumpable
 *  regs also checks what the kernel refuses (kernel rip and FS base, a
 *  kernel address in DR0, enabling DR7, MXCSR's reserved bits).
 *  scratch     with Renguin's kernel-only scratch areas (PR #101), the
 *              tracer reads none: process_vm_readv() EFAULT, PEEKDATA EIO,
 *              /proc/<pid>/mem EIO (nothing checked without them)
 */

#define _GNU_SOURCE
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PT_TRACEME			0
#define PT_PEEKTEXT			1
#define PT_PEEKDATA			2
#define PT_PEEKUSER			3
#define PT_POKETEXT			4
#define PT_POKEDATA			5
#define PT_POKEUSER			6
#define PT_CONT				7
#define PT_KILL				8
#define PT_SINGLESTEP		9
#define PT_GETREGS			12
#define PT_SETREGS			13
#define PT_GETFPREGS		14
#define PT_SETFPREGS		15
#define PT_ATTACH			16
#define PT_DETACH			17
#define PT_SYSCALL			24
#define PT_ARCH_PRCTL		30
#define PT_SETOPTIONS		0x4200
#define PT_GETEVENTMSG		0x4201
#define PT_GETSIGINFO		0x4202
#define PT_SETSIGINFO		0x4203
#define PT_GETREGSET		0x4204
#define PT_SEIZE			0x4206
#define PT_INTERRUPT		0x4207
#define PT_LISTEN			0x4208
#define PT_GET_SYSCALL_INFO	0x420e

#define O_SYSGOOD		0x01
#define O_FORK			0x02
#define O_VFORK			0x04
#define O_CLONE			0x08
#define O_EXEC			0x10
#define O_VFORKDONE		0x20
#define O_EXIT			0x40
#define O_SECCOMP		0x80
#define O_EXITKILL		0x100000

#define EV_FORK			1
#define EV_VFORK		2
#define EV_CLONE		3
#define EV_EXEC			4
#define EV_VFORK_DONE	5
#define EV_EXIT			6
#define EV_SECCOMP		7
#define EV_STOP			128

#define ARCH_GET_FS_	0x1003
#define LX_WALL			0x40000000
#define LX_SI_KERNEL	0x80
#define LX_TRAP_TRACE	2
#define LX_SET_PTRACER	0x59616d61

static const char* sPart;
static int sFailures;
static int sPartFailures;
static int sRenguin;

static volatile long sTarget = 0x1122334455667788L;
static volatile long sRegsResult;
static volatile uint64_t sXmmResult;


static long
call(long result)
{
	return result == -1 ? -errno : result;
}


static long
pt(long request, pid_t pid, const void* addr, const void* data)
{
	return call(syscall(SYS_ptrace, request, pid, addr, data));
}


static long
ptl(long request, pid_t pid, long addr, long data)
{
	return call(syscall(SYS_ptrace, request, pid, addr, data));
}


//! Failures also go to the kernel's serial log where there is one (Renga's
//! /dev/dprintf): renguin_test shows only the start of the output
static void
log_failure(const char* line)
{
	int fd = open("/dev/dprintf", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	char buffer[320];
	int length = snprintf(buffer, sizeof(buffer), "libc-ptrace: %s", line);
	if (length > 0)
		write(fd, buffer, length < (int)sizeof(buffer) ? length
			: (int)sizeof(buffer) - 1);
	close(fd);
}


static void
expect(long result, long want, const char* what)
{
	if (result != want) {
		char line[256];
		snprintf(line, sizeof(line), "FAIL %s: %s gave %ld (%#lx), want %ld "
			"(%#lx)\n", sPart, what, result, result, want, want);
		fputs(line, stdout);
		log_failure(line);
		sPartFailures++;
	}
}


static void
begin(const char* part)
{
	sPart = part;
	sPartFailures = 0;
	fflush(stdout);
}


static void
end(void)
{
	printf(sPartFailures == 0 ? "%s\n" : "FAIL %s\n", sPart);
	fflush(stdout);
	sFailures += sPartFailures;
}


static void
end_unchecked(const char* why)
{
	printf("%s unchecked (%s)\n", sPart, why);
	fflush(stdout);
}


static void
sleep_ms(int ms)
{
	struct timespec time = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&time, NULL);
}


//! waitpid() with __WALL, retried on EINTR
static pid_t
wait_for(pid_t pid, int* status, int flags)
{
	pid_t result;
	do {
		result = waitpid(pid, status, flags | LX_WALL);
	} while (result < 0 && errno == EINTR);
	return result;
}


//! The status of the next stop of \a pid (0 if it ended instead)
static int
next_stop(pid_t pid)
{
	int status = 0;
	if (wait_for(pid, &status, 0) != pid)
		return -1;
	return WIFSTOPPED(status) ? status : 0;
}


//! A child traced with TRACEME, stopped with SIGSTOP, then running
//! \a body. Returns its pid with the stop reported.
static pid_t
traced_child(void (*body)(void))
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		if (syscall(SYS_ptrace, PT_TRACEME, 0, 0, 0) != 0)
			_exit(120);
		raise(SIGSTOP);
		body();
		_exit(0);
	}
	int status = next_stop(pid);
	if (!WIFSTOPPED(status) || WSTOPSIG(status) != SIGSTOP) {
		printf("FAIL %s: the traced child did not stop (%#x)\n", sPart,
			status);
		sPartFailures++;
	}
	return pid;
}


//! Resumes \a pid and returns its exit code (-signal if killed)
static int
finish(pid_t pid)
{
	ptl(PT_CONT, pid, 0, 0);
	int status;
	for (;;) {
		if (wait_for(pid, &status, 0) != pid)
			return -1000;
		if (WIFEXITED(status))
			return WEXITSTATUS(status);
		if (WIFSIGNALED(status))
			return -WTERMSIG(status);
		ptl(PT_CONT, pid, 0, WSTOPSIG(status) == SIGTRAP
			|| WSTOPSIG(status) == SIGSTOP ? 0 : WSTOPSIG(status));
	}
}


//! A child that waits in pause(); \a setup runs first in it
static pid_t
pausing_child(void (*setup)(void), int* readyFD)
{
	int fds[2];
	if (pipe(fds) != 0)
		return -1;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		close(fds[0]);
		if (setup != NULL)
			setup();
		char byte = 1;
		write(fds[1], &byte, 1);
		for (;;)
			pause();
	}
	close(fds[1]);
	char byte;
	read(fds[0], &byte, 1);
	if (readyFD != NULL)
		*readyFD = fds[0];
	else
		close(fds[0]);
	return pid;
}


static void
kill_and_reap(pid_t pid)
{
	kill(pid, SIGKILL);
	int status;
	wait_for(pid, &status, 0);
}


// #pragma mark - traceme


static void
body_traceme(void)
{
	raise(SIGUSR1);		// default action ends the process, unless the
						// tracer suppresses it
	if (syscall(SYS_ptrace, PT_TRACEME, 0, 0, 0) != -1 || errno != EPERM)
		_exit(2);
	_exit(7);
}


static void
part_traceme(void)
{
	begin("traceme");
	pid_t pid = traced_child(body_traceme);
	expect(ptl(PT_CONT, pid, 0, 0), 0, "CONT from SIGSTOP");
	int status = next_stop(pid);
	expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGUSR1,
		"stop for raise(SIGUSR1)");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	expect(pt(PT_GETSIGINFO, pid, NULL, &info), 0, "GETSIGINFO");
	expect(info.si_signo, SIGUSR1, "si_signo");
	expect(info.si_code, SI_TKILL, "si_code (raise() is tgkill())");
	expect(finish(pid), 7, "exit code after the suppressed SIGUSR1");
	end();
}


// #pragma mark - peekpoke


__attribute__((noinline, aligned(16))) static int
answer(void)
{
	asm volatile("");
	return 1;
}

static int (*volatile sAnswer)(void) = answer;


static void
body_peekpoke(void)
{
	if (sTarget != 0x55)
		_exit(1);
	if (sAnswer() != 42)
		_exit(2);
	_exit(0);
}


static void
part_peekpoke(void)
{
	begin("peekpoke");
	pid_t pid = traced_child(body_peekpoke);
	long word = 0;
	expect(pt(PT_PEEKDATA, pid, (void*)&sTarget, &word), 0, "PEEKDATA");
	expect(word, 0x1122334455667788L, "the global's value");
	expect(ptl(PT_POKEDATA, pid, (long)&sTarget, 0x55), 0, "POKEDATA");
	expect(pt(PT_PEEKDATA, pid, (void*)&sTarget, &word), 0, "PEEKDATA again");
	expect(word, 0x55, "the new value");

	long code = 0;
	memcpy(&code, (void*)answer, sizeof(code));
	expect(pt(PT_PEEKTEXT, pid, (void*)answer, &word), 0, "PEEKTEXT");
	expect(word, code, "the code's bytes");
	// mov $42, %eax; ret
	unsigned char patch[8];
	memcpy(patch, &code, sizeof(patch));
	const unsigned char replacement[6] = { 0xb8, 0x2a, 0, 0, 0, 0xc3 };
	memcpy(patch, replacement, sizeof(replacement));
	long patched;
	memcpy(&patched, patch, sizeof(patched));
	expect(ptl(PT_POKETEXT, pid, (long)answer, patched), 0,
		"POKETEXT into read-only text");
	expect(pt(PT_PEEKTEXT, pid, (void*)answer, &word), 0, "PEEKTEXT again");
	expect(word, patched, "the patched bytes");
	expect(sAnswer(), 1, "the tracer's own copy");

	expect(pt(PT_PEEKDATA, pid, (void*)16, &word), -EIO,
		"PEEKDATA of an unmapped address");
	expect(ptl(PT_POKEDATA, pid, 16, 1), -EIO,
		"POKEDATA of an unmapped address");
	expect(pt(PT_PEEKDATA, getpid(), (void*)&sTarget, &word), -ESRCH,
		"PEEKDATA of an untraced pid");
	expect(finish(pid), 0, "the child saw both changes");
	end();
}


// #pragma mark - regs


static void
body_regs(void)
{
	asm volatile("mov $1, %%rbx\n\t"
		"int3\n\t"
		"nop\n\t"
		"mov %%rbx, %0"
		: "=m"(sRegsResult) : : "rbx", "memory");
	_exit(sRegsResult == 99 ? 0 : 1);
}


static void
part_regs(void)
{
	begin("regs");
	pid_t pid = traced_child(body_regs);
	ptl(PT_CONT, pid, 0, 0);
	int status = next_stop(pid);
	expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGTRAP, "int3 stop");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	expect(pt(PT_GETSIGINFO, pid, NULL, &info), 0, "GETSIGINFO");
	expect(info.si_code, LX_SI_KERNEL, "int3's si_code");

	struct user_regs_struct regs;
	memset(&regs, 0, sizeof(regs));
	expect(pt(PT_GETREGS, pid, NULL, &regs), 0, "GETREGS");
	expect(regs.rbx, 1, "rbx");
	expect(regs.cs, 0x33, "cs (64-bit user code)");
	long word = 0;
	expect(pt(PT_PEEKTEXT, pid, (void*)(regs.rip - 1), &word), 0,
		"PEEKTEXT at rip - 1");
	expect(word & 0xff, 0xcc, "rip is after the int3");

	long value = 0;
	expect(pt(PT_PEEKUSER, pid,
		(void*)offsetof(struct user_regs_struct, rbx), &value), 0,
		"PEEKUSER rbx");
	expect(value, 1, "PEEKUSER's rbx");
	expect(ptl(PT_POKEUSER, pid, offsetof(struct user_regs_struct, rbx), 50),
		0, "POKEUSER rbx");
	expect(pt(PT_GETREGS, pid, NULL, &regs), 0, "GETREGS again");
	expect(regs.rbx, 50, "rbx after POKEUSER");
	regs.rbx = 99;
	expect(pt(PT_SETREGS, pid, NULL, &regs), 0, "SETREGS");

	struct user_regs_struct regset;
	struct iovec vector = { &regset, sizeof(regset) };
	expect(pt(PT_GETREGSET, pid, (void*)NT_PRSTATUS, &vector), 0,
		"GETREGSET NT_PRSTATUS");
	expect(vector.iov_len, sizeof(regset), "its length");
	expect(regset.rbx, 99, "its rbx");
	expect(regset.rip, regs.rip, "its rip");
	vector.iov_len = 8;
	expect(pt(PT_GETREGSET, pid, (void*)NT_PRSTATUS, &vector), 0,
		"short GETREGSET");
	expect(vector.iov_len, 8, "the short length");

	unsigned long fsBase = 0, myBase = 0;
	syscall(SYS_arch_prctl, ARCH_GET_FS_, &myBase);
	expect(pt(PT_ARCH_PRCTL, pid, &fsBase, (void*)ARCH_GET_FS_), 0,
		"PTRACE_ARCH_PRCTL ARCH_GET_FS");
	expect(fsBase, myBase, "the FS base (as fork() left it)");

	size_t debugreg = offsetof(struct user, u_debugreg);
	expect(pt(PT_PEEKUSER, pid, (void*)(debugreg + 7 * 8), &value), 0,
		"PEEKUSER DR7");
	expect(value, 0, "DR7");
	expect(ptl(PT_POKEUSER, pid, debugreg, (long)&sTarget), 0,
		"POKEUSER DR0");
	expect(pt(PT_PEEKUSER, pid, (void*)debugreg, &value), 0, "PEEKUSER DR0");
	expect(value, (long)&sTarget, "DR0");
	expect(pt(PT_PEEKUSER, pid, (void*)3, &value), -EIO,
		"PEEKUSER of a misaligned offset");
	expect(pt(PT_PEEKUSER, pid, (void*)4096, &value), -EIO,
		"PEEKUSER past struct user");

	// review fix round: what the kernel must refuse
	struct user_regs_struct saved;
	pt(PT_GETREGS, pid, NULL, &saved);
	struct user_regs_struct bad = saved;
	bad.rip = 0xffff800000001000UL;
	expect(pt(PT_SETREGS, pid, NULL, &bad), sRenguin ? -EIO : 0,
		"SETREGS with a kernel rip (Linux takes it and faults later)");
	pt(PT_SETREGS, pid, NULL, &saved);
	bad = saved;
	bad.fs_base = 0xffff800000001000UL;
	expect(pt(PT_SETREGS, pid, NULL, &bad), -EIO,
		"SETREGS with a kernel FS base");
	pt(PT_SETREGS, pid, NULL, &saved);
	expect(ptl(PT_POKEUSER, pid, debugreg, (long)0xffff800000001000UL),
		sRenguin ? -EIO : -EINVAL, "POKEUSER DR0 with a kernel address");
	expect(ptl(PT_POKEUSER, pid, debugreg + 7 * 8, 1), sRenguin ? -EIO : 0,
		"POKEUSER DR7 enabling DR0 (not offered on Renga)");
	ptl(PT_POKEUSER, pid, debugreg + 7 * 8, 0);
	ptl(PT_POKEUSER, pid, debugreg, 0);
	struct user_fpregs_struct fpregs;
	pt(PT_GETFPREGS, pid, NULL, &fpregs);
	unsigned int mxcsr = fpregs.mxcsr;
	fpregs.mxcsr = 0xffffffff;
	expect(pt(PT_SETFPREGS, pid, NULL, &fpregs), -EINVAL,
		"SETFPREGS with MXCSR's reserved bits");
	fpregs.mxcsr = mxcsr;
	expect(pt(PT_SETFPREGS, pid, NULL, &fpregs), 0, "SETFPREGS again");
	expect(finish(pid), 0, "the child's rbx");
	end();
}


// #pragma mark - fpregs


static void
body_fpregs(void)
{
	asm volatile("movq %1, %%xmm0\n\t"
		"int3\n\t"
		"movq %%xmm1, %0"
		: "=m"(sXmmResult) : "r"(0x4142434445464748UL) : "xmm0", "xmm1");
	_exit(sXmmResult == 0x0102030405060708UL ? 0 : 1);
}


static void
part_fpregs(void)
{
	begin("fpregs");
	pid_t pid = traced_child(body_fpregs);
	ptl(PT_CONT, pid, 0, 0);
	int status = next_stop(pid);
	expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGTRAP, "int3 stop");

	struct user_fpregs_struct fpregs;
	memset(&fpregs, 0, sizeof(fpregs));
	expect(pt(PT_GETFPREGS, pid, NULL, &fpregs), 0, "GETFPREGS");
	uint64_t xmm0;
	memcpy(&xmm0, (char*)fpregs.xmm_space, sizeof(xmm0));
	expect((long)xmm0, 0x4142434445464748L, "xmm0");

	struct user_fpregs_struct regset;
	struct iovec vector = { &regset, sizeof(regset) };
	expect(pt(PT_GETREGSET, pid, (void*)NT_PRFPREG, &vector), 0,
		"GETREGSET NT_PRFPREG");
	expect(vector.iov_len, sizeof(regset), "its length");
	expect(memcmp(regset.xmm_space, fpregs.xmm_space, 16), 0, "its xmm0");

	static unsigned char xstate[16384] __attribute__((aligned(64)));
	vector.iov_base = xstate;
	vector.iov_len = sizeof(xstate);
	expect(pt(PT_GETREGSET, pid, (void*)NT_X86_XSTATE, &vector), 0,
		"GETREGSET NT_X86_XSTATE");
	expect(vector.iov_len >= 576, 1, "its length (legacy and header)");
	uint64_t xcr0;
	memcpy(&xcr0, xstate + 464, sizeof(xcr0));
	expect(xcr0 & 3, 3, "x87 and SSE in its mask");
	expect(memcmp(xstate + 160, fpregs.xmm_space, 16), 0, "its xmm0");

	uint64_t xmm1 = 0x0102030405060708UL;
	memcpy((char*)fpregs.xmm_space + 16, &xmm1, sizeof(xmm1));
	expect(pt(PT_SETFPREGS, pid, NULL, &fpregs), 0, "SETFPREGS");
	expect(finish(pid), 0, "the child's xmm1");
	end();
}


// #pragma mark - singlestep


static void
body_singlestep(void)
{
	asm volatile("int3\n\tnop\n\tnop\n\tnop");
	_exit(0);
}


static void
part_singlestep(void)
{
	begin("singlestep");
	pid_t pid = traced_child(body_singlestep);
	ptl(PT_CONT, pid, 0, 0);
	next_stop(pid);
	struct user_regs_struct regs;
	pt(PT_GETREGS, pid, NULL, &regs);
	unsigned long start = regs.rip;
	for (int step = 1; step <= 2; step++) {
		expect(ptl(PT_SINGLESTEP, pid, 0, 0), 0, "SINGLESTEP");
		int status = next_stop(pid);
		expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGTRAP,
			"a step's stop");
		siginfo_t info;
		memset(&info, 0, sizeof(info));
		pt(PT_GETSIGINFO, pid, NULL, &info);
		expect(info.si_code, LX_TRAP_TRACE, "a step's si_code");
		pt(PT_GETREGS, pid, NULL, &regs);
		expect(regs.rip - start, step, "rip after the step");
		expect(regs.eflags & 0x100, 0, "TF hidden");
	}
	expect(finish(pid), 0, "the child ran on");
	end();
}


// #pragma mark - syscall


static void
body_syscall(void)
{
	long result = syscall(SYS_getpid);
	_exit(result == 4242 ? 0 : 1);
}


static void
part_syscall(void)
{
	begin("syscall");
	pid_t pid = traced_child(body_syscall);
	expect(ptl(PT_SETOPTIONS, pid, 0, O_SYSGOOD), 0,
		"SETOPTIONS TRACESYSGOOD");
	expect(ptl(PT_SYSCALL, pid, 0, 0), 0, "SYSCALL");
	int skipped = 0, entries = 0, exits = 0;
	for (int i = 0; i < 64; i++) {
		int status = next_stop(pid);
		if (!WIFSTOPPED(status))
			break;
		if (WSTOPSIG(status) != (SIGTRAP | 0x80)) {
			ptl(PT_SYSCALL, pid, 0, WSTOPSIG(status));
			continue;
		}
		unsigned char info[88];
		memset(info, 0, sizeof(info));
		long size = pt(PT_GET_SYSCALL_INFO, pid, (void*)sizeof(info), info);
		struct user_regs_struct regs;
		pt(PT_GETREGS, pid, NULL, &regs);
		if (info[0] == 1) {
			entries++;
			uint64_t nr;
			memcpy(&nr, info + 24, sizeof(nr));
			expect(nr, regs.orig_rax, "GET_SYSCALL_INFO's number");
			expect(size, 80, "GET_SYSCALL_INFO's entry size");
			expect((long)regs.rax, -ENOSYS, "rax at the entry");
			if (regs.orig_rax == SYS_getpid) {
				regs.orig_rax = -1;
				pt(PT_SETREGS, pid, NULL, &regs);
				skipped = 1;
			}
		} else if (info[0] == 2) {
			exits++;
			if (skipped == 1) {
				regs.rax = 4242;
				pt(PT_SETREGS, pid, NULL, &regs);
				skipped = 2;
				break;
			}
		}
		ptl(PT_SYSCALL, pid, 0, 0);
	}
	expect(skipped, 2, "getpid() skipped and answered");
	expect(entries > 0 && exits > 0, 1, "enter and exit stops");
	expect(finish(pid), 0, "the child's getpid()");
	end();
}


// #pragma mark - events


static void*
thread_body(void* cookie)
{
	return NULL;
}


static void
body_events(void)
{
	fflush(stdout);
	pid_t child = fork();
	if (child == 0)
		_exit(3);
	int status;
	waitpid(child, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 3)
		_exit(10);
	pthread_t thread;
	if (pthread_create(&thread, NULL, thread_body, NULL) != 0)
		_exit(11);
	pthread_join(thread, NULL);
	execl("/proc/self/exe", "libc-ptrace", "exec-helper", (char*)NULL);
	_exit(12);
}


struct new_task {
	pid_t	pid;
	int		stopped;
	int		ended;
	int		code;
};


static struct new_task*
task_entry(struct new_task* tasks, int* count, pid_t pid)
{
	for (int i = 0; i < *count; i++) {
		if (tasks[i].pid == pid)
			return &tasks[i];
	}
	if (*count >= 8)
		return &tasks[7];
	struct new_task* task = &tasks[(*count)++];
	memset(task, 0, sizeof(*task));
	task->pid = pid;
	return task;
}


static void
part_events(void)
{
	begin("events");
	pid_t pid = traced_child(body_events);
	expect(ptl(PT_SETOPTIONS, pid, 0,
		O_FORK | O_CLONE | O_EXEC | O_EXIT), 0, "SETOPTIONS");
	ptl(PT_CONT, pid, 0, 0);
	struct new_task tasks[8];
	int taskCount = 0;
	pid_t grandchild = -1, thread = -1;
	int seenExec = 0, seenExit = 0, code = -1;
	for (int i = 0; i < 64; i++) {
		int status;
		pid_t who = wait_for(-1, &status, 0);
		if (who < 0)
			break;
		if (who == pid && WIFEXITED(status)) {
			code = WEXITSTATUS(status);
			break;
		}
		if (who == pid && WIFSIGNALED(status))
			break;
		if (who != pid) {
			struct new_task* task = task_entry(tasks, &taskCount, who);
			if (WIFSTOPPED(status)) {
				int signal = WSTOPSIG(status);
				if (signal == SIGSTOP && !task->stopped) {
					// its first stop
					task->stopped = 1;
					signal = 0;
				}
				ptl(PT_CONT, who, 0, signal == SIGTRAP ? 0 : signal);
			} else {
				task->ended = 1;
				task->code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
			}
			continue;
		}
		int event = status >> 16;
		if (event != 0) {
			unsigned long message = 0;
			pt(PT_GETEVENTMSG, pid, NULL, &message);
			if (event == EV_FORK)
				grandchild = message;
			else if (event == EV_CLONE)
				thread = message;
			else if (event == EV_EXEC)
				seenExec = message == (unsigned long)pid;
			else if (event == EV_EXIT)
				seenExit = message == (5 << 8);
			ptl(PT_CONT, pid, 0, 0);
			continue;
		}
		// another signal (SIGCHLD of the grandchild's end): passed on
		ptl(PT_CONT, pid, 0, WSTOPSIG(status) == SIGTRAP ? 0
			: WSTOPSIG(status));
	}
	expect(grandchild > 0, 1, "PTRACE_EVENT_FORK with the child's pid");
	struct new_task* task = task_entry(tasks, &taskCount, grandchild);
	expect(task->stopped, 1, "the new child's SIGSTOP");
	expect(task->ended && task->code == 3, 1,
		"the new child's end, to the tracer");
	expect(thread > 0, 1, "PTRACE_EVENT_CLONE with the thread's ID");
	task = task_entry(tasks, &taskCount, thread);
	expect(task->stopped, 1, "the new thread's SIGSTOP");
	expect(task->ended, 1, "the new thread's end");
	expect(seenExec, 1, "PTRACE_EVENT_EXEC with the former pid");
	expect(seenExit, 1, "PTRACE_EVENT_EXIT with the status");
	expect(code, 5, "the exec'd program's exit code");
	end();
}


// #pragma mark - vfork


static void
body_vfork(void)
{
	pid_t child = vfork();
	if (child == 0)
		_exit(4);
	int status;
	waitpid(child, &status, 0);
	_exit(WIFEXITED(status) && WEXITSTATUS(status) == 4 ? 0 : 1);
}


static void
part_vfork(void)
{
	begin("vfork");
	pid_t pid = traced_child(body_vfork);
	ptl(PT_SETOPTIONS, pid, 0, O_VFORK | O_VFORKDONE);
	ptl(PT_CONT, pid, 0, 0);
	int seenVfork = 0, seenDone = 0, code = -1;
	pid_t grandchild = 0;
	for (int i = 0; i < 32; i++) {
		int status;
		pid_t who = wait_for(-1, &status, 0);
		if (who < 0)
			break;
		if (who == pid && WIFEXITED(status)) {
			code = WEXITSTATUS(status);
			break;
		}
		if (!WIFSTOPPED(status))
			continue;
		int event = status >> 16;
		if (who == pid && event == EV_VFORK) {
			unsigned long message = 0;
			pt(PT_GETEVENTMSG, pid, NULL, &message);
			seenVfork = 1;
			grandchild = message;
		} else if (who == pid && event == EV_VFORK_DONE) {
			unsigned long message = 0;
			pt(PT_GETEVENTMSG, pid, NULL, &message);
			seenDone = seenVfork && (pid_t)message == grandchild;
		}
		int signal = WSTOPSIG(status);
		ptl(PT_CONT, who, 0, signal == SIGTRAP || signal == SIGSTOP ? 0
			: signal);
	}
	expect(seenVfork, 1, "PTRACE_EVENT_VFORK");
	expect(seenDone, 1, "PTRACE_EVENT_VFORK_DONE");
	expect(code, 0, "the child's exit code");
	end();
}


// #pragma mark - seize


static void
part_seize(void)
{
	begin("seize");
	pid_t pid = pausing_child(NULL, NULL);
	expect(ptl(PT_SEIZE, pid, 1, 0), -EIO, "SEIZE with addr");
	expect(ptl(PT_SEIZE, pid, 0, 0), 0, "SEIZE");
	int status = 0;
	expect(wait_for(pid, &status, WNOHANG), 0, "no stop after SEIZE");
	expect(ptl(PT_INTERRUPT, pid, 0, 0), 0, "INTERRUPT");
	status = next_stop(pid);
	expect(status >> 16, EV_STOP, "INTERRUPT's PTRACE_EVENT_STOP");
	expect(WSTOPSIG(status), SIGTRAP, "INTERRUPT's signal");
	ptl(PT_CONT, pid, 0, 0);

	kill(pid, SIGSTOP);
	status = next_stop(pid);
	expect(WSTOPSIG(status), SIGSTOP, "SIGSTOP's signal-delivery-stop");
	expect(status >> 16, 0, "(no event)");
	expect(ptl(PT_LISTEN, pid, 0, 0), -EIO,
		"LISTEN in a signal-delivery-stop");
	ptl(PT_CONT, pid, 0, SIGSTOP);
	status = next_stop(pid);
	expect(status >> 16, EV_STOP, "the group-stop's PTRACE_EVENT_STOP");
	expect(WSTOPSIG(status), SIGSTOP, "the group-stop's signal");
	expect(ptl(PT_LISTEN, pid, 0, 0), 0, "LISTEN");
	sleep_ms(100);
	expect(wait_for(pid, &status, WNOHANG), 0, "no report while listening");
	kill(pid, SIGCONT);
	status = next_stop(pid);
	expect(status >> 16, EV_STOP, "SIGCONT ends LISTEN: PTRACE_EVENT_STOP");
	ptl(PT_CONT, pid, 0, 0);
	status = next_stop(pid);
	expect(WSTOPSIG(status), SIGCONT, "SIGCONT's signal-delivery-stop");
	ptl(PT_CONT, pid, 0, 0);
	kill_and_reap(pid);

	pid = traced_child(body_singlestep);
	expect(ptl(PT_INTERRUPT, pid, 0, 0), -EIO, "INTERRUPT of a TRACEME child");
	kill_and_reap(pid);
	end();
}


// #pragma mark - attach


static void
part_attach(void)
{
	begin("attach");
	pid_t pid = pausing_child(NULL, NULL);
	long word = 0;
	expect(pt(PT_PEEKDATA, pid, (void*)&sTarget, &word), -ESRCH,
		"PEEKDATA before ATTACH");
	expect(ptl(PT_ATTACH, pid, 0, 0), 0, "ATTACH");
	int status = next_stop(pid);
	expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGSTOP,
		"ATTACH's SIGSTOP");
	expect(ptl(PT_ATTACH, pid, 0, 0), -EPERM, "ATTACH again");
	expect(ptl(PT_ATTACH, getpid(), 0, 0), -EPERM, "ATTACH to the caller");
	expect(ptl(PT_CONT, pid, 0, 1000), -EIO, "CONT with a bad signal");
	expect(pt(PT_PEEKDATA, pid, (void*)&sTarget, &word), 0, "PEEKDATA");
	expect(ptl(PT_DETACH, pid, 0, 0), 0, "DETACH");
	expect(pt(PT_PEEKDATA, pid, (void*)&sTarget, &word), -ESRCH,
		"PEEKDATA after DETACH");
	sleep_ms(50);
	expect(wait_for(pid, &status, WNOHANG), 0, "running after DETACH");

	// a tracee that runs is not in a ptrace-stop
	expect(ptl(PT_SEIZE, pid, 0, 0), 0, "SEIZE after DETACH");
	expect(pt(PT_PEEKDATA, pid, (void*)&sTarget, &word), -ESRCH,
		"PEEKDATA of a running tracee");
	kill_and_reap(pid);
	end();
}


// #pragma mark - kill


static void
part_kill(void)
{
	begin("kill");
	pid_t pid = pausing_child(NULL, NULL);
	ptl(PT_ATTACH, pid, 0, 0);
	next_stop(pid);
	expect(ptl(PT_KILL, pid, 0, 0), 0, "PTRACE_KILL");
	int status = 0;
	for (int i = 0; i < 4; i++) {
		if (wait_for(pid, &status, 0) != pid || !WIFSTOPPED(status))
			break;
		ptl(PT_CONT, pid, 0, 0);
	}
	expect(WIFSIGNALED(status) ? WTERMSIG(status) : -1, SIGKILL,
		"ended by SIGKILL");
	end();
}


// #pragma mark - siginfo


static volatile sig_atomic_t sGotUSR1, sGotUSR2;


static void
on_usr(int signal)
{
	if (signal == SIGUSR1)
		sGotUSR1 = 1;
	else
		sGotUSR2 = 1;
}


static void
body_siginfo(void)
{
	signal(SIGUSR1, on_usr);
	signal(SIGUSR2, on_usr);
	kill(getpid(), SIGUSR1);
	_exit(sGotUSR2 && !sGotUSR1 ? 0 : 1);
}


static void
part_siginfo(void)
{
	begin("siginfo");
	pid_t pid = traced_child(body_siginfo);
	ptl(PT_CONT, pid, 0, 0);
	int status = next_stop(pid);
	expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGUSR1,
		"SIGUSR1's stop");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	expect(pt(PT_GETSIGINFO, pid, NULL, &info), 0, "GETSIGINFO");
	expect(info.si_signo, SIGUSR1, "si_signo");
	expect(info.si_code, SI_USER, "si_code");
	expect(info.si_pid, pid, "si_pid");
	info.si_errno = 7;
	expect(pt(PT_SETSIGINFO, pid, NULL, &info), 0, "SETSIGINFO");
	memset(&info, 0, sizeof(info));
	pt(PT_GETSIGINFO, pid, NULL, &info);
	expect(info.si_errno, 7, "si_errno read back");
	expect(ptl(PT_CONT, pid, 0, SIGUSR2), 0, "CONT with SIGUSR2");
	expect(finish(pid), 0, "SIGUSR2 delivered instead");
	end();
}


// #pragma mark - exitkill and nonparent


//! fork() whose child runs \a body with the pipes it is given
static pid_t
spawn(void (*body)(int, int), int in, int out)
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		body(in, out);
		_exit(0);
	}
	return pid;
}


static void
tracee_named(int in, int out)
{
	// waits for the tracer's pid, names it with PR_SET_PTRACER (-1: any)
	pid_t tracer = 0;
	read(in, &tracer, sizeof(tracer));
	long result = call(prctl(LX_SET_PTRACER, (unsigned long)tracer, 0, 0, 0));
	write(out, &result, sizeof(result));
	char byte;
	read(in, &byte, 1);
	_exit(9);
}


static pid_t sTraceeForTracer;


static void
tracer_exitkill(int in, int out)
{
	char go;
	if (in >= 0)
		read(in, &go, 1);
	long result = ptl(PT_SEIZE, sTraceeForTracer, 0, O_EXITKILL);
	write(out, &result, sizeof(result));
	_exit(0);
}


static void
tracer_nonparent(int in, int out)
{
	char go;
	read(in, &go, 1);
	long result = ptl(PT_SEIZE, sTraceeForTracer, 0, 0);
	write(out, &result, sizeof(result));
	int status = 0;
	pid_t who = wait_for(sTraceeForTracer, &status, 0);
	long code = who == sTraceeForTracer && WIFEXITED(status)
		? WEXITSTATUS(status) : -1;
	write(out, &code, sizeof(code));
	_exit(0);
}


static void
part_exitkill(int nonParent)
{
	begin(nonParent ? "nonparent" : "exitkill");
	int toTracee[2], fromTracee[2], toTracer[2], fromTracer[2];
	pipe(toTracee);
	pipe(fromTracee);
	pipe(toTracer);
	pipe(fromTracer);
	pid_t tracee = spawn(tracee_named, toTracee[0], fromTracee[1]);
	sTraceeForTracer = tracee;
	pid_t tracer = spawn(nonParent ? tracer_nonparent : tracer_exitkill,
		toTracer[0], fromTracer[1]);
	// exitkill names the tracer; nonparent lets any (PR_SET_PTRACER_ANY)
	pid_t named = nonParent ? -1 : tracer;
	write(toTracee[1], &named, sizeof(named));
	long result = -1;
	read(fromTracee[0], &result, sizeof(result));
	expect(result, 0, "PR_SET_PTRACER");
	char go = 1;
	write(toTracer[1], &go, 1);
	long seized = -1;
	read(fromTracer[0], &seized, sizeof(seized));
	expect(seized, 0, "SEIZE by a sibling named by PR_SET_PTRACER");
	int status = 0;
	if (nonParent) {
		char byte = 1;
		write(toTracee[1], &byte, 1);
		long code = -1;
		read(fromTracer[0], &code, sizeof(code));
		expect(code, 9, "the tracer saw the end");
		expect(wait_for(tracee, &status, 0), tracee, "the parent's wait");
		expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 9,
			"the parent reaps it");
		wait_for(tracer, &status, 0);
	} else {
		wait_for(tracer, &status, 0);
		expect(wait_for(tracee, &status, 0), tracee, "the parent's wait");
		expect(WIFSIGNALED(status) ? WTERMSIG(status) : -1, SIGKILL,
			"PTRACE_O_EXITKILL's SIGKILL");
	}
	close(toTracee[0]);
	close(toTracee[1]);
	close(fromTracee[0]);
	close(fromTracee[1]);
	close(toTracer[0]);
	close(toTracer[1]);
	close(fromTracer[0]);
	close(fromTracer[1]);
	end();
}


// #pragma mark - process_vm and procmem


static void
set_target(void)
{
	sTarget = 0x7777;
}


static void
part_process_vm(void)
{
	begin("process_vm");
	int readyFD;
	pid_t pid = pausing_child(set_target, &readyFD);
	long value = 0;
	struct iovec local = { &value, sizeof(value) };
	struct iovec remote[2] = { { (void*)&sTarget, sizeof(long) },
		{ (void*)16, sizeof(long) } };
	expect(call(process_vm_readv(pid, &local, 1, remote, 1, 0)), 8,
		"process_vm_readv");
	expect(value, 0x7777, "the child's value");
	long pair[2] = { 0, 0 };
	struct iovec localPair = { pair, sizeof(pair) };
	expect(call(process_vm_readv(pid, &localPair, 1, remote, 2, 0)), 8,
		"a partial transfer");
	expect(call(process_vm_readv(pid, &local, 1, remote + 1, 1, 0)),
		-EFAULT, "an unmapped remote address");
	struct iovec badLocal = { (void*)16, sizeof(long) };
	expect(call(process_vm_readv(pid, &badLocal, 1, remote, 1, 0)),
		-EFAULT, "an unmapped local address");
	expect(call(process_vm_readv(pid, &local, 1, remote, 1, 1)), -EINVAL,
		"flags");
	expect(call(process_vm_readv(pid, &local, 1025, remote, 1, 0)), -EINVAL,
		"more than IOV_MAX vectors");
	expect(call(process_vm_readv(pid, &local, 1, remote, 0, 0)), 0,
		"nothing to transfer");
	expect(call(process_vm_readv(0x3ffffff0, &local, 1, remote, 1, 0)),
		-ESRCH, "no such process");
	expect(call(process_vm_readv(getppid(), &local, 1, remote, 1, 0)),
		-EPERM, "a process that is no descendant");
	value = 0x8888;
	expect(call(process_vm_writev(pid, &local, 1, remote, 1, 0)), 8,
		"process_vm_writev");
	value = 0;
	process_vm_readv(pid, &local, 1, remote, 1, 0);
	expect(value, 0x8888, "the value written");
	close(readyFD);
	kill_and_reap(pid);
	end();
}


static void
part_procmem(void)
{
	begin("procmem");
	pid_t pid = pausing_child(set_target, NULL);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/mem", pid);
	int fd = (int)call(open(path, O_RDWR | O_CLOEXEC));
	expect(fd >= 0, 1, "open /proc/<child>/mem");
	long value = 0;
	expect(call(pread(fd, &value, sizeof(value), (off_t)&sTarget)), 8,
		"pread");
	expect(value, 0x7777, "the child's value");
	value = 0x9999;
	expect(call(pwrite(fd, &value, sizeof(value), (off_t)&sTarget)), 8,
		"pwrite");
	value = 0;
	pread(fd, &value, sizeof(value), (off_t)&sTarget);
	expect(value, 0x9999, "the value written");
	expect(call(pread(fd, &value, sizeof(value), 16)), -EIO,
		"pread of an unmapped address");
	// text: a debugger's breakpoint through the file (FOLL_FORCE)
	long code = 0;
	expect(call(pread(fd, &code, sizeof(code), (off_t)answer)), 8,
		"pread of text");
	expect(call(pwrite(fd, &code, sizeof(code), (off_t)answer)), 8,
		"pwrite of read-only text");
	close(fd);
	snprintf(path, sizeof(path), "/proc/%d/mem", getppid());
	expect(call(open(path, O_RDONLY)), -EACCES,
		"/proc/<not a descendant>/mem");
	kill_and_reap(pid);
	end();
}


// #pragma mark - seccomp


static void
body_seccomp(void)
{
	pid_t self = (pid_t)syscall(SYS_getpid);
	struct sock_filter filter[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getpid, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRACE | 0x42),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	struct sock_fprog program = { 4, filter };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0
		|| syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) != 0)
		_exit(20);
	long first = syscall(SYS_getpid);
	long second = syscall(SYS_getpid);
	_exit(first == 777 && second == self ? 0 : 1);
}


static void
part_seccomp(void)
{
	begin("seccomp");
	pid_t pid = traced_child(body_seccomp);
	expect(ptl(PT_SETOPTIONS, pid, 0, O_SECCOMP), 0,
		"SETOPTIONS TRACESECCOMP");
	ptl(PT_CONT, pid, 0, 0);
	for (int round = 0; round < 2; round++) {
		int status = next_stop(pid);
		expect(status >> 8, SIGTRAP | (EV_SECCOMP << 8),
			"PTRACE_EVENT_SECCOMP");
		unsigned long message = 0;
		pt(PT_GETEVENTMSG, pid, NULL, &message);
		expect(message, 0x42, "the filter's data");
		unsigned char info[88];
		memset(info, 0, sizeof(info));
		pt(PT_GET_SYSCALL_INFO, pid, (void*)sizeof(info), info);
		expect(info[0], 3, "GET_SYSCALL_INFO's op (seccomp)");
		uint32_t retData;
		memcpy(&retData, info + 80, sizeof(retData));
		expect(retData, 0x42, "GET_SYSCALL_INFO's ret_data");
		struct user_regs_struct regs;
		pt(PT_GETREGS, pid, NULL, &regs);
		expect(regs.orig_rax, SYS_getpid, "orig_rax");
		if (round == 0) {
			regs.orig_rax = -1;
			regs.rax = 777;
			pt(PT_SETREGS, pid, NULL, &regs);
		}
		ptl(PT_CONT, pid, 0, 0);
	}
	expect(finish(pid), 0, "skipped once, run once");
	end();
}


// #pragma mark - permissions


static void
part_perm(void)
{
	begin("perm");
	expect(ptl(PT_ATTACH, 1, 0, 0), -EPERM, "pid 1 (Renga: the kernel)");
	expect(ptl(PT_ATTACH, getppid(), 0, 0), -EPERM,
		"the parent (Renga: a native program)");
	// a sibling that gave no grant: ptrace_scope 1
	int scope = -1;
	FILE* file = fopen("/proc/sys/kernel/yama/ptrace_scope", "r");
	if (file != NULL) {
		if (fscanf(file, "%d", &scope) != 1)
			scope = -1;
		fclose(file);
	}
	expect(scope, 1, "ptrace_scope");
	int toTracee[2], fromTracee[2], fromTracer[2];
	pipe(toTracee);
	pipe(fromTracee);
	pipe(fromTracer);
	pid_t tracee = pausing_child(NULL, NULL);
	sTraceeForTracer = tracee;
	pid_t tracer = spawn(tracer_exitkill, -1, fromTracer[1]);
	long seized = 0;
	read(fromTracer[0], &seized, sizeof(seized));
	expect(seized, -EPERM, "a sibling without PR_SET_PTRACER");
	int status;
	wait_for(tracer, &status, 0);
	kill_and_reap(tracee);
	close(toTracee[0]);
	close(toTracee[1]);
	close(fromTracee[0]);
	close(fromTracee[1]);
	close(fromTracer[0]);
	close(fromTracer[1]);
	end();
}


static void
not_dumpable(void)
{
	if (prctl(PR_SET_DUMPABLE, 2, 0, 0, 0) != -1 || errno != EINVAL)
		_exit(30);
	prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
	if (prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) != 0)
		_exit(31);
}


static void
part_dumpable(void)
{
	begin("dumpable");
	expect(prctl(PR_GET_DUMPABLE, 0, 0, 0, 0), 1, "PR_GET_DUMPABLE");
	pid_t pid = pausing_child(not_dumpable, NULL);
	expect(ptl(PT_ATTACH, pid, 0, 0), -EPERM, "ATTACH");
	long value;
	struct iovec local = { &value, sizeof(value) };
	struct iovec remote = { (void*)&sTarget, sizeof(value) };
	expect(call(process_vm_readv(pid, &local, 1, &remote, 1, 0)), -EPERM,
		"process_vm_readv");
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/mem", pid);
	expect(call(open(path, O_RDONLY)), -EACCES, "/proc/<pid>/mem");
	kill_and_reap(pid);
	end();
}


//! A child that executed \a path with "pause-helper" (which says so on
//! fd 3, then waits); returned once it has
static pid_t
exec_pause_helper(const char* path)
{
	int fds[2];
	pipe(fds);
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		close(fds[0]);
		dup2(fds[1], 3);
		execl(path, "libc-ptrace", "pause-helper", (char*)NULL);
		_exit(51);
	}
	close(fds[1]);
	char byte = 0;
	ssize_t got = read(fds[0], &byte, 1);
	close(fds[0]);
	if (got != 1) {
		// the program did not start
		int status;
		waitpid(pid, &status, 0);
		return -1;
	}
	return pid;
}


//! A copy of this program at \a path, mode \a mode, owned by \a uid (-1:
//! as made); false if chown() or chmod() is refused
static bool
copy_self(const char* path, uid_t uid, mode_t mode)
{
	int in = open("/proc/self/exe", O_RDONLY);
	unlink(path);
	int out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0700);
	char buffer[65536];
	ssize_t bytes;
	while (in >= 0 && out >= 0 && (bytes = read(in, buffer, sizeof(buffer)))
			> 0) {
		write(out, buffer, bytes);
	}
	close(in);
	close(out);
	if ((uid != (uid_t)-1 && chown(path, uid, uid) != 0)
		|| chmod(path, mode) != 0) {
		unlink(path);
		return false;
	}
	return true;
}


//! As root: a tracer and tracees with their own uids
static int sUidTarget;


static void
become_uid(void)
{
	if (setresgid(sUidTarget, sUidTarget, sUidTarget) != 0
		|| setresuid(sUidTarget, sUidTarget, sUidTarget) != 0)
		_exit(40);
	// (not dumpable now: its IDs changed, commit_creds())
	prctl(LX_SET_PTRACER, (unsigned long)-1, 0, 0, 0);
}


static void
tracer_as_2001(int in, int out)
{
	if (setresgid(2001, 2001, 2001) != 0 || setresuid(2001, 2001, 2001) != 0) {
		long failed = -1000;
		write(out, &failed, sizeof(failed));
		write(out, &failed, sizeof(failed));
		_exit(0);
	}
	pid_t other;
	read(in, &other, sizeof(other));
	long result = ptl(PT_SEIZE, other, 0, 0);
	write(out, &result, sizeof(result));
	// the same uid: a child that executed a program after the change (the
	// tracer itself is not dumpable any more, its child's exec is again)
	pid_t same = exec_pause_helper("/proc/self/exe");
	result = ptl(PT_SEIZE, same, 0, 0);
	write(out, &result, sizeof(result));
	kill_and_reap(same);
	_exit(0);
}


static void
part_uid(void)
{
	begin("uid");
	sUidTarget = 2002;
	pid_t other = pausing_child(become_uid, NULL);
	int toTracer[2], fromTracer[2];
	pipe(toTracer);
	pipe(fromTracer);
	pid_t tracer = spawn(tracer_as_2001, toTracer[0], fromTracer[1]);
	write(toTracer[1], &other, sizeof(other));
	long results[2] = { 1, 1 };
	read(fromTracer[0], &results[0], sizeof(long));
	read(fromTracer[0], &results[1], sizeof(long));
	int status;
	wait_for(tracer, &status, 0);
	kill_and_reap(other);
	if (results[0] == -1000) {
		end_unchecked("setresuid() refused");
		return;
	}
	expect(results[0], -EPERM, "a tracee of another uid");
	expect(results[1], 0, "a tracee of the same uid (its exec'd child)");
	end();
}


static void
part_setuid(void)
{
	begin("setuid");
	const char* path = "/tmp/rg-ptrace-suid";
	int in = open("/proc/self/exe", O_RDONLY);
	unlink(path);
	int out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	char buffer[65536];
	ssize_t bytes;
	while (in >= 0 && out >= 0 && (bytes = read(in, buffer, sizeof(buffer)))
			> 0) {
		write(out, buffer, bytes);
	}
	close(in);
	close(out);
	if (chown(path, 2003, 2003) != 0 || chmod(path, 04755) != 0) {
		unlink(path);
		end_unchecked("chown() refused");
		return;
	}
	int fds[2];
	pipe(fds);
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		close(fds[0]);
		dup2(fds[1], 3);
		execl(path, "libc-ptrace", "suid-helper", (char*)NULL);
		_exit(50);
	}
	close(fds[1]);
	long euid = -1;
	read(fds[0], &euid, sizeof(euid));
	close(fds[0]);
	expect(euid, 2003, "the set-uid program's euid");
	// Renga refuses root too; Linux lets CAP_SYS_PTRACE attach
	expect(ptl(PT_ATTACH, pid, 0, 0), sRenguin ? -EPERM : 0,
		"ATTACH to a set-uid program, as root");
	kill_and_reap(pid);
	unlink(path);
	end();
}


// #pragma mark - review fix round (PR #103)


/*!	memexec: /proc/<pid>/mem opened before an exec reaches nothing of the
	new program (Mempodipper): X opens /proc/self/mem, forks C, then
	executes \a path (this program again, a set-uid copy, or a native
	program on Renga); C's pwrite (or pread, \a native) at an address of
	the new image must not transfer anything.
*/
static void
part_memexec(const char* part, const char* path, bool native)
{
	begin(part);
	int ready[2], go[2], result[2], done[2];
	pipe(ready);
	pipe(go);
	pipe(result);
	pipe(done);
	fflush(stdout);
	pid_t x = fork();
	if (x == 0) {
		int fd = open("/proc/self/mem", O_RDWR);
		fflush(stdout);
		pid_t c = fork();
		if (c == 0) {
			char byte;
			read(go[0], &byte, 1);
			off_t address = (off_t)&sTarget;
			if (native) {
				// the native program's first mapping
				char maps[64];
				snprintf(maps, sizeof(maps), "/proc/%d/maps", getppid());
				FILE* file = fopen(maps, "r");
				char line[256];
				if (file != NULL && fgets(line, sizeof(line), file) != NULL)
					address = (off_t)strtoul(line, NULL, 16);
				if (file != NULL)
					fclose(file);
			}
			long value = 0x5a5a5a5a;
			long moved = native
				? call(pread(fd, &value, sizeof(value), address))
				: call(pwrite(fd, &value, sizeof(value), address));
			write(result[1], &moved, sizeof(moved));
			_exit(0);
		}
		dup2(ready[1], 3);
		dup2(done[0], 4);
		if (native)
			execl(path, path, "3", (char*)NULL);
		else
			execl(path, "libc-ptrace", "mem-victim", (char*)NULL);
		_exit(52);
	}
	close(ready[1]);
	char byte = 1;
	if (native)
		sleep_ms(500);
	else
		read(ready[0], &byte, 1);
	write(go[1], &byte, 1);
	long moved = 1;
	read(result[0], &moved, sizeof(moved));
	expect(moved > 0, 0, native ? "pread of the native program"
		: "pwrite into the new program");
	write(done[1], &byte, 1);
	int status = 0;
	if (native)
		kill(x, SIGKILL);
	wait_for(x, &status, 0);
	if (!native) {
		expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
			"the new program's memory unchanged");
	}
	// the grandchild C is X's: reaped by whoever inherits it
	int fds[] = { ready[0], go[0], go[1], result[0], result[1], done[0],
		done[1] };
	for (size_t i = 0; i < sizeof(fds) / sizeof(fds[0]); i++)
		close(fds[i]);
	end();
}


/*!	forkpoke: a forced write into a tracee's text after it forked does not
	reach the child's copy (copy-on-write of the area first)
*/
static void
body_forkpoke(void)
{
	int fds[2];
	pipe(fds);
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		char byte;
		read(fds[0], &byte, 1);
		_exit(sAnswer());
	}
	asm volatile("int3");
	write(fds[1], "x", 1);
	int status;
	waitpid(child, &status, 0);
	int childAnswer = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	_exit(childAnswer == 1 && sAnswer() == 42 ? 0
		: childAnswer == 42 ? 2 : 3);
}


static void
part_forkpoke(void)
{
	begin("forkpoke");
	pid_t pid = traced_child(body_forkpoke);
	ptl(PT_CONT, pid, 0, 0);
	int status = next_stop(pid);
	expect(WIFSTOPPED(status) ? WSTOPSIG(status) : -1, SIGTRAP, "int3 stop");
	long code = 0;
	pt(PT_PEEKTEXT, pid, (void*)answer, &code);
	unsigned char patch[8];
	memcpy(patch, &code, sizeof(patch));
	const unsigned char replacement[6] = { 0xb8, 0x2a, 0, 0, 0, 0xc3 };
	memcpy(patch, replacement, sizeof(replacement));
	long patched;
	memcpy(&patched, patch, sizeof(patched));
	expect(ptl(PT_POKETEXT, pid, (long)answer, patched), 0, "POKETEXT");
	expect(finish(pid), 0,
		"the tracee runs the patch, its forked child the original (2: the "
		"child saw the patch)");
	end();
}


/*!	traceme_suid (as root): a set-uid program's PTRACE_TRACEME is refused
	to a parent without CAP_SYS_PTRACE (cap_ptrace_traceme())
*/
static void
part_traceme_suid(const char* suidPath)
{
	begin("traceme_suid");
	fflush(stdout);
	pid_t parent = fork();
	if (parent == 0) {
		if (setresgid(2005, 2005, 2005) != 0
			|| setresuid(2005, 2005, 2005) != 0) {
			_exit(60);
		}
		fflush(stdout);
		pid_t child = fork();
		if (child == 0) {
			execl(suidPath, "libc-ptrace", "traceme-helper", (char*)NULL);
			_exit(61);
		}
		int status;
		waitpid(child, &status, 0);
		_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 62);
	}
	int status;
	wait_for(parent, &status, 0);
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"TRACEME of a set-uid program (1: allowed)");
	end();
}


/*!	dumpdrop (as root): a daemon that drops to uid 1000 is not dumpable,
	so another uid 1000 process cannot read its /proc files or memory
*/
static void
drop_to_1000(void)
{
	if (setresgid(1000, 1000, 1000) != 0 || setresuid(1000, 1000, 1000) != 0)
		_exit(70);
	prctl(LX_SET_PTRACER, (unsigned long)-1, 0, 0, 0);
}


static void
part_dumpdrop(void)
{
	begin("dumpdrop");
	pid_t daemon = pausing_child(drop_to_1000, NULL);
	fflush(stdout);
	pid_t reader = fork();
	if (reader == 0) {
		if (setresgid(1000, 1000, 1000) != 0
			|| setresuid(1000, 1000, 1000) != 0) {
			_exit(80);
		}
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/ns/user", daemon);
		int failures = 0;
		if (call(open(path, O_RDONLY)) != -EACCES)
			failures |= 1;
		long value;
		struct iovec local = { &value, sizeof(value) };
		struct iovec remote = { (void*)&sTarget, sizeof(value) };
		if (call(process_vm_readv(daemon, &local, 1, &remote, 1, 0))
				!= -EPERM) {
			failures |= 2;
		}
		if (call(prctl(PR_GET_DUMPABLE, 0, 0, 0, 0)) != 0)
			failures |= 4;
		_exit(failures);
	}
	int status;
	wait_for(reader, &status, 0);
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"failures (1 /proc/<pid>/ns/user, 2 process_vm_readv, 4 its own "
		"PR_GET_DUMPABLE)");
	kill_and_reap(daemon);
	end();
}


/*!	unreadable: a program its user may execute but not read (--x) is not
	dumpable (would_dump()): its parent of the same uid cannot attach. As
	root this runs as uid 2006.
*/
static void
part_unreadable(void)
{
	begin("unreadable");
	fflush(stdout);
	pid_t worker = fork();
	if (worker == 0) {
		if (geteuid() == 0 && (setresgid(2006, 2006, 2006) != 0
				|| setresuid(2006, 2006, 2006) != 0)) {
			_exit(90);
		}
		char path[64];
		snprintf(path, sizeof(path), "/tmp/rg-ptrace-noread-%d", getpid());
		if (!copy_self(path, (uid_t)-1, 0111))
			_exit(91);
		pid_t child = exec_pause_helper(path);
		if (child < 0) {
			unlink(path);
			_exit(3);
		}
		long result = ptl(PT_SEIZE, child, 0, 0);
		kill_and_reap(child);
		unlink(path);
		_exit(result == -EPERM ? 0 : result == 0 ? 1 : 2);
	}
	int status;
	wait_for(worker, &status, 0);
	if (WIFEXITED(status) && WEXITSTATUS(status) == 3) {
		// Haiku loads a program through a read: a --x one does not run
		end_unchecked("a --x program does not run here");
		return;
	}
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"SEIZE of a --x program's process (1: allowed)");
	end();
}


/*!	exitkill_many: PTRACE_O_EXITKILL reaches every tracee, not only 16 */
static void
part_exitkill_many(void)
{
	begin("exitkill_many");
	enum { kTracees = 24 };
	int pids[2], alive[2], counts[2];
	pipe(pids);
	pipe(alive);
	pipe(counts);
	fflush(stdout);
	pid_t tracer = fork();
	if (tracer == 0) {
		close(pids[0]);
		close(alive[0]);
		pid_t children[kTracees];
		for (int i = 0; i < kTracees; i++) {
			fflush(stdout);
			children[i] = fork();
			if (children[i] == 0) {
				pid_t self = getpid();
				write(pids[1], &self, sizeof(self));
				for (;;)
					pause();
			}
		}
		close(alive[1]);
		long seized = 0;
		for (int i = 0; i < kTracees; i++) {
			if (ptl(PT_SEIZE, children[i], 0, O_EXITKILL) == 0)
				seized++;
		}
		write(counts[1], &seized, sizeof(seized));
		_exit(0);
	}
	close(pids[1]);
	close(alive[1]);
	long seized = 0;
	read(counts[0], &seized, sizeof(seized));
	expect(seized, kTracees, "tracees seized");
	int status;
	wait_for(tracer, &status, 0);
	// every tracee holds the write end of "alive": EOF once all are gone
	struct pollfd pfd = { alive[0], POLLIN, 0 };
	int ended = 0;
	for (int i = 0; i < 100 && !ended; i++) {
		char byte;
		if (poll(&pfd, 1, 100) > 0 && read(alive[0], &byte, 1) == 0)
			ended = 1;
	}
	expect(ended, 1, "every tracee killed when the tracer ended");
	pid_t child;
	while (read(pids[0], &child, sizeof(child)) == sizeof(child))
		kill(child, SIGKILL);
	close(pids[0]);
	close(alive[0]);
	close(counts[0]);
	close(counts[1]);
	end();
}


/*!	exitkill_stopped (follow-up of PR #103): a tracer that ends with 40
	EXITKILL tracees in a ptrace-stop ends at once, and every tracee dies
	(the tracer's end handles them in rounds of 32; a stopped one must not
	be queued again each round)
*/
static void
part_exitkill_stopped(void)
{
	begin("exitkill_stopped");
	enum { kTracees = 40 };
	int pids[2], alive[2], counts[2];
	pipe(pids);
	pipe(alive);
	pipe(counts);
	fflush(stdout);
	pid_t tracer = fork();
	if (tracer == 0) {
		close(pids[0]);
		close(alive[0]);
		pid_t children[kTracees];
		for (int i = 0; i < kTracees; i++) {
			fflush(stdout);
			children[i] = fork();
			if (children[i] == 0) {
				pid_t self = getpid();
				write(pids[1], &self, sizeof(self));
				for (;;)
					pause();
			}
		}
		close(alive[1]);
		long stopped = 0;
		for (int i = 0; i < kTracees; i++) {
			if (ptl(PT_SEIZE, children[i], 0, O_EXITKILL) != 0
				|| ptl(PT_INTERRUPT, children[i], 0, 0) != 0) {
				continue;
			}
			int status = next_stop(children[i]);
			if (WIFSTOPPED(status) && (status >> 16) == EV_STOP)
				stopped++;
		}
		write(counts[1], &stopped, sizeof(stopped));
		_exit(0);
	}
	close(pids[1]);
	close(alive[1]);
	long stopped = 0;
	read(counts[0], &stopped, sizeof(stopped));
	expect(stopped, kTracees, "tracees in a ptrace-stop");
	int status = 0;
	pid_t ended = 0;
	for (int i = 0; i < 100 && ended == 0; i++) {
		ended = wait_for(tracer, &status, WNOHANG);
		if (ended == 0)
			sleep_ms(100);
	}
	expect(ended, tracer, "the tracer ended within 10 s");
	struct pollfd pfd = { alive[0], POLLIN, 0 };
	int gone = 0;
	for (int i = 0; i < 100 && !gone; i++) {
		char byte;
		if (poll(&pfd, 1, 100) > 0 && read(alive[0], &byte, 1) == 0)
			gone = 1;
	}
	expect(gone, 1, "every tracee killed");
	pid_t child;
	while (read(pids[0], &child, sizeof(child)) == sizeof(child))
		kill(child, SIGKILL);
	close(pids[0]);
	close(alive[0]);
	close(counts[0]);
	close(counts[1]);
	end();
}


/*!	filters: a tracer under a seccomp filter may not attach to a team with
	fewer filters (Renga's rule, security model 5.1; Linux has none)
*/
static void
part_filters(void)
{
	begin("filters");
	int status;
	// a child forked before the filter, attached to after it
	int fds[2];
	pipe(fds);
	fflush(stdout);
	pid_t tracer = fork();
	if (tracer == 0) {
		pid_t child = pausing_child(NULL, NULL);
		struct sock_filter filter[] = {
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		};
		struct sock_fprog program = { 1, filter };
		long result = -1000;
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0
			&& syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program)
				== 0) {
			result = ptl(PT_SEIZE, child, 0, 0);
		}
		write(fds[1], &result, sizeof(result));
		kill_and_reap(child);
		_exit(0);
	}
	long result = 1;
	read(fds[0], &result, sizeof(result));
	wait_for(tracer, &status, 0);
	close(fds[0]);
	close(fds[1]);
	expect(result, sRenguin ? -EPERM : 0,
		"SEIZE of an unfiltered child by a filtered tracer");
	end();
}


// #pragma mark - pidns


static void
part_pidns(void)
{
	begin("pidns");
	pid_t outside = getpid();
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		if (unshare(CLONE_NEWUSER | CLONE_NEWPID) != 0)
			_exit(60);
		pid_t init = fork();
		if (init == 0) {
			// pid 1 of the new namespace
			int failures = 0;
			if (ptl(PT_ATTACH, outside, 0, 0) != -ESRCH)
				failures |= 1;
			long value;
			struct iovec local = { &value, sizeof(value) };
			struct iovec remote = { (void*)&sTarget, sizeof(value) };
			if (call(process_vm_readv(outside, &local, 1, &remote, 1, 0))
					!= -ESRCH) {
				failures |= 2;
			}
			pid_t inner = pausing_child(NULL, NULL);
			if (inner != 2)
				failures |= 4;
			if (ptl(PT_ATTACH, inner, 0, 0) != 0)
				failures |= 8;
			if (next_stop(inner) == 0)
				failures |= 16;
			kill_and_reap(inner);
			_exit(failures);
		}
		int status;
		waitpid(init, &status, 0);
		_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 100);
	}
	int status;
	wait_for(pid, &status, 0);
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"failures inside (1 ATTACH, 2 process_vm, 4 pid, 8/16 inner)");
	end();
}


// #pragma mark - scratch


//! the kernel-only scratch area of Renguin (PR #101), if any: its start
static unsigned long
scratch_area(pid_t pid)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/maps", pid);
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return 0;
	char line[512];
	unsigned long start = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strstr(line, "renguin scratch") != NULL) {
			start = strtoul(line, NULL, 16);
			break;
		}
	}
	fclose(file);
	return start;
}


static void
use_scratch(void)
{
	// wait4() takes scratch space for its siginfo (exec.cpp)
	int status;
	waitpid(-1, &status, WNOHANG);
}


static void
part_scratch(void)
{
	begin("scratch");
	pid_t pid = pausing_child(use_scratch, NULL);
	unsigned long start = scratch_area(pid);
	if (start != 0) {
		long value;
		struct iovec local = { &value, sizeof(value) };
		struct iovec remote = { (void*)start, sizeof(value) };
		expect(call(process_vm_readv(pid, &local, 1, &remote, 1, 0)),
			-EFAULT, "process_vm_readv of the scratch area");
		expect(call(process_vm_writev(pid, &local, 1, &remote, 1, 0)),
			-EFAULT, "process_vm_writev of the scratch area");
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/mem", pid);
		int fd = open(path, O_RDWR);
		expect(call(pread(fd, &value, sizeof(value), (off_t)start)), -EIO,
			"/proc/<pid>/mem of the scratch area");
		close(fd);
		ptl(PT_ATTACH, pid, 0, 0);
		next_stop(pid);
		expect(pt(PT_PEEKDATA, pid, (void*)start, &value), -EIO,
			"PEEKDATA of the scratch area");
		expect(ptl(PT_POKEDATA, pid, start, 0), -EIO,
			"POKEDATA of the scratch area");
	}
	kill_and_reap(pid);
	end();
}


//! The parts that need root (on Renga: a copy started with RENGUIN_ROOT=1)
static void
root_parts(void)
{
	part_uid();
	part_setuid();
	const char* suid = "/tmp/rg-ptrace-suid2";
	if (copy_self(suid, 2003, 04755)) {
		part_memexec("memexec_suid", suid, false);
		part_traceme_suid(suid);
		unlink(suid);
	} else {
		begin("memexec_suid");
		end_unchecked("chown() refused");
		begin("traceme_suid");
		end_unchecked("chown() refused");
	}
	part_dumpdrop();
	part_unreadable();
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	alarm(240);		// a part that hangs ends the program (SIGALRM)
	if (argc > 1 && strcmp(argv[1], "exec-helper") == 0)
		_exit(5);
	if (argc > 1 && strcmp(argv[1], "mem-victim") == 0) {
		char byte = 1;
		write(3, &byte, 1);
		read(4, &byte, 1);
		_exit(sTarget == 0x1122334455667788L ? 0 : 1);
	}
	if (argc > 1 && strcmp(argv[1], "pause-helper") == 0) {
		char byte = 1;
		write(3, &byte, 1);
		close(3);
		for (;;)
			pause();
	}
	if (argc > 1 && strcmp(argv[1], "traceme-helper") == 0) {
		long result = syscall(SYS_ptrace, PT_TRACEME, 0, 0, 0);
		_exit(result == -1 && errno == EPERM ? 0 : 1);
	}
	if (argc > 1 && strcmp(argv[1], "suid-helper") == 0) {
		long euid = geteuid();
		write(3, &euid, sizeof(euid));
		close(3);
		for (;;)
			pause();
	}
	struct utsname name;
	sRenguin = uname(&name) == 0 && strstr(name.release, "renguin") != NULL;

	if (argc > 1 && strcmp(argv[1], "root-parts") == 0) {
		root_parts();
		return sFailures == 0 ? 0 : 1;
	}

	part_traceme();
	part_peekpoke();
	part_regs();
	part_fpregs();
	part_singlestep();
	part_syscall();
	part_events();
	part_vfork();
	part_seize();
	part_attach();
	part_kill();
	part_siginfo();
	part_exitkill(0);
	part_exitkill(1);
	part_process_vm();
	part_procmem();
	part_seccomp();
	part_perm();
	part_dumpable();
	// review fix round (PR #103)
	part_memexec("memexec", "/proc/self/exe", false);
	if (sRenguin)
		part_memexec("memexec_native", "/boot/system/bin/sleep", true);
	part_forkpoke();
	part_exitkill_many();
	part_exitkill_stopped();
	part_filters();

	// as root: on Renga a Linux program is a normal user unless started
	// with RENGUIN_ROOT=1, so the root parts run in a copy started so
	if (geteuid() == 0)
		root_parts();
	else if (sRenguin) {
		fflush(stdout);
		pid_t pid = fork();
		if (pid == 0) {
			char* const args[] = { "libc-ptrace", "root-parts", NULL };
			char* const env[] = { "RENGUIN_ROOT=1", NULL };
			execve("/proc/self/exe", args, env);
			_exit(70);
		}
		int status;
		wait_for(pid, &status, 0);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			printf("FAIL root parts: %#x\n", status);
			sFailures++;
		}
	} else {
		const char* parts[] = { "uid", "setuid", "memexec_suid",
			"traceme_suid", "dumpdrop" };
		for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
			begin(parts[i]);
			end_unchecked("not root");
		}
		part_unreadable();
	}

	part_pidns();
	part_scratch();
	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}
