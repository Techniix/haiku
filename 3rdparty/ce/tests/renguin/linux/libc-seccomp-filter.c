/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * seccomp filter mode, part R1b (batch 17; docs/design/renguin-security-
 * model.md sections 3.2 to 3.6). Static glibc program. One line per part,
 * then "ok"; each part runs in fork()ed children, so the main program stays
 * unfiltered. The expectations were written from the Linux 6.1 sources
 * (kernel/seccomp.c, net/core/filter.c) and checked by running this program
 * natively on a Linux host: "libc-seccomp-filter --host" expects Linux's
 * answer where Renguin deviates on purpose (USER_NOTIF, NEW_LISTENER).
 * TSYNC itself is tested by libc-seccomp-tsync (R1c).
 *
 *  avail       SECCOMP_GET_ACTION_AVAIL: 0 for every action but USER_NOTIF
 *              (EOPNOTSUPP), EOPNOTSUPP for an action with data or an
 *              unknown one, EINVAL with flags, EFAULT for a bad pointer;
 *              SECCOMP_GET_NOTIF_SIZES: 80, 24, 64
 *  install     the install rule: without no_new_privs and CAP_SYS_ADMIN
 *              (capabilities dropped) EACCES, by seccomp() and by prctl();
 *              the order of Linux's checks (EFAULT for the header, EINVAL
 *              for length 0 or 4097, then EACCES, then a NULL program
 *              EINVAL and bad instructions EFAULT); with no_new_privs it
 *              works, PR_GET_SECCOMP is 2, strict mode is refused (EINVAL);
 *              with CAP_SYS_ADMIN (a root view) it works without the flag
 *  flags       LOG and SPEC_ALLOW accepted; unknown flags and
 *              WAIT_KILLABLE_RECV EINVAL; NEW_LISTENER EINVAL on
 *              Renguin; TSYNC and TSYNC_ESRCH accepted (R1c)
 *  checker     Linux's bpf_check_classic(), check_load_and_stores() and
 *              seccomp_check_filter(), case by case (see kCases)
 *  actions     ALLOW, ERRNO (and its clamping to 4095), LOG, TRACE and
 *              USER_NOTIF (ENOSYS), KILL_THREAD (alone, and in a second
 *              thread: only that thread ends), KILL_PROCESS (also from a
 *              second thread), unknown actions (as KILL_PROCESS)
 *  trap        TRAP: a SIGSYS handler gets si_code SYS_SECCOMP, si_errno
 *              the data, si_call_addr the address after the syscall,
 *              si_syscall, si_arch, rax rolled back to the full number; the
 *              rax it sets is the call's result; blocked or ignored, SIGSYS
 *              ends the process
 *  data        struct seccomp_data: all six arguments (64 bits), arch and
 *              instruction_pointer as a filter reads them
 *  nr_bits     the filter's nr is (int)orig_rax: junk in the upper half is
 *              not seen, the x32 bit is, -1 is 0xffffffff
 *  semantics   the converted program's run-time rules: A and X start at 0,
 *              32-bit unsigned arithmetic, shifts by X & 31, unsigned
 *              jumps, scratch memory, BPF_LEN as 64, RET A, division by
 *              X == 0 returning 0 (KILL_THREAD)
 *  precedence  every filter runs; the lowest action (signed) wins, ties go
 *              to the newest filter's data
 *  limit       the chain limit: the converted lengths plus 4 per filter,
 *              at most 32768, else ENOMEM, at the exact boundary
 *  inherit     a new thread and a fork() child inherit the chain, an
 *              earlier thread does not have it, exec keeps it, a child's
 *              new filter does not reach its parent
 *  proc        /proc/self/status and task/<tid>/status: "Seccomp:\t2",
 *              "Seccomp_filters:\t<count>"
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <ucontext.h>
#include <unistd.h>

#define LX_PR_GET_SECCOMP 21
#define LX_PR_SET_SECCOMP 22
#ifndef PR_SET_NO_NEW_PRIVS
#define PR_SET_NO_NEW_PRIVS 38
#endif
#ifndef SYS_seccomp
#define SYS_seccomp 317
#endif

#define SET_MODE_STRICT 0
#define SET_MODE_FILTER 1
#define GET_ACTION_AVAIL 2
#define GET_NOTIF_SIZES 3

#define FLAG_TSYNC (1u << 0)
#define FLAG_LOG (1u << 1)
#define FLAG_SPEC_ALLOW (1u << 2)
#define FLAG_NEW_LISTENER (1u << 3)
#define FLAG_TSYNC_ESRCH (1u << 4)
#define FLAG_WAIT_KILLABLE_RECV (1u << 5)

#define RET_KILL_PROCESS 0x80000000u
#define RET_KILL_THREAD 0x00000000u
#define RET_TRAP 0x00030000u
#define RET_ERRNO 0x00050000u
#define RET_USER_NOTIF 0x7fc00000u
#define RET_TRACE 0x7ff00000u
#define RET_LOG 0x7ffc0000u
#define RET_ALLOW 0x7fff0000u

// classic BPF codes
#define LD_W_ABS 0x20
#define LD_H_ABS 0x28
#define LD_B_ABS 0x30
#define LD_W_IND 0x40
#define LD_H_IND 0x48
#define LD_W_LEN 0x80
#define LD_IMM 0x00
#define LD_MEM 0x60
#define LDX_IMM 0x01
#define LDX_MEM 0x61
#define LDX_W_LEN 0x81
#define LDX_B_MSH 0xb1
#define ST 0x02
#define STX 0x03
#define ALU_ADD_K 0x04
#define ALU_ADD_X 0x0c
#define ALU_SUB_K 0x14
#define ALU_SUB_X 0x1c
#define ALU_MUL_K 0x24
#define ALU_MUL_X 0x2c
#define ALU_DIV_K 0x34
#define ALU_DIV_X 0x3c
#define ALU_OR_K 0x44
#define ALU_OR_X 0x4c
#define ALU_AND_K 0x54
#define ALU_AND_X 0x5c
#define ALU_LSH_K 0x64
#define ALU_LSH_X 0x6c
#define ALU_RSH_K 0x74
#define ALU_RSH_X 0x7c
#define ALU_NEG 0x84
#define ALU_MOD_K 0x94
#define ALU_MOD_X 0x9c
#define ALU_XOR_K 0xa4
#define ALU_XOR_X 0xac
#define ALU_ARSH_K 0xc4
#define JA 0x05
#define JEQ_K 0x15
#define JEQ_X 0x1d
#define JGT_K 0x25
#define JGT_X 0x2d
#define JGE_K 0x35
#define JGE_X 0x3d
#define JSET_K 0x45
#define JSET_X 0x4d
#define JNE_K 0x55
#define RET_K 0x06
#define RET_A 0x16
#define RET_X 0x0e
#define TAX 0x07
#define TXA 0x87

#define NR_GETPPID 110

struct insn {
	uint16_t code;
	uint8_t jt, jf;
	uint32_t k;
};

struct fprog {
	uint16_t length;
	struct insn* filter;
};

#define S(c, value) { (c), 0, 0, (value) }
#define J(c, value, t, f) { (c), (t), (f), (value) }

static int sHost;


// #pragma mark - helpers


/*!	A system call with six arguments whose return address is the global
	label rg_syscall6_after: the instruction_pointer a filter sees and
	si_call_addr.
*/
__asm__(
	".text\n"
	".globl rg_syscall6\n"
	"rg_syscall6:\n"
	"	mov %rdi, %rax\n"
	"	mov %rsi, %rdi\n"
	"	mov %rdx, %rsi\n"
	"	mov %rcx, %rdx\n"
	"	mov %r8, %r10\n"
	"	mov %r9, %r8\n"
	"	mov 8(%rsp), %r9\n"
	"	syscall\n"
	".globl rg_syscall6_after\n"
	"rg_syscall6_after:\n"
	"	ret\n");
