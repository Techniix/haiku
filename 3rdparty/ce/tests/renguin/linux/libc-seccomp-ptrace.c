/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * A tracer's rewrite of a system call number at the syscall-enter-stop is
 * what the seccomp filters see (Linux since 4.8: syscall_trace_enter()
 * runs before __secure_computing(); docs/design/renguin-security-model.md
 * sections 3.5 and 5.2). Static glibc program, run on --smp 2.
 *
 * Asked for after chrome.sandbox_sigsys failed once (run
 * 20261204-165953): the probe rewrote a renderer's mprotect() into
 * reboot() and saw no SIGSYS. This checks the kernel side without
 * Chromium, under load:
 *
 *  A child installs a filter that traps reboot() (SECCOMP_RET_TRAP) and
 *  allows the rest, then starts eight threads that call mprotect() and
 *  getppid() in a loop. The parent seizes every thread and, at each
 *  syscall-enter-stop, rewrites the call into reboot(). Every rewrite
 *  must end in a SIGSYS signal-delivery-stop with si_code SYS_SECCOMP and
 *  si_syscall 169, never in a syscall-exit-stop (the call run unfiltered).
 *  "recheck <rewrites>" when all of them were trapped. Before it, "status"
 *  (part_status()): who sees another process's Seccomp lines.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/user.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef SYS_SECCOMP
#	define SYS_SECCOMP 1
#endif

static const int kThreads = 8;
static const int kRewritesPerThread = 500;

static int sReport[2];


static void
sigsys_handler(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	(void)info;
	(void)context;
	// the trapped call simply returns; the loop goes on
}


static void*
caller(void* argument)
{
	(void)argument;
	pid_t tid = (pid_t)syscall(SYS_gettid);
	if (write(sReport[1], &tid, sizeof(tid)) != sizeof(tid))
		return NULL;
	void* page = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	for (;;) {
		syscall(SYS_mprotect, page, 4096, PROT_READ | PROT_WRITE);
		syscall(SYS_getppid);
	}
	return NULL;
}


static void
child_main(void)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = sigsys_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	struct sock_filter filter[] = {
		BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
		BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_reboot, 0, 1),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP | 7),
		BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
	};
	struct sock_fprog program = { 4, filter };
	if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0
		|| syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program) != 0) {
		_exit(10);
	}
	pthread_t threads[kThreads];
	for (int i = 0; i < kThreads; i++)
		pthread_create(&threads[i], NULL, caller, NULL);
	for (;;)
		pause();
}


/*!	fix/seccomp-status-visible ("status", first): another process's
	"Seccomp:" and "Seccomp_filters:" lines (/proc/<pid>/status and
	/proc/<pid>/task/<tid>/status). A child under one filter: its parent,
	which passes the ptrace read check (same user, dumpable), sees
	"Seccomp:\t2" and "Seccomp_filters:\t1" in both files. Once the child
	is not dumpable (PR_SET_DUMPABLE 0), the parent (no CAP_SYS_PTRACE)
	no longer passes the check and Renguin leaves the lines out. Linux
	shows them to every reader of the world-readable file, which this
	accepts on a Linux host (no /boot/system): a deviation of Renguin's,
	the stricter side.
*/
static bool
status_line(pid_t pid, pid_t tid, const char* key, char* value, size_t size)
{
	char path[96];
	if (tid > 0)
		snprintf(path, sizeof(path), "/proc/%d/task/%d/status", (int)pid,
			(int)tid);
	else
		snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
	FILE* file = fopen(path, "re");
	if (file == NULL)
		return false;
	char line[256];
	bool found = false;
	size_t length = strlen(key);
	while (!found && fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, key, length) == 0 && line[length] == ':') {
			strlcpy(value, line + length + 1, size);
			value[strcspn(value, "\n")] = '\0';
			found = true;
		}
	}
	fclose(file);
	return found;
}


static void
part_status(void)
{
	int ready[2], go[2];
	if (pipe(ready) != 0 || pipe(go) != 0)
		return;
	pid_t child = fork();
	if (child == 0) {
		struct sock_filter filter[] = {
			BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
		};
		struct sock_fprog program = { 1, filter };
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0
			|| syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, 0, &program)
				!= 0) {
			_exit(10);
		}
		char c = 'r';
		if (write(ready[1], &c, 1) != 1 || read(go[0], &c, 1) != 1)
			_exit(11);
		prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
		if (write(ready[1], &c, 1) != 1 || read(go[0], &c, 1) != 1)
			_exit(11);
		_exit(0);
	}
	char c;
	if (read(ready[0], &c, 1) != 1) {
		printf("status: child did not start\n");
		return;
	}
	char mode[32] = "", count[32] = "", taskMode[32] = "";
	bool seen = status_line(child, 0, "Seccomp", mode, sizeof(mode))
		&& status_line(child, 0, "Seccomp_filters", count, sizeof(count))
		&& status_line(child, child, "Seccomp", taskMode, sizeof(taskMode));
	bool readable = seen && strcmp(mode, "\t2") == 0
		&& strcmp(count, "\t1") == 0 && strcmp(taskMode, "\t2") == 0;
	if (write(go[1], "g", 1) != 1 || read(ready[0], &c, 1) != 1) {
		printf("status: child did not go on\n");
		return;
	}
	char hidden[32] = "";
	bool shown = status_line(child, 0, "Seccomp", hidden, sizeof(hidden))
		|| status_line(child, child, "Seccomp", hidden, sizeof(hidden));
	bool onLinux = access("/boot/system", F_OK) != 0;
	if (write(go[1], "g", 1) != 1)
		return;
	waitpid(child, NULL, 0);
	if (!readable || (shown && !onLinux)) {
		printf("status: dumpable child: Seccomp [%s] filters [%s] task [%s] "
			"(want 2, 1, 2); not dumpable: shown %d [%s]\n", mode, count,
			taskMode, shown, hidden);
		return;
	}
	printf("status\n");
}


