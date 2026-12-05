/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * seccomp and ptrace see i386 calls as Linux shows them (batch 18, roadmap
 * R13b PR 2; security model section 3.4): seccomp_data.arch is
 * AUDIT_ARCH_I386 and nr the i386 number for a call made through int $0x80
 * by an i386 program, and a 64-bit thread's int $0x80 is never taken for
 * an i386 call (it faults, a documented deviation: Linux runs the i386
 * table). Runs hello32 and write32 from its own directory. One line per
 * check, then "ok".
 *
 *  arch_kill    a filter allowing only AUDIT_ARCH_X86_64 survives the exec
 *               of an i386 program, which dies by SIGSYS at its first call
 *  i386_nr      a filter giving EPERM for (AUDIT_ARCH_I386, write = 4)
 *               makes write32's write fail with EPERM (exit status 1)
 *  ptrace_info  a tracer's PTRACE_GET_SYSCALL_INFO at hello32's first
 *               syscall-enter-stop: AUDIT_ARCH_I386, nr 4 (write), its
 *               arguments 1 and 8 from ebx and edx
 *  int80_64     a 64-bit thread whose filter kills every non-x86-64 call
 *               runs int $0x80: SIGSEGV (the #GP), not SIGSYS
 *  persona      the same after personality(PER_LINUX32): the ABI follows
 *               the program's ELF class and the code segment, never the
 *               personality (security review of #129)
 */

#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/personality.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static char sDirectory[PATH_MAX];


static void
program_path(char* path, size_t size, const char* name)
{
	snprintf(path, size, "%s/%s", sDirectory, name);
}


static int
install(struct sock_filter* code, unsigned short count)
{
	struct sock_fprog program = { count, code };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
		return -1;
	return syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program);
}


static void
child_arch_kill(void)
{
	struct sock_filter code[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
	};
	if (install(code, 4) != 0)
		_exit(90);
	char path[PATH_MAX];
	program_path(path, sizeof(path), "hello32");
	execl(path, path, (char*)NULL);
	_exit(91);
}


static void
child_i386_nr(void)
{
	struct sock_filter code[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_I386, 0, 3),
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 4, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	if (install(code, 6) != 0)
		_exit(90);
	char path[PATH_MAX];
	program_path(path, sizeof(path), "write32");
	execl(path, path, (char*)NULL);
	_exit(91);
}


static void
child_int80(int persona)
{
	struct sock_filter code[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, arch)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, AUDIT_ARCH_X86_64, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_KILL_PROCESS),
	};
	if (persona && personality(PER_LINUX32) < 0)
		_exit(92);
	if (install(code, 4) != 0)
		_exit(90);
	long result;
	/* i386 exit(77) if it ran as an i386 call */
	__asm__ volatile("int $0x80" : "=a"(result) : "a"(1L), "b"(77L)
		: "memory");
	_exit(93);
}


static void
report_signal(const char* name, int status, int signal)
{
	if (WIFSIGNALED(status) && WTERMSIG(status) == signal)
		printf("%s\n", name);
	else
		printf("%s: status %#x (want signal %d)\n", name, status, signal);
}


static int
run(void (*function)(void))
{
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		function();
		_exit(99);
	}
	int status = 0;
	waitpid(child, &status, 0);
	return status;
}


static void child_int80_plain(void) { child_int80(0); }
static void child_int80_persona(void) { child_int80(1); }


static void
check_ptrace_info(void)
{
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		ptrace(PTRACE_TRACEME, 0, 0, 0);
		raise(SIGSTOP);
		char path[PATH_MAX];
		program_path(path, sizeof(path), "hello32");
		execl(path, path, (char*)NULL);
		_exit(91);
	}
	int status;
	waitpid(child, &status, 0);
	ptrace(PTRACE_SETOPTIONS, child, 0, PTRACE_O_TRACESYSGOOD
		| PTRACE_O_EXITKILL);
	struct __ptrace_syscall_info info;
	int found = 0;
	for (int i = 0; i < 20 && !found; i++) {
		if (ptrace(PTRACE_SYSCALL, child, 0, 0) != 0)
			break;
		if (waitpid(child, &status, 0) != child || !WIFSTOPPED(status))
			break;
		if (WSTOPSIG(status) != (SIGTRAP | 0x80))
			continue;
		memset(&info, 0, sizeof(info));
		long size = ptrace(PTRACE_GET_SYSCALL_INFO, child,
			(void*)sizeof(info), &info);
		if (size > 0 && info.op == PTRACE_SYSCALL_INFO_ENTRY
			&& info.arch == AUDIT_ARCH_I386) {
			found = 1;
		} else if (size > 0 && info.op == PTRACE_SYSCALL_INFO_ENTRY) {
			/* the 64-bit execve() before the i386 program: go on */
			continue;
		}
	}
	if (found && info.entry.nr == 4 && info.entry.args[0] == 1
		&& info.entry.args[2] == 8) {
		printf("ptrace_info\n");
	} else {
		printf("ptrace_info: found %d arch %#x nr %llu args %llu %llu\n",
			found, info.arch, (unsigned long long)info.entry.nr,
			(unsigned long long)info.entry.args[0],
			(unsigned long long)info.entry.args[2]);
	}
	kill(child, SIGKILL);
	waitpid(child, &status, 0);
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	ssize_t length = readlink("/proc/self/exe", sDirectory,
		sizeof(sDirectory) - 1);
	if (length <= 0)
		return 2;
	sDirectory[length] = '\0';
	char* slash = strrchr(sDirectory, '/');
	if (slash != NULL)
		*slash = '\0';

	report_signal("arch_kill", run(child_arch_kill), SIGSYS);

	int status = run(child_i386_nr);
	if (WIFEXITED(status) && WEXITSTATUS(status) == EPERM)
		printf("i386_nr\n");
	else
		printf("i386_nr: status %#x\n", status);

	check_ptrace_info();

	report_signal("int80_64", run(child_int80_plain), SIGSEGV);
	report_signal("persona", run(child_int80_persona), SIGSEGV);

	printf("ok\n");
	return 0;
}