extern long rg_syscall6(uint64_t number, uint64_t a1, uint64_t a2, uint64_t a3,
	uint64_t a4, uint64_t a5, uint64_t a6);
extern char rg_syscall6_after[];


static long
raw(uint64_t number)
{
	return rg_syscall6(number, 0, 0, 0, 0, 0, 0);
}


//! -errno, or the result
static long
call(long result)
{
	return result == -1 ? -errno : result;
}


static long
install_flags(const struct insn* filter, unsigned length, unsigned flags)
{
	struct fprog program = { (uint16_t)length, (struct insn*)filter };
	return call(syscall(SYS_seccomp, SET_MODE_FILTER, flags, &program));
}


static long
install(const struct insn* filter, unsigned length)
{
	return install_flags(filter, length, 0);
}


//! A filter that returns \a result for getppid and allows everything else.
static long
on_getppid(uint32_t result)
{
	struct insn filter[] = {
		S(LD_W_ABS, 0),
		J(JEQ_K, NR_GETPPID, 0, 1),
		S(RET_K, result),
		S(RET_K, RET_ALLOW),
	};
	return install(filter, 4);
}


static long
set_nnp(void)
{
	return call(syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
}


static long
get_seccomp(void)
{
	return call(syscall(SYS_prctl, LX_PR_GET_SECCOMP, 0, 0, 0, 0));
}


//! capset(): drops every capability of the process
static long
drop_capabilities(void)
{
	struct { uint32_t version; int pid; } header = { 0x20080522, 0 };
	uint32_t data[6] = { 0 };
	return call(syscall(SYS_capset, &header, data));
}


static int
has_sys_admin(void)
{
	struct { uint32_t version; int pid; } header = { 0x20080522, 0 };
	uint32_t data[6] = { 0 };
	if (syscall(SYS_capget, &header, data) != 0)
		return 0;
	return (data[0] & (1u << 21)) != 0;	// effective, CAP_SYS_ADMIN
}


//! Whether the status file at \a path has the line \a line ("Key:\tvalue").
static int
status_has(const char* path, const char* line)
{
	char buffer[8192];
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return 0;
	ssize_t length = read(fd, buffer, sizeof(buffer) - 1);
	close(fd);
	if (length <= 0)
		return 0;
	buffer[length] = '\0';
	char wanted[128];
	snprintf(wanted, sizeof(wanted), "\n%s\n", line);
	return strstr(buffer, wanted) != NULL;
}


static int
wait_for(pid_t pid, int seconds)
{
	for (int i = 0; i < seconds * 100; i++) {
		int status;
		pid_t result = waitpid(pid, &status, WNOHANG);
		if (result == pid)
			return status;
		if (result < 0)
			return -2;
		usleep(10000);
	}
	kill(pid, SIGKILL);
	waitpid(pid, NULL, 0);
	return -1;
}


//! Runs \a function in a fork()ed child; returns its wait status.
static int
in_child(int (*function)(void* argument), void* argument)
{
	fflush(stdout);
	fflush(stderr);
	pid_t pid = fork();
	if (pid < 0) {
		printf("FAIL fork\n");
		exit(1);
	}
	if (pid == 0) {
		struct rlimit noCore = { 0, 0 };
		setrlimit(RLIMIT_CORE, &noCore);
		_exit(function(argument));
	}
	return wait_for(pid, 20);
}


/*!	As in libc-seccomp: a part prints its name if all its checks passed and
	"FAIL <part>" otherwise; each failed check's detail goes to standard
	error; "ok" comes only if every part passed. A child counts its own
	failures (cfail()) and exits with their number.
*/
static int sFailures;
static int sPartFailures;
static int sChildFailures;
static const char* sPart;


static void
begin_part(const char* part)
{
	sPart = part;
	sPartFailures = 0;
}


static void
end_part(void)
{
	if (sPartFailures == 0)
		printf("%s\n", sPart);
	else
		printf("FAIL %s\n", sPart);
	sFailures += sPartFailures;
}


//! In a child: one failed check.
static void
cexpect(long result, long want, const char* what)
{
	if (result != want) {
		fprintf(stderr, "FAIL %s: %s gave %ld (%#lx), want %ld (%#lx)\n", sPart,
			what, result, result, want, want);
		sChildFailures++;
	}
}


static void
expect_exit(int status, int code, const char* what)
{
	if (status == -1) {
		fprintf(stderr, "FAIL %s: %s: the child did not end in time\n", sPart,
			what);
		sPartFailures++;
	} else if (!WIFEXITED(status) || WEXITSTATUS(status) != code) {
		fprintf(stderr, "FAIL %s: %s: status %#x, want exit %d\n", sPart, what,
			status, code);
		sPartFailures++;
	}
}


static void
expect_signal(int status, int signal, const char* what)
{
	if (status == -1) {
		fprintf(stderr, "FAIL %s: %s: the child did not end in time\n", sPart,
			what);
		sPartFailures++;
	} else if (!WIFSIGNALED(status) || WTERMSIG(status) != signal) {
		fprintf(stderr, "FAIL %s: %s: status %#x, want signal %d\n", sPart,
			what, status, signal);
		sPartFailures++;
	}
}


// #pragma mark - avail


static int
child_avail(void* unused)
{
	(void)unused;
	static const uint32_t kAvailable[] = { RET_KILL_PROCESS, RET_KILL_THREAD,
		RET_TRAP, RET_ERRNO, RET_TRACE, RET_LOG, RET_ALLOW };
	for (unsigned i = 0; i < sizeof(kAvailable) / sizeof(kAvailable[0]); i++) {
		uint32_t action = kAvailable[i];
		char what[64];
		snprintf(what, sizeof(what), "GET_ACTION_AVAIL %#x", action);
		cexpect(call(syscall(SYS_seccomp, GET_ACTION_AVAIL, 0, &action)), 0,
			what);
	}
	uint32_t action = RET_USER_NOTIF;
	cexpect(call(syscall(SYS_seccomp, GET_ACTION_AVAIL, 0, &action)),
		sHost ? 0 : -EOPNOTSUPP, "GET_ACTION_AVAIL USER_NOTIF");
	action = RET_ERRNO | 1;
	cexpect(call(syscall(SYS_seccomp, GET_ACTION_AVAIL, 0, &action)),
		-EOPNOTSUPP, "GET_ACTION_AVAIL ERRNO|1");
	action = 0x00010000;
	cexpect(call(syscall(SYS_seccomp, GET_ACTION_AVAIL, 0, &action)),
		-EOPNOTSUPP, "GET_ACTION_AVAIL 0x10000");
	action = RET_ALLOW;
	cexpect(call(syscall(SYS_seccomp, GET_ACTION_AVAIL, 1, &action)), -EINVAL,
		"GET_ACTION_AVAIL with flags");
	cexpect(call(syscall(SYS_seccomp, GET_ACTION_AVAIL, 0, (void*)8)), -EFAULT,
		"GET_ACTION_AVAIL bad pointer");

	uint16_t sizes[3] = { 0, 0, 0 };
	cexpect(call(syscall(SYS_seccomp, GET_NOTIF_SIZES, 0, sizes)), 0,
		"GET_NOTIF_SIZES");
	cexpect(sizes[0], 80, "seccomp_notif size");
	cexpect(sizes[1], 24, "seccomp_notif_resp size");
	cexpect(sizes[2], 64, "seccomp_data size");
	cexpect(call(syscall(SYS_seccomp, GET_NOTIF_SIZES, 1, sizes)), -EINVAL,
		"GET_NOTIF_SIZES with flags");
	cexpect(call(syscall(SYS_seccomp, GET_NOTIF_SIZES, 0, (void*)8)), -EFAULT,
		"GET_NOTIF_SIZES bad pointer");
	cexpect(call(syscall(SYS_seccomp, 4, 0, NULL)), -EINVAL, "operation 4");
	cexpect(get_seccomp(), 0, "PR_GET_SECCOMP");
	return sChildFailures;
}


// #pragma mark - install


static struct insn sLong[4097];


static int
child_install(void* unused)
{
	(void)unused;
	struct insn allow[] = { S(RET_K, RET_ALLOW) };
	struct insn bad[] = { S(0xffff, 0) };
	cexpect(drop_capabilities(), 0, "capset (drop all)");
	cexpect(has_sys_admin(), 0, "CAP_SYS_ADMIN after the drop");

	// Linux's order: the header, the length, the install rule, the program
	cexpect(call(syscall(SYS_seccomp, SET_MODE_FILTER, 0, (void*)8)), -EFAULT,
		"bad header pointer");
	cexpect(install(allow, 0), -EINVAL, "length 0 (before EACCES)");
	cexpect(install(sLong, 4097), -EINVAL, "length 4097 (before EACCES)");
	cexpect(install(allow, 1), -EACCES, "seccomp() without no_new_privs");
	struct fprog program = { 1, allow };
	cexpect(call(syscall(SYS_prctl, LX_PR_SET_SECCOMP, 2, &program, 0, 0)),
		-EACCES, "prctl() without no_new_privs");
	cexpect(install(bad, 1), -EACCES, "a bad program without no_new_privs");
	cexpect(install(NULL, 1), -EACCES, "a NULL program without no_new_privs");
	cexpect(get_seccomp(), 0, "PR_GET_SECCOMP after the refusals");

	cexpect(set_nnp(), 0, "PR_SET_NO_NEW_PRIVS");
	cexpect(install(NULL, 1), -EINVAL, "a NULL program");
	cexpect(install((struct insn*)8, 1), -EFAULT, "a bad program pointer");
	cexpect(install(bad, 1), -EINVAL, "a bad program");
	cexpect(get_seccomp(), 0, "PR_GET_SECCOMP after the refusals");
	cexpect(install(allow, 1), 0, "seccomp() with no_new_privs");
	cexpect(get_seccomp(), 2, "PR_GET_SECCOMP");
	cexpect(call(syscall(SYS_prctl, LX_PR_SET_SECCOMP, 2, &program, 0, 0)), 0,
		"prctl() with no_new_privs");
	cexpect(status_has("/proc/self/status", "Seccomp:\t2"), 1,
		"Seccomp: 2 line");
	cexpect(status_has("/proc/self/status", "Seccomp_filters:\t2"), 1,
		"Seccomp_filters: 2 line");
	cexpect(call(syscall(SYS_seccomp, SET_MODE_STRICT, 0, NULL)), -EINVAL,
		"strict mode over filter mode");
	cexpect(call(syscall(SYS_prctl, LX_PR_SET_SECCOMP, 1, 0, 0, 0)), -EINVAL,
		"prctl strict mode over filter mode");
	cexpect(get_seccomp(), 2, "PR_GET_SECCOMP at the end");
	return sChildFailures;
}


//! With CAP_SYS_ADMIN (a root view: RENGUIN_ROOT=1, or root on Linux), the
//! install needs no no_new_privs; without it, the check is skipped (100).
static int
child_install_admin(void* unused)
{
	(void)unused;
	if (!has_sys_admin())
		return 100;
	struct insn allow[] = { S(RET_K, RET_ALLOW) };
	cexpect(install(allow, 1), 0, "seccomp() with CAP_SYS_ADMIN");
	return sChildFailures;
}


// #pragma mark - flags


static int
child_flags(void* unused)
{
	(void)unused;
	struct insn allow[] = { S(RET_K, RET_ALLOW) };
	cexpect(set_nnp(), 0, "PR_SET_NO_NEW_PRIVS");
	cexpect(install_flags(allow, 1, FLAG_LOG), 0, "LOG");
	cexpect(install_flags(allow, 1, FLAG_SPEC_ALLOW), 0, "SPEC_ALLOW");
	cexpect(install_flags(allow, 1, FLAG_LOG | FLAG_SPEC_ALLOW), 0,
		"LOG | SPEC_ALLOW");
	cexpect(install_flags(allow, 1, 1u << 6), -EINVAL, "flag 1 << 6");
	cexpect(install_flags(allow, 1, 1u << 31), -EINVAL, "flag 1 << 31");
	cexpect(install_flags(allow, 1, FLAG_WAIT_KILLABLE_RECV), -EINVAL,
		"WAIT_KILLABLE_RECV without NEW_LISTENER");
	cexpect(install_flags(allow, 1, FLAG_TSYNC | FLAG_NEW_LISTENER), -EINVAL,
		"TSYNC | NEW_LISTENER");
	cexpect(install_flags(allow, 1, FLAG_TSYNC), 0, "TSYNC");
	cexpect(install_flags(allow, 1, FLAG_TSYNC_ESRCH), 0, "TSYNC_ESRCH");
	cexpect(install_flags(allow, 1, FLAG_TSYNC | FLAG_TSYNC_ESRCH), 0,
		"TSYNC | TSYNC_ESRCH");
	long listener = install_flags(allow, 1, FLAG_NEW_LISTENER);
	if (sHost)
		cexpect(listener >= 0, 1, "NEW_LISTENER gives a descriptor");
	else
		cexpect(listener, -EINVAL, "NEW_LISTENER");
	return sChildFailures;
}


// #pragma mark - checker


struct checker_case {
	const char* name;
	struct insn insns[24];
	unsigned length;
	long result;
};

#define ALLOW S(RET_K, RET_ALLOW)

/*!	Linux's decisions, from net/core/filter.c and kernel/seccomp.c (6.1).
	Every accepted program allows every call when it runs.
*/
static const struct checker_case kCases[] = {
	// accepted
	{ "ret_k", { ALLOW }, 1, 0 },
	{ "ret_a", { S(LD_IMM, RET_ALLOW), S(RET_A, 0) }, 2, 0 },
	{ "alu", { S(LD_IMM, 1), S(ALU_ADD_K, 1), S(ALU_ADD_X, 0),
		S(ALU_SUB_K, 1), S(ALU_SUB_X, 0), S(ALU_MUL_K, 3), S(ALU_MUL_X, 0),
		S(ALU_DIV_K, 3), S(LDX_IMM, 2), S(ALU_DIV_X, 0), S(ALU_AND_K, 7),
		S(ALU_AND_X, 0), S(ALU_OR_K, 1), S(ALU_OR_X, 0), S(ALU_XOR_K, 5),
		S(ALU_XOR_X, 0), S(ALU_LSH_K, 31), S(ALU_LSH_X, 0), S(ALU_RSH_K, 31),
		S(ALU_RSH_X, 0), S(ALU_NEG, 0), S(TAX, 0), S(TXA, 0), ALLOW }, 24, 0 },
	{ "loads", { S(LD_W_ABS, 0), S(LD_W_ABS, 4), S(LD_W_ABS, 60),
		S(LD_W_LEN, 0), S(LDX_W_LEN, 0), S(LDX_IMM, 5), S(LD_IMM, 6), ALLOW },
		8, 0 },
	{ "scratch", { S(ST, 0), S(LD_MEM, 0), S(STX, 15), S(LDX_MEM, 15),
		ALLOW }, 5, 0 },
	{ "scratch_both_paths", { S(LD_W_ABS, 0), J(JEQ_K, NR_GETPPID, 0, 2),
		S(ST, 1), S(JA, 1), S(ST, 1), S(LD_MEM, 1), ALLOW }, 7, 0 },
	{ "scratch_across_ret", { S(ST, 0), ALLOW, S(LD_MEM, 0), ALLOW }, 4, 0 },
	{ "ja_0", { S(JA, 0), ALLOW }, 2, 0 },
	{ "jumps", { J(JEQ_K, 1, 0, 0), J(JGT_K, 1, 0, 0), J(JGE_K, 1, 0, 0),
		J(JSET_K, 1, 0, 0), J(JEQ_X, 0, 0, 0), J(JGT_X, 0, 0, 0),
		J(JGE_X, 0, 0, 0), J(JSET_X, 0, 0, 0), ALLOW }, 9, 0 },
	{ "jump_to_last", { J(JEQ_K, 0, 1, 0), ALLOW, ALLOW }, 3, 0 },
	// refused: lengths and the last instruction
	{ "length_0", { ALLOW }, 0, -EINVAL },
	{ "no_ret", { S(LD_IMM, 0) }, 1, -EINVAL },
	{ "last_not_ret", { ALLOW, S(LD_IMM, 0) }, 2, -EINVAL },
	// refused: codes
	{ "unknown_code", { S(0x00ff, 0), ALLOW }, 2, -EINVAL },
	{ "ret_x", { S(RET_X, 0) }, 1, -EINVAL },
	{ "mod_k", { S(LD_IMM, 5), S(ALU_MOD_K, 3), ALLOW }, 3, -EINVAL },
	{ "mod_x", { S(LDX_IMM, 3), S(ALU_MOD_X, 0), ALLOW }, 3, -EINVAL },
	{ "arsh", { S(ALU_ARSH_K, 1), ALLOW }, 2, -EINVAL },
	{ "jne", { J(JNE_K, 0, 0, 0), ALLOW }, 2, -EINVAL },
	{ "misc_0x27", { S(0x27, 0), ALLOW }, 2, -EINVAL },
	// refused: constants
	{ "div_k_0", { S(ALU_DIV_K, 0), ALLOW }, 2, -EINVAL },
	{ "lsh_k_32", { S(ALU_LSH_K, 32), ALLOW }, 2, -EINVAL },
	{ "rsh_k_32", { S(ALU_RSH_K, 32), ALLOW }, 2, -EINVAL },
	// refused: scratch memory
	{ "ld_mem_16", { S(ST, 0), S(LD_MEM, 16), ALLOW }, 3, -EINVAL },
	{ "st_16", { S(ST, 16), ALLOW }, 2, -EINVAL },
	{ "ld_unwritten", { S(LD_MEM, 0), ALLOW }, 2, -EINVAL },
	{ "ldx_unwritten", { S(ST, 2), S(LDX_MEM, 3), ALLOW }, 3, -EINVAL },
	{ "scratch_one_path", { S(LD_W_ABS, 0), J(JEQ_K, NR_GETPPID, 0, 1),
		S(ST, 1), S(LD_MEM, 1), ALLOW }, 5, -EINVAL },
	{ "unwritten_after_ret", { ALLOW, S(LD_MEM, 0), ALLOW }, 3, -EINVAL },
	// refused: jumps
	{ "ja_out", { S(JA, 1), ALLOW }, 2, -EINVAL },
	{ "ja_huge", { S(JA, 0xffffffff), ALLOW }, 2, -EINVAL },
	{ "jt_out", { J(JEQ_K, 0, 1, 0), ALLOW }, 2, -EINVAL },
	{ "jf_out", { J(JEQ_K, 0, 0, 1), ALLOW }, 2, -EINVAL },
	// refused: loads
	{ "abs_64", { S(LD_W_ABS, 64), ALLOW }, 2, -EINVAL },
	{ "abs_unaligned", { S(LD_W_ABS, 2), ALLOW }, 2, -EINVAL },
	{ "abs_ancillary", { S(LD_W_ABS, 0xfffff000), ALLOW }, 2, -EINVAL },
	{ "ld_h_abs", { S(LD_H_ABS, 0), ALLOW }, 2, -EINVAL },
	{ "ld_b_abs", { S(LD_B_ABS, 0), ALLOW }, 2, -EINVAL },
	{ "ld_w_ind", { S(LD_W_IND, 0), ALLOW }, 2, -EINVAL },
	{ "ld_h_ind", { S(LD_H_IND, 0), ALLOW }, 2, -EINVAL },
	{ "ldx_b_msh", { S(LDX_B_MSH, 0), ALLOW }, 2, -EINVAL },
};


static int
child_checker(void* unused)
{
	(void)unused;
	cexpect(set_nnp(), 0, "PR_SET_NO_NEW_PRIVS");
	for (unsigned i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
		cexpect(install(kCases[i].insns, kCases[i].length), kCases[i].result,
			kCases[i].name);
	}
	// the longest program
	for (int i = 0; i < 4096; i++)
		sLong[i] = (struct insn)S(LD_IMM, 0);
	sLong[4095] = (struct insn)ALLOW;
	cexpect(install(sLong, 4096), 0, "length_4096");
	sLong[4096] = (struct insn)ALLOW;
	cexpect(install(sLong, 4097), -EINVAL, "length_4097");
	return sChildFailures;
}


// #pragma mark - actions


static long
getppid_raw(void)
{
	return raw(NR_GETPPID);
}


struct action_request {
	uint32_t result;
	long want;		// getppid_raw()'s result; 1: the real parent's pid
};


static int
child_action(void* argument)
{
	struct action_request* request = (struct action_request*)argument;
	long ppid = getppid_raw();
	if (set_nnp() != 0 || on_getppid(request->result) != 0)
		return 50;
	cexpect(getppid_raw(), request->want == 1 ? ppid : request->want,
		"getppid under the filter");
	cexpect(raw(SYS_getpid), getpid(), "getpid under the filter");
	return sChildFailures;
}


static int
child_errno_clamp(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 50;
	static const struct { uint32_t data; long want; } kClamp[] = {
		{ 4095, -4095 }, { 4096, -4095 }, { 0xffff, -4095 }, { 1, -1 },
		{ 0, 0 },
	};
	for (unsigned i = 0; i < sizeof(kClamp) / sizeof(kClamp[0]); i++) {
		if (on_getppid(RET_ERRNO | kClamp[i].data) != 0)
			return 51;
		char what[48];
		snprintf(what, sizeof(what), "ERRNO with data %u", kClamp[i].data);
		cexpect(getppid_raw(), kClamp[i].want, what);
	}
	// glibc's syscall() turns -4095 into errno 4095
	errno = 0;
	if (on_getppid(RET_ERRNO | 4095) != 0)
		return 52;
	cexpect(syscall(SYS_getppid), -1, "syscall() under ERRNO 4095");
	cexpect(errno, 4095, "errno under ERRNO 4095");
	return sChildFailures;
}


static int
child_single(void* argument)
{
	uint32_t result = (uint32_t)(uintptr_t)argument;
	if (set_nnp() != 0 || on_getppid(result) != 0)
		return 50;
	getppid_raw();
	return 51;	// must not be reached
}


static volatile int sThreadDone;


static void*
filtered_thread(void* argument)
{
	uint32_t result = (uint32_t)(uintptr_t)argument;
	if (on_getppid(result) != 0)
		return (void*)(intptr_t)50;
	getppid_raw();
	sThreadDone = 1;	// must not be reached
	return NULL;
}


//! A second thread installs the filter and makes the call; with
//! KILL_THREAD only it ends, and the main thread joins it and goes on.
static int
child_other_thread(void* argument)
{
	if (set_nnp() != 0)
		return 50;
	sThreadDone = 0;
	pthread_t thread;
	if (pthread_create(&thread, NULL, filtered_thread, argument) != 0)
		return 51;
	void* result = NULL;
	pthread_join(thread, &result);
	if (result != NULL)
		return 52;
	if (sThreadDone)
		return 53;
	// the filter is the thread's own: the main thread's getppid runs
	if (getppid_raw() <= 0)
		return 54;
	return 0;
}


// #pragma mark - trap


static volatile int sSigsys;
static volatile long sInfoCode, sInfoErrno, sInfoSyscall, sInfoArch;
static void* volatile sInfoAddress;
static volatile unsigned long sContextRax, sContextRip;


static void
on_sigsys(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	ucontext_t* uc = (ucontext_t*)context;
	sInfoCode = info->si_code;
	sInfoErrno = info->si_errno;
	sInfoAddress = info->si_call_addr;
	sInfoSyscall = info->si_syscall;
	sInfoArch = info->si_arch;
	sContextRax = uc->uc_mcontext.gregs[REG_RAX];
	sContextRip = uc->uc_mcontext.gregs[REG_RIP];
	uc->uc_mcontext.gregs[REG_RAX] = 4242;
	sSigsys++;
}


static int
child_trap(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	if (set_nnp() != 0 || on_getppid(RET_TRAP | 0x1234) != 0)
		return 50;

	static const uint64_t kNumbers[] = { NR_GETPPID, 0x10000006eull,
		0xffffffff0000006eull };
	for (int i = 0; i < 3; i++) {
		sSigsys = 0;
		long result = raw(kNumbers[i]);
		cexpect(result, 4242, "the call's result (the handler's rax)");
		cexpect(sSigsys, 1, "SIGSYS handled once");
		cexpect(sInfoCode, 1, "si_code (SYS_SECCOMP)");
		cexpect(sInfoErrno, 0x1234, "si_errno (the data)");
		cexpect((long)(uintptr_t)sInfoAddress, (long)(uintptr_t)rg_syscall6_after,
			"si_call_addr");
		cexpect(sInfoSyscall, NR_GETPPID, "si_syscall");
		cexpect(sInfoArch, (long)0xc000003eu, "si_arch");
		cexpect((long)sContextRax, (long)kNumbers[i],
			"rax in the handler (rolled back)");
		cexpect((long)sContextRip, (long)(uintptr_t)rg_syscall6_after,
			"rip in the handler");
	}
	return sChildFailures;
}


static int
child_trap_blocked(void* argument)
{
	int ignored = (int)(intptr_t)argument;
	if (ignored)
		signal(SIGSYS, SIG_IGN);
	else {
		sigset_t set;
		sigemptyset(&set);
		sigaddset(&set, SIGSYS);
		sigprocmask(SIG_BLOCK, &set, NULL);
	}
	if (set_nnp() != 0 || on_getppid(RET_TRAP | 1) != 0)
		return 50;
	getppid_raw();
	return 51;	// must not be reached
}


// #pragma mark - data


//! The value of argument \a i in the data test
static uint64_t
argument_value(int i)
{
	return ((uint64_t)(0xa0000000u + i) << 32) | (0x10000000u + i);
}


static int
child_data(void* unused)
{
	(void)unused;
	// on getppid: ERRNO|1 if every argument, the arch and the instruction
	// pointer are as passed, ERRNO|2 if one is not
	struct insn filter[40];
	int n = 0;
	filter[n++] = (struct insn)S(LD_W_ABS, 0);
	filter[n++] = (struct insn)J(JEQ_K, NR_GETPPID, 0, 0);	// jf below
	int fails[16];
	int failCount = 0;
	for (int i = 0; i < 6; i++) {
		filter[n++] = (struct insn)S(LD_W_ABS, 16 + 8 * i);
		fails[failCount++] = n;
		filter[n++] = (struct insn)J(JEQ_K, (uint32_t)argument_value(i), 0, 0);
		filter[n++] = (struct insn)S(LD_W_ABS, 20 + 8 * i);
		fails[failCount++] = n;
		filter[n++] = (struct insn)J(JEQ_K, (uint32_t)(argument_value(i) >> 32),
			0, 0);
	}
	uint64_t ip = (uint64_t)(uintptr_t)rg_syscall6_after;
	filter[n++] = (struct insn)S(LD_W_ABS, 4);
	fails[failCount++] = n;
	filter[n++] = (struct insn)J(JEQ_K, 0xc000003eu, 0, 0);
	filter[n++] = (struct insn)S(LD_W_ABS, 8);
	fails[failCount++] = n;
	filter[n++] = (struct insn)J(JEQ_K, (uint32_t)ip, 0, 0);
	filter[n++] = (struct insn)S(LD_W_ABS, 12);
	fails[failCount++] = n;
	filter[n++] = (struct insn)J(JEQ_K, (uint32_t)(ip >> 32), 0, 0);
	filter[n++] = (struct insn)S(RET_K, RET_ERRNO | 1);
	int failIndex = n;
	filter[n++] = (struct insn)S(RET_K, RET_ERRNO | 2);
	int allowIndex = n;
	filter[n++] = (struct insn)ALLOW;
	filter[1].jf = allowIndex - 2;
	for (int i = 0; i < failCount; i++)
		filter[fails[i]].jf = failIndex - fails[i] - 1;

	if (set_nnp() != 0 || install(filter, n) != 0)
		return 50;
	cexpect(rg_syscall6(NR_GETPPID, argument_value(0), argument_value(1),
		argument_value(2), argument_value(3), argument_value(4),
		argument_value(5)), -1, "getppid with the arguments");
	cexpect(rg_syscall6(NR_GETPPID, argument_value(0), argument_value(1),
		argument_value(2), argument_value(3), argument_value(4),
		argument_value(5) ^ (1ull << 63)), -2,
		"getppid with args[5]'s top bit changed");
	cexpect(rg_syscall6(NR_GETPPID, argument_value(0) ^ 1, argument_value(1),
		argument_value(2), argument_value(3), argument_value(4),
		argument_value(5)), -2, "getppid with args[0]'s low bit changed");
	return sChildFailures;
}


static int
child_nr_bits(void* unused)
{
	(void)unused;
	struct insn minusOne[] = {
		S(LD_W_ABS, 0),
		J(JEQ_K, 0xffffffff, 0, 1),
		S(RET_K, RET_ERRNO | 9),
		ALLOW,
	};
	if (set_nnp() != 0 || on_getppid(RET_ERRNO | 7) != 0
		|| install(minusOne, 4) != 0) {
		return 50;
	}
	cexpect(raw(NR_GETPPID), -7, "110");
	cexpect(raw(0x10000006eull), -7, "0x10000006e (junk in the upper half)");
	cexpect(raw(0xffffffff0000006eull), -7, "0xffffffff0000006e");
	// The filter sees the x32 bit, so it allows the call; Renguin has no
	// x32 table (ENOSYS, as a kernel built without x32), a Linux host with
	// x32 runs getppid.
	long x32 = raw(0x4000006eull);
	if (sHost)
		cexpect(x32 > 0, 1, "0x4000006e (the x32 bit is seen, x32 getppid)");
	else
		cexpect(x32, -ENOSYS, "0x4000006e (the x32 bit is seen)");
	cexpect(raw(~0ull), -9, "-1 (0xffffffff for the filter)");
	cexpect(raw(0x00000000ffffffffull), -9, "0xffffffff");
	return sChildFailures;
}


// #pragma mark - semantics


struct semantics_case {
	const char* name;
	struct insn block[8];
	unsigned length;
	uint32_t want;
};

static const struct semantics_case kSemantics[] = {
	{ "add wraps", { S(LD_IMM, 0xffffffff), S(ALU_ADD_K, 2) }, 2, 1 },
	{ "sub wraps", { S(LD_IMM, 0), S(ALU_SUB_K, 1) }, 2, 0xffffffff },
	{ "mul wraps", { S(LD_IMM, 0x10000), S(ALU_MUL_K, 0x10000) }, 2, 0 },
	{ "mul x", { S(LD_IMM, 7), S(LDX_IMM, 6), S(ALU_MUL_X, 0) }, 3, 42 },
	{ "div unsigned", { S(LD_IMM, 0xffffffff), S(ALU_DIV_K, 2) }, 2,
		0x7fffffff },
	{ "div x", { S(LD_IMM, 100), S(LDX_IMM, 7), S(ALU_DIV_X, 0) }, 3, 14 },
	{ "lsh by x & 31", { S(LD_IMM, 1), S(LDX_IMM, 33), S(ALU_LSH_X, 0) }, 3,
		2 },
	{ "rsh by x & 31", { S(LD_IMM, 0x80000000), S(LDX_IMM, 63),
		S(ALU_RSH_X, 0) }, 3, 1 },
	{ "lsh k", { S(LD_IMM, 3), S(ALU_LSH_K, 31) }, 2, 0x80000000 },
	{ "rsh unsigned", { S(LD_IMM, 0x80000000), S(ALU_RSH_K, 31) }, 2, 1 },
	{ "neg", { S(LD_IMM, 1), S(ALU_NEG, 0) }, 2, 0xffffffff },
	{ "xor", { S(LD_IMM, 0xf0f0), S(ALU_XOR_K, 0xff00) }, 2, 0x0ff0 },
	{ "and or", { S(LD_IMM, 0xf0), S(ALU_OR_K, 0x0f), S(ALU_AND_K, 0x3c) },
		3, 0x3c },
	{ "scratch", { S(LD_IMM, 9), S(ST, 3), S(LD_IMM, 0), S(LDX_MEM, 3),
		S(TXA, 0) }, 5, 9 },
	{ "tax txa", { S(LD_IMM, 0x1234), S(TAX, 0), S(LD_IMM, 0), S(TXA, 0) }, 4,
		0x1234 },
	{ "ld len", { S(LD_W_LEN, 0) }, 1, 64 },
	{ "ldx len", { S(LDX_W_LEN, 0), S(TXA, 0) }, 2, 64 },
	{ "jgt unsigned", { S(LD_IMM, 0x80000000), J(JGT_K, 1, 0, 2),
		S(LD_IMM, 5), S(JA, 1), S(LD_IMM, 6) }, 5, 5 },
	{ "jge x", { S(LD_IMM, 5), S(LDX_IMM, 5), J(JGE_X, 0, 0, 2), S(LD_IMM, 7),
		S(JA, 1), S(LD_IMM, 8) }, 6, 7 },
	{ "jgt x false", { S(LD_IMM, 5), S(LDX_IMM, 5), J(JGT_X, 0, 0, 2),
		S(LD_IMM, 7), S(JA, 1), S(LD_IMM, 8) }, 6, 8 },
	{ "jset", { S(LD_IMM, 0x10), J(JSET_K, 0x30, 0, 2), S(LD_IMM, 1),
		S(JA, 1), S(LD_IMM, 2) }, 5, 1 },
	{ "jeq negative k", { S(LD_IMM, 0xfffffffe), J(JEQ_K, 0xfffffffe, 0, 2),
		S(LD_IMM, 3), S(JA, 1), S(LD_IMM, 4) }, 5, 3 },
};


/*!	On getppid: runs \a block, then returns ERRNO|1 if A is \a want and
	ERRNO|2 if not; other calls are allowed.
*/
static long
install_semantics(const struct semantics_case* test)
{
	struct insn filter[16];
	unsigned n = 0;
	filter[n++] = (struct insn)S(LD_W_ABS, 0);
	filter[n++] = (struct insn)J(JEQ_K, NR_GETPPID, 0, test->length + 3);
	for (unsigned i = 0; i < test->length; i++)
		filter[n++] = test->block[i];
	filter[n++] = (struct insn)J(JEQ_K, test->want, 0, 1);
	filter[n++] = (struct insn)S(RET_K, RET_ERRNO | 1);
	filter[n++] = (struct insn)S(RET_K, RET_ERRNO | 2);
	filter[n++] = (struct insn)ALLOW;
	return install(filter, n);
}


static int
child_semantics(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 50;
	// A and X start at 0: kept in M[0] and M[1] before anything else
	struct insn start[] = {
		S(ST, 0), S(STX, 1),
		S(LD_W_ABS, 0),
		J(JEQ_K, NR_GETPPID, 0, 6),
		S(LD_MEM, 0), J(JEQ_K, 0, 0, 3),
		S(LD_MEM, 1), J(JEQ_K, 0, 0, 1),
		S(RET_K, RET_ERRNO | 1),
		S(RET_K, RET_ERRNO | 2),
		ALLOW,
	};
	if (install(start, 11) != 0)
		return 51;
	cexpect(getppid_raw(), -1, "A and X start at 0");
	// Every later filter also answers ERRNO for getppid: ties go to the
	// newest, so each case decides alone.
	for (unsigned i = 0; i < sizeof(kSemantics) / sizeof(kSemantics[0]); i++) {
		if (install_semantics(&kSemantics[i]) != 0) {
			cexpect(1, 0, kSemantics[i].name);
			continue;
		}
		cexpect(getppid_raw(), -1, kSemantics[i].name);
	}
	// RET A
	struct insn returnA[] = {
		S(LD_W_ABS, 0), J(JEQ_K, NR_GETPPID, 0, 2),
		S(LD_IMM, RET_ERRNO | 7), S(RET_A, 0),
		ALLOW,
	};
	if (install(returnA, 5) != 0)
		return 52;
	cexpect(getppid_raw(), -7, "RET A");
	return sChildFailures;
}


//! A division by X == 0 ends the program with 0, KILL_THREAD: the
//! single-threaded child ends by SIGSYS.
static int
child_div_zero(void* unused)
{
	(void)unused;
	struct insn filter[] = {
		S(LD_W_ABS, 0), J(JEQ_K, NR_GETPPID, 0, 3),
		S(LDX_IMM, 0), S(ALU_DIV_X, 0), ALLOW,
		ALLOW,
	};
	if (set_nnp() != 0 || install(filter, 6) != 0)
		return 50;
	getppid_raw();
	return 51;	// must not be reached
}


// #pragma mark - precedence


struct precedence_case {
	const char* name;
	uint32_t older, newer;
	long want;		// getppid_raw()'s result; 1: the real parent's pid
};

static const struct precedence_case kPrecedence[] = {
	{ "ERRNO over ALLOW (older)", RET_ERRNO | 1, RET_ALLOW, -1 },
	{ "ERRNO over ALLOW (newer)", RET_ALLOW, RET_ERRNO | 1, -1 },
	{ "a tie goes to the newer", RET_ERRNO | 1, RET_ERRNO | 2, -2 },
	{ "ERRNO over TRACE", RET_TRACE | 1, RET_ERRNO | 4, -4 },
	{ "ERRNO over TRACE (newer)", RET_ERRNO | 4, RET_TRACE | 1, -4 },
	{ "ERRNO over USER_NOTIF", RET_USER_NOTIF, RET_ERRNO | 5, -5 },
	{ "USER_NOTIF over TRACE", RET_TRACE | 1, RET_USER_NOTIF, -ENOSYS },
	{ "ERRNO over LOG", RET_LOG, RET_ERRNO | 6, -6 },
	{ "LOG over ALLOW", RET_ALLOW, RET_LOG, 1 },
};


static int
child_precedence(void* argument)
{
	const struct precedence_case* test
		= (const struct precedence_case*)argument;
	long ppid = getppid_raw();
	if (set_nnp() != 0 || on_getppid(test->older) != 0
		|| on_getppid(test->newer) != 0) {
		return 50;
	}
	cexpect(getppid_raw(), test->want == 1 ? ppid : test->want, test->name);
	return sChildFailures;
}


static int
child_precedence_three(void* unused)
{
	(void)unused;
	if (set_nnp() != 0 || on_getppid(RET_ERRNO | 1) != 0
		|| on_getppid(RET_ERRNO | 2) != 0 || on_getppid(RET_ALLOW) != 0
		|| on_getppid(RET_ERRNO | 3) != 0) {
		return 50;
	}
	cexpect(getppid_raw(), -3, "the newest of three ERRNO filters");
	return sChildFailures;
}


struct pair_request {
	uint32_t older, newer;
};


static void*
pair_thread(void* argument)
{
	struct pair_request* request = (struct pair_request*)argument;
	if (on_getppid(request->older) != 0 || on_getppid(request->newer) != 0)
		return (void*)(intptr_t)50;
	getppid_raw();
	sThreadDone = 1;
	return NULL;
}


//! Two filters in a second thread; the process ends if the winner is
//! KILL_PROCESS, else (KILL_THREAD) only the thread does: exit 0.
static int
child_pair_thread(void* argument)
{
	if (set_nnp() != 0)
		return 50;
	sThreadDone = 0;
	pthread_t thread;
	if (pthread_create(&thread, NULL, pair_thread, argument) != 0)
		return 51;
	void* result = NULL;
	pthread_join(thread, &result);
	if (result != NULL)
		return 52;
	return sThreadDone ? 53 : 0;
}


//! TRAP over ERRNO: the handler runs.
static int
child_trap_over_errno(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	if (set_nnp() != 0 || on_getppid(RET_TRAP | 3) != 0
		|| on_getppid(RET_ERRNO | 1) != 0) {
		return 50;
	}
	sSigsys = 0;
	cexpect(getppid_raw(), 4242, "TRAP over ERRNO");
	cexpect(sSigsys, 1, "the SIGSYS handler ran");
	cexpect(sInfoErrno, 3, "the TRAP's data");
	return sChildFailures;
}


// #pragma mark - limit


static long
install_length(unsigned length)
{
	for (unsigned i = 0; i + 1 < length; i++)
		sLong[i] = (struct insn)S(LD_IMM, 0);
	sLong[length - 1] = (struct insn)ALLOW;
	return install(sLong, length);
}


/*!	Linux counts each program's converted length: here n - 1 loads (1
	each), a RET K (2) and the prologue (3), n + 4 in all, and 4 more per
	filter on the chain. Seven programs of 4096 take 7 * 4104 = 28728 of
	the 32768; an eighth would need 4100 more. The rest, 4040, is a program
	of 4036 instructions; 4037 is one too many.
*/
static int
child_limit(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 50;
	for (int i = 0; i < 7; i++) {
		char what[48];
		snprintf(what, sizeof(what), "program %d of 4096", i + 1);
		cexpect(install_length(4096), 0, what);
	}
	cexpect(install_length(4096), -ENOMEM, "an eighth program of 4096");
	cexpect(install_length(4037), -ENOMEM, "4037 after seven");
	cexpect(install_length(4036), 0, "4036 after seven");
	cexpect(install_length(1), -ENOMEM, "1 on a full chain");
	cexpect(status_has("/proc/self/status", "Seccomp_filters:\t8"), 1,
		"Seccomp_filters: 8 line");
	return sChildFailures;
}


// #pragma mark - inherit


static volatile int sEarlyGo;
static volatile int sEarlyReady;
static volatile pid_t sEarlyId;


static void*
early_thread(void* unused)
{
	(void)unused;
	sEarlyId = syscall(SYS_gettid);
	sEarlyReady = 1;
	while (!sEarlyGo)
		usleep(1000);
	if (getppid_raw() <= 0)
		return (void*)(intptr_t)2;
	if (get_seccomp() != 0)
		return (void*)(intptr_t)3;
	if (!status_has("/proc/thread-self/status", "Seccomp:\t0"))
		return (void*)(intptr_t)4;
	return NULL;
}


static void*
late_thread(void* unused)
{
	(void)unused;
	if (getppid_raw() != -5)
		return (void*)(intptr_t)5;
	if (get_seccomp() != 2)
		return (void*)(intptr_t)6;
	if (!status_has("/proc/thread-self/status", "Seccomp_filters:\t1"))
		return (void*)(intptr_t)7;
	// a filter of its own does not reach the main thread
	if (on_getppid(RET_ERRNO | 8) != 0 || getppid_raw() != -8)
		return (void*)(intptr_t)8;
	return NULL;
}


static int
child_inherit(void* unused)
{
	(void)unused;
	pthread_t early;
	sEarlyGo = 0;
	sEarlyReady = 0;
	if (pthread_create(&early, NULL, early_thread, NULL) != 0)
		return 50;
	while (!sEarlyReady)
		usleep(1000);
	if (set_nnp() != 0 || on_getppid(RET_ERRNO | 5) != 0)
		return 51;
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/task/%d/status", (int)sEarlyId);
	cexpect(status_has(path, "Seccomp:\t0"), 1, "the earlier thread's status");
	sEarlyGo = 1;
	void* result;
	pthread_join(early, &result);
	cexpect((long)(intptr_t)result, 0, "the earlier thread");

	pthread_t late;
	if (pthread_create(&late, NULL, late_thread, NULL) != 0)
		return 52;
	pthread_join(late, &result);
	cexpect((long)(intptr_t)result, 0, "the later thread");
	cexpect(getppid_raw(), -5, "the main thread after the later thread's filter");

	// fork(): the child has the chain; its new filter stays its own
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		if (getppid_raw() != -5)
			_exit(2);
		if (get_seccomp() != 2)
			_exit(3);
		if (on_getppid(RET_ERRNO | 6) != 0 || getppid_raw() != -6)
			_exit(4);
		if (!status_has("/proc/self/status", "Seccomp_filters:\t2"))
			_exit(5);
		_exit(0);
	}
	int status = wait_for(pid, 10);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : 100 + status, 0,
		"the fork() child");
	cexpect(getppid_raw(), -5, "the parent after the child's filter");

	// exec keeps the chain
	pid = fork();
	if (pid == 0) {
		char* args[] = { (char*)"libc-seccomp-filter", (char*)"--probe-exec",
			NULL };
		execv("/proc/self/exe", args);
		_exit(9);
	}
	status = wait_for(pid, 10);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : 100 + status, 0,
		"the exec'ed program");
	return sChildFailures;
}