int
main(void)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	part_status();
	if (pipe(sReport) != 0)
		return 1;
	pid_t child = fork();
	if (child == 0) {
		close(sReport[0]);
		child_main();
	}
	close(sReport[1]);

	pid_t tids[kThreads];
	int rewrites[kThreads];
	bool pending[kThreads];
	for (int i = 0; i < kThreads; i++) {
		if (read(sReport[0], &tids[i], sizeof(tids[i])) != sizeof(tids[i])) {
			printf("recheck: no thread %d\n", i);
			kill(child, SIGKILL);
			return 1;
		}
		rewrites[i] = 0;
		pending[i] = false;
		if (ptrace(PTRACE_SEIZE, tids[i], 0,
				(void*)PTRACE_O_TRACESYSGOOD) != 0) {
			printf("recheck: seize %d: %s\n", (int)tids[i], strerror(errno));
			kill(child, SIGKILL);
			return 1;
		}
		ptrace(PTRACE_INTERRUPT, tids[i], 0, 0);
	}

	int trapped = 0;
	int unfiltered = 0;
	int badInfo = 0;
	int done = 0;
	alarm(240);
	while (done < kThreads) {
		int status;
		pid_t tid = waitpid(-1, &status, __WALL);
		if (tid < 0)
			break;
		int index = -1;
		for (int i = 0; i < kThreads; i++) {
			if (tids[i] == tid)
				index = i;
		}
		if (index < 0 || !WIFSTOPPED(status))
			continue;
		int signal = WSTOPSIG(status);
		int deliver = 0;
		if ((status >> 16) != 0) {
			// the interrupt's stop
		} else if (signal == (SIGTRAP | 0x80)) {
			struct user_regs_struct regs;
			ptrace(PTRACE_GETREGS, tid, 0, &regs);
			if (pending[index]) {
				// the syscall-exit-stop of a rewritten call: trapped, it
				// shows the call number rolled back into rax (Linux's
				// syscall_rollback(), Renguin's too) and the SIGSYS
				// follows; anything else is a result: it ran without the
				// filter seeing reboot()
				if ((long long)regs.rax != SYS_reboot) {
					unfiltered++;
					pending[index] = false;
					if (unfiltered == 1) {
						printf("recheck: thread %d: rewritten call returned "
							"%lld without SIGSYS\n", index,
							(long long)regs.rax);
					}
				}
			} else if (rewrites[index] < kRewritesPerThread
				&& (regs.orig_rax == SYS_mprotect
					|| regs.orig_rax == SYS_getppid)
				&& (long long)regs.rax == -ENOSYS) {
				// an entry stop (rax is -ENOSYS there): rewrite it
				regs.orig_rax = SYS_reboot;
				ptrace(PTRACE_SETREGS, tid, 0, &regs);
				pending[index] = true;
				rewrites[index]++;
			}
		} else if (signal == SIGSYS) {
			siginfo_t info;
			memset(&info, 0, sizeof(info));
			ptrace(PTRACE_GETSIGINFO, tid, 0, &info);
			if (pending[index]) {
				pending[index] = false;
				trapped++;
				if (info.si_code != SYS_SECCOMP
					|| info.si_syscall != SYS_reboot) {
					badInfo++;
				}
			}
			deliver = SIGSYS;
		} else
			deliver = signal;
		if (rewrites[index] >= kRewritesPerThread && !pending[index]) {
			ptrace(PTRACE_DETACH, tid, 0, (void*)(long)deliver);
			done++;
			continue;
		}
		ptrace(PTRACE_SYSCALL, tid, 0, (void*)(long)deliver);
	}
	kill(child, SIGKILL);
	waitpid(child, NULL, 0);
	int total = kThreads * kRewritesPerThread;
	if (trapped != total || unfiltered != 0 || badInfo != 0) {
		printf("recheck: %d rewrites, %d trapped, %d ran unfiltered, %d with "
			"wrong siginfo\n", total, trapped, unfiltered, badInfo);
		return 0;
	}
	printf("recheck %d\n", total);
	return 0;
}