// #pragma mark - proc


static volatile int sProcGo;
static volatile int sProcReady;
static volatile pid_t sProcId;


static void*
proc_thread(void* unused)
{
	(void)unused;
	sProcId = syscall(SYS_gettid);
	if (on_getppid(RET_ERRNO | 1) != 0)
		return (void*)(intptr_t)2;
	sProcReady = 1;
	while (!sProcGo)
		usleep(1000);
	return NULL;
}


static int
child_proc(void* unused)
{
	(void)unused;
	cexpect(status_has("/proc/self/status", "Seccomp:\t0"), 1, "Seccomp: 0");
	cexpect(status_has("/proc/self/status", "Seccomp_filters:\t0"), 1,
		"Seccomp_filters: 0");
	if (set_nnp() != 0)
		return 50;
	sProcGo = 0;
	sProcReady = 0;
	pthread_t thread;
	if (pthread_create(&thread, NULL, proc_thread, NULL) != 0)
		return 51;
	while (!sProcReady)
		usleep(1000);
	struct insn allow[] = { ALLOW };
	for (int i = 0; i < 3; i++) {
		if (install(allow, 1) != 0)
			return 52;
	}
	cexpect(status_has("/proc/self/status", "Seccomp:\t2"), 1, "Seccomp: 2");
	cexpect(status_has("/proc/self/status", "Seccomp_filters:\t3"), 1,
		"Seccomp_filters: 3");
	cexpect(status_has("/proc/thread-self/status", "Seccomp_filters:\t3"), 1,
		"thread-self: Seccomp_filters: 3");
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/task/%d/status", (int)sProcId);
	cexpect(status_has(path, "Seccomp:\t2"), 1, "the thread's Seccomp: 2");
	cexpect(status_has(path, "Seccomp_filters:\t1"), 1,
		"the thread's Seccomp_filters: 1");
	sProcGo = 1;
	pthread_join(thread, NULL);
	return sChildFailures;
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);

	if (argc > 1 && strcmp(argv[1], "--probe-exec") == 0) {
		// exec'ed by inherit under a filter that answers getppid ERRNO 5
		if (getppid_raw() != -5)
			return 20;
		if (get_seccomp() != 2)
			return 21;
		if (!status_has("/proc/self/status", "Seccomp:\t2"))
			return 22;
		if (!status_has("/proc/self/status", "Seccomp_filters:\t1"))
			return 23;
		if (syscall(SYS_prctl, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0) != 1)
			return 24;
		return 0;
	}
	if (argc > 1 && strcmp(argv[1], "--host") == 0)
		sHost = 1;

	int status;

	begin_part("avail");
	expect_exit(in_child(child_avail, NULL), 0, "the checks");
	end_part();

	begin_part("install");
	expect_exit(in_child(child_install, NULL), 0, "the checks");
	status = in_child(child_install_admin, NULL);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 100)
		expect_exit(status, 0, "with CAP_SYS_ADMIN");
	end_part();

	begin_part("flags");
	expect_exit(in_child(child_flags, NULL), 0, "the checks");
	end_part();

	begin_part("checker");
	expect_exit(in_child(child_checker, NULL), 0, "the checks");
	end_part();

	begin_part("actions");
	struct action_request allow = { RET_ALLOW, 1 };
	expect_exit(in_child(child_action, &allow), 0, "ALLOW");
	struct action_request error = { RET_ERRNO | 13, -13 };
	expect_exit(in_child(child_action, &error), 0, "ERRNO 13");
	struct action_request logged = { RET_LOG, 1 };
	expect_exit(in_child(child_action, &logged), 0, "LOG");
	struct action_request traced = { RET_TRACE | 5, -ENOSYS };
	expect_exit(in_child(child_action, &traced), 0, "TRACE");
	struct action_request notified = { RET_USER_NOTIF, -ENOSYS };
	expect_exit(in_child(child_action, &notified), 0, "USER_NOTIF");
	expect_exit(in_child(child_errno_clamp, NULL), 0, "ERRNO clamping");
	expect_signal(in_child(child_single, (void*)(uintptr_t)RET_KILL_THREAD),
		SIGSYS, "KILL_THREAD, one thread");
	expect_signal(in_child(child_single, (void*)(uintptr_t)RET_KILL_PROCESS),
		SIGSYS, "KILL_PROCESS, one thread");
	expect_exit(in_child(child_other_thread,
		(void*)(uintptr_t)RET_KILL_THREAD), 0, "KILL_THREAD, second thread");
	expect_signal(in_child(child_other_thread,
		(void*)(uintptr_t)RET_KILL_PROCESS), SIGSYS,
		"KILL_PROCESS, second thread");
	expect_signal(in_child(child_other_thread, (void*)(uintptr_t)0x00010000),
		SIGSYS, "unknown action 0x10000, second thread");
	expect_signal(in_child(child_other_thread, (void*)(uintptr_t)0x7ffe0000),
		SIGSYS, "unknown action 0x7ffe0000, second thread");
	expect_signal(in_child(child_other_thread, (void*)(uintptr_t)0x90000000),
		SIGSYS, "unknown action 0x90000000, second thread");
	end_part();

	begin_part("trap");
	expect_exit(in_child(child_trap, NULL), 0, "the handler");
	expect_signal(in_child(child_trap_blocked, (void*)0), SIGSYS,
		"SIGSYS blocked");
	expect_signal(in_child(child_trap_blocked, (void*)1), SIGSYS,
		"SIGSYS ignored");
	end_part();

	begin_part("data");
	expect_exit(in_child(child_data, NULL), 0, "the checks");
	end_part();

	begin_part("nr_bits");
	expect_exit(in_child(child_nr_bits, NULL), 0, "the checks");
	end_part();

	begin_part("semantics");
	expect_exit(in_child(child_semantics, NULL), 0, "the checks");
	expect_signal(in_child(child_div_zero, NULL), SIGSYS,
		"division by X == 0");
	end_part();

	begin_part("precedence");
	for (unsigned i = 0; i < sizeof(kPrecedence) / sizeof(kPrecedence[0]);
			i++) {
		expect_exit(in_child(child_precedence, (void*)&kPrecedence[i]), 0,
			kPrecedence[i].name);
	}
	expect_exit(in_child(child_precedence_three, NULL), 0, "three filters");
	expect_signal(in_child(child_single, (void*)(uintptr_t)RET_KILL_PROCESS),
		SIGSYS, "KILL_PROCESS");
	struct pair_request processOverThread
		= { RET_KILL_PROCESS, RET_KILL_THREAD };
	expect_signal(in_child(child_pair_thread, &processOverThread), SIGSYS,
		"KILL_PROCESS over KILL_THREAD");
	struct pair_request threadOverErrno = { RET_ERRNO | 1, RET_KILL_THREAD };
	expect_exit(in_child(child_pair_thread, &threadOverErrno), 0,
		"KILL_THREAD over ERRNO");
	struct pair_request unknownOverThread = { RET_KILL_THREAD, 0xfff00000 };
	expect_signal(in_child(child_pair_thread, &unknownOverThread), SIGSYS,
		"unknown 0xfff00000 over KILL_THREAD");
	expect_exit(in_child(child_trap_over_errno, NULL), 0, "TRAP over ERRNO");
	end_part();

	begin_part("limit");
	expect_exit(in_child(child_limit, NULL), 0, "the checks");
	end_part();

	begin_part("inherit");
	expect_exit(in_child(child_inherit, NULL), 0, "the checks");
	end_part();

	begin_part("proc");
	expect_exit(in_child(child_proc, NULL), 0, "the checks");
	end_part();

	if (sFailures != 0)
		return 1;
	printf("ok\n");
	return 0;
}
