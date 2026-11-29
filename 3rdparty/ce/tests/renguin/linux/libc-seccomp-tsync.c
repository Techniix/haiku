/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * seccomp, part R1c (batch 17; docs/design/renguin-security-model.md
 * sections 3.2, 3.5, 3.6, 6.1 and 6.3). Static glibc program. One line per
 * part, then "ok"; each part runs in fork()ed children. The expectations
 * were written from the Linux 6.1 sources (kernel/seccomp.c,
 * kernel/signal.c, fs/coredump.c) and checked by running this program
 * natively on a Linux host: "libc-seccomp-tsync --host" expects Linux's
 * answer where Renguin deviates on purpose (restart_syscall, section 6.1;
 * core files, section 6.3) or has no counterpart (Haiku's user area).
 *
 *  tsync          SECCOMP_FILTER_FLAG_TSYNC from the main thread with four
 *                 other threads, two blocked in read() and two spinning
 *                 without system calls, made before no_new_privs was set:
 *                 every thread then has the filter (its getppid is refused),
 *                 no_new_privs, mode 2 and one filter in its /proc status
 *  tsync_shared   TSYNC when the other threads share an older filter, or
 *                 have an older part of the caller's chain (an ancestor):
 *                 they take the caller's whole chain
 *  tsync_diverged a thread with a filter of its own: TSYNC returns its
 *                 thread ID and installs nothing, for any thread of the
 *                 team; another thread is left as it was
 *  tsync_esrch    the same with TSYNC_ESRCH: ESRCH; TSYNC_ESRCH without
 *                 TSYNC is a plain install
 *  tsync_strict   a thread in strict mode: TSYNC returns its ID, or ESRCH
 *                 with TSYNC_ESRCH
 *  tsync_create   threads made by another thread while TSYNC runs: every
 *                 one of them has the filter
 *  tsync_sandbox  Chromium's pattern: sixteen threads, the filter set with
 *                 TSYNC from a thread that is not the main thread; the main
 *                 thread and all the others have it and no_new_privs
 *  tsync_nodata   the same in a child made by a raw fork() (its main thread
 *                 has no Renguin thread data yet: the team's initial
 *                 confinement gets the filter)
 *  trap_restart   a read() blocked, interrupted by a SA_RESTART handler that
 *                 installs a TRAP filter for read: the restarted call goes
 *                 through the filter (SIGSYS, si_syscall 0)
 *  restart_block  a nanosleep() restarted after SIGSTOP and SIGCONT: Linux
 *                 restarts it as restart_syscall (219); Renguin issues the
 *                 original number again (a deviation, section 6.1), in
 *                 both directions: a filter that refuses 219 only, and one
 *                 (set by TSYNC during the sleep) that refuses nanosleep
 *  trap_handler   a forbidden call inside the SIGSYS handler ends the
 *                 process with SIGSYS; TRAP with a handler and SIGSYS
 *                 blocked, with SIGSYS blocked by the sa_mask of the
 *                 handler that makes the call, and with SIGSYS ignored in a
 *                 second thread: each ends the process with SIGSYS
 *  defer          Haiku's user_thread defer_signals, set by the program in
 *                 its "user area": a TRAP's SIGSYS is still delivered at
 *                 once, and with SIGSYS blocked it still ends the process
 *                 (Renguin only; Linux has no such area)
 *  core           a core-dumping signal of a confined process (KILL_PROCESS,
 *                 SIGSEGV, SIGABRT) with RLIMIT_CORE at its hard limit: the
 *                 wait status has the core flag exactly when a core file
 *                 was written to the working directory; Renguin writes
 *                 none (section 6.3, an open item) and sets no flag
 *  logname        a LOG action of a process whose name has control bytes
 *                 and a backslash; renguin_test then finds the line in the
 *                 kernel log with them escaped (renguin.seccomp_log_name)
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#define LX_PR_GET_SECCOMP 21
#define LX_PR_SET_SECCOMP 22
#ifndef PR_SET_NO_NEW_PRIVS
#define PR_SET_NO_NEW_PRIVS 38
#define PR_GET_NO_NEW_PRIVS 39
#endif
#ifndef SYS_seccomp
#define SYS_seccomp 317
#endif

#define SET_MODE_FILTER 1
#define FLAG_TSYNC (1u << 0)
#define FLAG_TSYNC_ESRCH (1u << 4)

#define RET_KILL_PROCESS 0x80000000u
#define RET_TRAP 0x00030000u
#define RET_ERRNO 0x00050000u
#define RET_LOG 0x7ffc0000u
#define RET_ALLOW 0x7fff0000u

#define LD_W_ABS 0x20
#define JEQ_K 0x15
#define RET_K 0x06

#define NR_READ 0
#define NR_NANOSLEEP 35
#define NR_GETPPID 110
#define NR_RESTART_SYSCALL 219

#define REFUSED 77		// the errno the TSYNC filters give getppid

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
static const char* sSelf;


// #pragma mark - helpers


//! A raw system call with six arguments (no libc wrapper, no errno).
__asm__(
	".text\n"
	".globl rg_tsync_syscall6\n"
	"rg_tsync_syscall6:\n"
	"	mov %rdi, %rax\n"
	"	mov %rsi, %rdi\n"
	"	mov %rdx, %rsi\n"
	"	mov %rcx, %rdx\n"
	"	mov %r8, %r10\n"
	"	mov %r9, %r8\n"
	"	mov 8(%rsp), %r9\n"
	"	syscall\n"
	"	ret\n");
extern long rg_tsync_syscall6(uint64_t number, uint64_t a1, uint64_t a2,
	uint64_t a3, uint64_t a4, uint64_t a5, uint64_t a6);


static long
raw(uint64_t number)
{
	return rg_tsync_syscall6(number, 0, 0, 0, 0, 0, 0);
}


static long
getppid_raw(void)
{
	return raw(NR_GETPPID);
}


static long
call(long result)
{
	return result == -1 ? -errno : result;
}


static pid_t
tid(void)
{
	return (pid_t)syscall(SYS_gettid);
}


static long
install_flags(const struct insn* filter, unsigned length, unsigned flags)
{
	struct fprog program = { (uint16_t)length, (struct insn*)filter };
	return call(syscall(SYS_seccomp, SET_MODE_FILTER, flags, &program));
}


//! \a result for system call \a number, everything else allowed
static long
install_on(int number, uint32_t result, unsigned flags)
{
	struct insn filter[] = {
		S(LD_W_ABS, 0),
		J(JEQ_K, (uint32_t)number, 0, 1),
		S(RET_K, result),
		S(RET_K, RET_ALLOW),
	};
	return install_flags(filter, 4, flags);
}


static long
install_allow(unsigned flags)
{
	struct insn filter[] = { S(RET_K, RET_ALLOW) };
	return install_flags(filter, 1, flags);
}


static long
set_nnp(void)
{
	return call(syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0));
}


static long
get_nnp(void)
{
	return call(syscall(SYS_prctl, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0));
}


static long
get_seccomp(void)
{
	return call(syscall(SYS_prctl, LX_PR_GET_SECCOMP, 0, 0, 0, 0));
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


//! The line \a line in /proc/self/task/<thread>/status
static int
task_status_has(pid_t thread, const char* line)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/task/%d/status", (int)thread);
	return status_has(path, line);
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


//! Runs \a function in a fork()ed child without core files; its status.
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
	return wait_for(pid, 30);
}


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


//! In a child: one check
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


// #pragma mark - workers


/*!	A thread of the TSYNC tests: it says it is ready, waits (blocked in a
	read() of its pipe, or spinning without system calls), then makes the
	call TSYNC's filter refuses and records what it sees.
*/
struct worker {
	pthread_t	thread;
	int			pipe[2];
	int			spin;
	unsigned	own_filter;		// 1: installs a filter of its own first
	int			strict;			// enters strict mode first
	volatile pid_t tid;
	volatile int ready;
	volatile long ppid, nnp, mode;
};

static volatile int sSpinGo;


static void*
worker_run(void* argument)
{
	struct worker* w = (struct worker*)argument;
	w->tid = tid();
	if (w->own_filter && install_allow(0) != 0)
		w->tid = -1;
	if (w->strict) {
		if (syscall(SYS_prctl, LX_PR_SET_SECCOMP, 1, 0, 0, 0) != 0)
			w->tid = -1;
		w->ready = 1;
		char c;
		// read, write and exit only from here on
		rg_tsync_syscall6(NR_READ, (uint64_t)w->pipe[0], (uint64_t)&c, 1, 0,
			0, 0);
		rg_tsync_syscall6(60, 0, 0, 0, 0, 0, 0);
	}
	w->ready = 1;
	if (w->spin) {
		while (!sSpinGo)
			;
	} else {
		char c;
		if (read(w->pipe[0], &c, 1) != 1)
			return NULL;
	}
	w->ppid = getppid_raw();
	w->nnp = get_nnp();
	w->mode = get_seccomp();
	return NULL;
}


static int
start_worker(struct worker* w)
{
	memset((void*)w, 0, sizeof(*w));
	if (pipe(w->pipe) != 0)
		return -1;
	return 0;
}


static int
run_worker(struct worker* w)
{
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setstacksize(&attributes, 128 * 1024);
	int result = pthread_create(&w->thread, &attributes, worker_run, w);
	pthread_attr_destroy(&attributes);
	if (result != 0)
		return -1;
	while (!w->ready)
		sched_yield();
	return 0;
}


static void
release_worker(struct worker* w)
{
	if (w->spin)
		sSpinGo = 1;
	else if (write(w->pipe[1], "x", 1) != 1)
		fprintf(stderr, "FAIL %s: write to a worker\n", sPart);
}


static void
finish_worker(struct worker* w)
{
	release_worker(w);
	pthread_join(w->thread, NULL);
}


static void
expect_filtered(struct worker* w, const char* what)
{
	char text[96];
	snprintf(text, sizeof(text), "%s: getppid", what);
	cexpect(w->ppid, -REFUSED, text);
	snprintf(text, sizeof(text), "%s: no_new_privs", what);
	cexpect(w->nnp, 1, text);
	snprintf(text, sizeof(text), "%s: PR_GET_SECCOMP", what);
	cexpect(w->mode, 2, text);
}


// #pragma mark - tsync


static int
child_tsync(void* unused)
{
	(void)unused;
	struct worker workers[4];
	for (int i = 0; i < 4; i++) {
		if (start_worker(&workers[i]) != 0)
			return 50;
		workers[i].spin = i >= 2;
		if (run_worker(&workers[i]) != 0)
			return 51;
	}
	usleep(100000);		// the readers are blocked in read()

	cexpect(get_nnp(), 0, "no_new_privs before");
	cexpect(set_nnp(), 0, "PR_SET_NO_NEW_PRIVS (main thread only)");
	cexpect(install_on(NR_GETPPID, RET_ERRNO | REFUSED, FLAG_TSYNC), 0,
		"TSYNC install");
	cexpect(getppid_raw(), -REFUSED, "main thread: getppid");
	for (int i = 0; i < 4; i++) {
		char what[48];
		snprintf(what, sizeof(what), "thread %d: Seccomp: 2", i);
		cexpect(task_status_has(workers[i].tid, "Seccomp:\t2"), 1, what);
		snprintf(what, sizeof(what), "thread %d: Seccomp_filters: 1", i);
		cexpect(task_status_has(workers[i].tid, "Seccomp_filters:\t1"), 1,
			what);
		snprintf(what, sizeof(what), "thread %d: NoNewPrivs: 1", i);
		cexpect(task_status_has(workers[i].tid, "NoNewPrivs:\t1"), 1, what);
	}
	for (int i = 0; i < 4; i++)
		finish_worker(&workers[i]);
	cexpect(workers[0].ppid, -REFUSED, "blocked thread 0: getppid");
	expect_filtered(&workers[0], "blocked thread 0");
	expect_filtered(&workers[1], "blocked thread 1");
	expect_filtered(&workers[2], "spinning thread 2");
	expect_filtered(&workers[3], "spinning thread 3");
	return sChildFailures;
}


//! The threads share an older filter, or have an ancestor of the caller's
//! chain: they take the whole chain.
static int
child_tsync_shared(void* unused)
{
	(void)unused;
	struct worker shared, ancestor;
	if (set_nnp() != 0 || install_allow(0) != 0)
		return 50;
	if (start_worker(&shared) != 0 || run_worker(&shared) != 0)
		return 51;
	if (start_worker(&ancestor) != 0 || run_worker(&ancestor) != 0)
		return 52;
	// the caller's chain grows past what the threads have
	cexpect(install_allow(0), 0, "a second filter, main thread only");
	cexpect(task_status_has(shared.tid, "Seccomp_filters:\t1"), 1,
		"thread: one filter before");
	cexpect(install_on(NR_GETPPID, RET_ERRNO | REFUSED, FLAG_TSYNC), 0,
		"TSYNC over an ancestor");
	cexpect(task_status_has(shared.tid, "Seccomp_filters:\t3"), 1,
		"thread: the caller's three filters");
	cexpect(task_status_has(ancestor.tid, "Seccomp_filters:\t3"), 1,
		"second thread: the caller's three filters");
	// TSYNC again when all share the same chain
	cexpect(install_allow(FLAG_TSYNC), 0, "TSYNC over the same chain");
	cexpect(task_status_has(shared.tid, "Seccomp_filters:\t4"), 1,
		"thread: four filters");
	finish_worker(&shared);
	finish_worker(&ancestor);
	expect_filtered(&shared, "shared thread");
	expect_filtered(&ancestor, "ancestor thread");
	return sChildFailures;
}


/*!	A thread installs a filter of its own; TSYNC with \a flags then fails
	(its ID, or ESRCH) or, without TSYNC, installs for the caller alone.
*/
static int
diverged(unsigned flags)
{
	struct worker own, plain;
	if (set_nnp() != 0 || install_allow(0) != 0)
		return 50;
	if (start_worker(&plain) != 0 || run_worker(&plain) != 0)
		return 51;
	if (start_worker(&own) != 0)
		return 52;
	own.own_filter = 1;
	if (run_worker(&own) != 0 || own.tid <= 0)
		return 53;

	long result = install_on(NR_GETPPID, RET_ERRNO | REFUSED, flags);
	if ((flags & FLAG_TSYNC) == 0) {
		cexpect(result, 0, "TSYNC_ESRCH without TSYNC");
		cexpect(status_has("/proc/self/status", "Seccomp_filters:\t2"), 1,
			"main thread: installed");
		cexpect(task_status_has(plain.tid, "Seccomp_filters:\t1"), 1,
			"other thread: not synchronized");
	} else {
		cexpect(result, (flags & FLAG_TSYNC_ESRCH) != 0 ? -ESRCH : own.tid,
			"TSYNC with a diverged thread");
		cexpect(status_has("/proc/self/status", "Seccomp_filters:\t1"), 1,
			"main thread: nothing installed");
		cexpect(getppid_raw() > 0, 1, "main thread: getppid runs");
		cexpect(task_status_has(plain.tid, "Seccomp_filters:\t1"), 1,
			"other thread: unchanged");
		cexpect(task_status_has(own.tid, "Seccomp_filters:\t2"), 1,
			"diverged thread: unchanged");
	}
	finish_worker(&plain);
	finish_worker(&own);
	cexpect(plain.ppid > 0, 1, "other thread: getppid runs");
	cexpect(own.ppid > 0, 1, "diverged thread: getppid runs");
	return sChildFailures;
}


static int
child_diverged(void* argument)
{
	return diverged((unsigned)(uintptr_t)argument);
}


/*!	The diverged thread is the main thread: TSYNC from a second thread,
	made before the main thread's own filter, names it.
*/
static volatile long sMainResult;
static int sMainPipe[2];

static void*
tsync_from_thread(void* unused)
{
	(void)unused;
	char c;
	if (read(sMainPipe[0], &c, 1) != 1)
		return NULL;
	sMainResult = install_on(NR_GETPPID, RET_ERRNO | REFUSED, FLAG_TSYNC);
	return NULL;
}


static int
child_diverged_main(void* unused)
{
	(void)unused;
	if (set_nnp() != 0 || pipe(sMainPipe) != 0)
		return 50;
	pthread_t thread;
	if (pthread_create(&thread, NULL, tsync_from_thread, NULL) != 0)
		return 51;
	if (install_allow(0) != 0)
		return 52;
	if (write(sMainPipe[1], "x", 1) != 1)
		return 53;
	pthread_join(thread, NULL);
	cexpect(sMainResult, getpid(), "TSYNC names the main thread");
	cexpect(getppid_raw() > 0, 1, "main thread: getppid runs");
	return sChildFailures;
}


static int
child_strict(void* argument)
{
	unsigned flags = (unsigned)(uintptr_t)argument;
	struct worker strict;
	if (set_nnp() != 0 || start_worker(&strict) != 0)
		return 50;
	strict.strict = 1;
	if (run_worker(&strict) != 0 || strict.tid <= 0)
		return 51;
	usleep(50000);
	cexpect(install_on(NR_GETPPID, RET_ERRNO | REFUSED, flags),
		(flags & FLAG_TSYNC_ESRCH) != 0 ? -ESRCH : strict.tid,
		"TSYNC with a thread in strict mode");
	cexpect(get_seccomp(), 0, "main thread: nothing installed");
	release_worker(&strict);
	pthread_join(strict.thread, NULL);
	return sChildFailures;
}


// #pragma mark - tsync_create


#define CREATE_MAX 160

static volatile int sCreateStop;
static volatile int sCreated;
static pthread_t sKids[CREATE_MAX];
static volatile long sKidResults[CREATE_MAX];
static int sKidPipe[2];


static void*
kid_run(void* argument)
{
	long* result = (long*)argument;
	char c;
	if (read(sKidPipe[0], &c, 1) != 1)
		return NULL;
	*result = getppid_raw();
	return NULL;
}


static void*
creator_run(void* unused)
{
	(void)unused;
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setstacksize(&attributes, 64 * 1024);
	int count = 0;
	while (count < CREATE_MAX && (!sCreateStop || count < 8)) {
		sKidResults[count] = 0;
		if (pthread_create(&sKids[count], &attributes, kid_run,
				(void*)&sKidResults[count]) != 0) {
			break;
		}
		count++;
		sCreated = count;
	}
	pthread_attr_destroy(&attributes);
	return NULL;
}


static int
child_tsync_create(void* unused)
{
	(void)unused;
	if (pipe(sKidPipe) != 0)
		return 50;
	pthread_t creator;
	if (pthread_create(&creator, NULL, creator_run, NULL) != 0)
		return 51;
	while (sCreated < 4)
		sched_yield();
	// TSYNC while the creator is making threads
	cexpect(set_nnp(), 0, "PR_SET_NO_NEW_PRIVS");
	cexpect(install_on(NR_GETPPID, RET_ERRNO | REFUSED, FLAG_TSYNC), 0,
		"TSYNC while threads are made");
	sCreateStop = 1;
	pthread_join(creator, NULL);
	int count = sCreated;
	cexpect(count >= 8, 1, "threads made");
	for (int i = 0; i < count; i++) {
		if (write(sKidPipe[1], "x", 1) != 1)
			return 52;
	}
	int filtered = 0;
	for (int i = 0; i < count; i++) {
		pthread_join(sKids[i], NULL);
		if (sKidResults[i] == -REFUSED)
			filtered++;
		else {
			fprintf(stderr, "FAIL %s: thread %d of %d: getppid gave %ld\n",
				sPart, i, count, sKidResults[i]);
		}
	}
	cexpect(filtered, count, "threads with the filter");
	return sChildFailures;
}


// #pragma mark - tsync_sandbox


#define SANDBOX_THREADS 16

static struct worker sSandboxWorkers[SANDBOX_THREADS];
static volatile long sSandboxResult = 1;


static void*
sandbox_run(void* unused)
{
	(void)unused;
	// Chromium's SandboxBPF::StartSandbox(): no_new_privs on this thread,
	// then the policy with TSYNC for the whole process
	if (set_nnp() != 0) {
		sSandboxResult = -1000;
		return NULL;
	}
	sSandboxResult = install_on(NR_GETPPID, RET_ERRNO | REFUSED, FLAG_TSYNC);
	return NULL;
}


static int
sandbox(int rawFork)
{
	for (int i = 0; i < SANDBOX_THREADS; i++) {
		if (start_worker(&sSandboxWorkers[i]) != 0
			|| run_worker(&sSandboxWorkers[i]) != 0) {
			return 50;
		}
	}
	pthread_t sandboxThread;
	if (pthread_create(&sandboxThread, NULL, sandbox_run, NULL) != 0)
		return 51;
	pthread_join(sandboxThread, NULL);
	cexpect(sSandboxResult, 0, "TSYNC from a second thread");
	cexpect(getppid_raw(), -REFUSED, "main thread: getppid");
	cexpect(get_nnp(), 1, "main thread: no_new_privs");
	cexpect(get_seccomp(), 2, "main thread: PR_GET_SECCOMP");
	cexpect(status_has("/proc/self/status", "Seccomp_filters:\t1"), 1,
		"main thread: Seccomp_filters: 1");
	(void)rawFork;
	for (int i = 0; i < SANDBOX_THREADS; i++)
		finish_worker(&sSandboxWorkers[i]);
	int filtered = 0;
	for (int i = 0; i < SANDBOX_THREADS; i++) {
		if (sSandboxWorkers[i].ppid == -REFUSED
			&& sSandboxWorkers[i].nnp == 1) {
			filtered++;
		}
	}
	cexpect(filtered, SANDBOX_THREADS, "threads with the filter");
	return sChildFailures;
}


static int
child_sandbox(void* unused)
{
	(void)unused;
	return sandbox(0);
}


/*!	A raw fork(): no CLONE_CHILD_CLEARTID, so Renguin makes no thread data
	for the child's main thread when it starts; nothing it calls before the
	TSYNC makes any (pthread_create() makes the new threads' data only).
*/
static int
child_nodata(void* unused)
{
	(void)unused;
	pid_t pid = (pid_t)syscall(SYS_fork);
	if (pid < 0)
		return 60;
	if (pid == 0)
		_exit(sandbox(1));
	int status = wait_for(pid, 20);
	if (status == -1)
		return 61;
	if (!WIFEXITED(status))
		return 62;
	return WEXITSTATUS(status);
}


// #pragma mark - trap_restart


static volatile int sSigsys, sUsr1;
static volatile long sSigsysCall;
static volatile pid_t sTrapThread;


static void
on_sigsys(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	ucontext_t* uc = (ucontext_t*)context;
	sSigsysCall = info->si_syscall;
	uc->uc_mcontext.gregs[REG_RAX] = 777;
	sSigsys++;
}


static void
on_usr1_install(int signal)
{
	(void)signal;
	if (sUsr1++ == 0)
		install_on(NR_READ, RET_TRAP | 7, 0);
}


static void*
send_usr1_later(void* unused)
{
	(void)unused;
	usleep(200000);
	syscall(SYS_tgkill, getpid(), sTrapThread, SIGUSR1);
	return NULL;
}


static int
child_trap_restart(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	memset(&action, 0, sizeof(action));
	action.sa_handler = on_usr1_install;
	action.sa_flags = SA_RESTART;
	sigaction(SIGUSR1, &action, NULL);
	if (set_nnp() != 0)
		return 50;
	int fds[2];
	if (pipe(fds) != 0)
		return 51;
	sTrapThread = tid();
	pthread_t thread;
	if (pthread_create(&thread, NULL, send_usr1_later, NULL) != 0)
		return 52;
	char c;
	long result = rg_tsync_syscall6(NR_READ, (uint64_t)fds[0], (uint64_t)&c,
		1, 0, 0, 0);
	pthread_join(thread, NULL);
	cexpect(sUsr1, 1, "SIGUSR1 handled");
	cexpect(sSigsys, 1, "SIGSYS from the restarted read");
	cexpect(sSigsysCall, NR_READ, "si_syscall");
	cexpect(result, 777, "the read's result (the SIGSYS handler's rax)");
	return sChildFailures;
}


// #pragma mark - restart_block


struct restart_request {
	int tsync;		// 0: the filter refuses restart_syscall from the start;
					// 1: a thread refuses nanosleep with TSYNC mid-sleep
};


static void*
refuse_nanosleep_later(void* unused)
{
	(void)unused;
	usleep(150000);
	if (install_on(NR_NANOSLEEP, RET_ERRNO | 98, FLAG_TSYNC) != 0)
		_exit(70);
	return NULL;
}


static int
child_restart_block(void* argument)
{
	const struct restart_request* request
		= (const struct restart_request*)argument;
	if (set_nnp() != 0)
		return 50;
	pthread_t thread;
	if (request->tsync) {
		if (pthread_create(&thread, NULL, refuse_nanosleep_later, NULL) != 0)
			return 51;
	} else if (install_on(NR_RESTART_SYSCALL, RET_ERRNO | 99, 0) != 0)
		return 52;
	struct timespec sleep = { 1, 200000000 };
	long result = rg_tsync_syscall6(NR_NANOSLEEP, (uint64_t)&sleep, 0, 0, 0,
		0, 0);
	if (result == 0)
		return 0;
	if (result == -98 || result == -99)
		return (int)-result;
	fprintf(stderr, "restart_block: nanosleep gave %ld\n", result);
	return 1;
}


//! Stops and continues the child in the middle of its nanosleep().
static int
stopped_child(int (*function)(void* argument), void* argument)
{
	fflush(stdout);
	fflush(stderr);
	pid_t pid = fork();
	if (pid < 0)
		exit(1);
	if (pid == 0) {
		struct rlimit noCore = { 0, 0 };
		setrlimit(RLIMIT_CORE, &noCore);
		_exit(function(argument));
	}
	usleep(400000);
	kill(pid, SIGSTOP);
	usleep(200000);
	kill(pid, SIGCONT);
	return wait_for(pid, 20);
}


// #pragma mark - trap_handler


static void
on_sigsys_call_again(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	(void)info;
	(void)context;
	sSigsys++;
	getppid_raw();		// TRAP again, with SIGSYS blocked: the end
	_exit(52);
}


static int
child_trap_in_handler(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys_call_again;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	if (set_nnp() != 0 || install_on(NR_GETPPID, RET_TRAP, 0) != 0)
		return 50;
	getppid_raw();
	return 51;
}


static void
on_sigsys_mark(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	(void)info;
	(void)context;
	_exit(53);		// must not run
}


//! a handler, and SIGSYS blocked with sigprocmask()
static int
child_trap_handler_blocked(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys_mark;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGSYS);
	sigprocmask(SIG_BLOCK, &set, NULL);
	if (set_nnp() != 0 || install_on(NR_GETPPID, RET_TRAP, 0) != 0)
		return 50;
	getppid_raw();
	return 51;
}


static void
on_usr1_call(int signal)
{
	(void)signal;
	getppid_raw();		// TRAP, with SIGSYS in this handler's sa_mask
	_exit(54);
}


//! the call in a SIGUSR1 handler whose sa_mask blocks SIGSYS
static int
child_trap_in_masked_handler(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys_mark;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	memset(&action, 0, sizeof(action));
	action.sa_handler = on_usr1_call;
	sigemptyset(&action.sa_mask);
	sigaddset(&action.sa_mask, SIGSYS);
	sigaction(SIGUSR1, &action, NULL);
	if (set_nnp() != 0 || install_on(NR_GETPPID, RET_TRAP, 0) != 0)
		return 50;
	raise(SIGUSR1);
	return 51;
}


static void*
ignored_thread(void* unused)
{
	(void)unused;
	if (install_on(NR_GETPPID, RET_TRAP, 0) != 0)
		_exit(50);
	getppid_raw();
	_exit(55);		// must not be reached
	return NULL;
}


//! SIGSYS ignored, the TRAP in a second thread: the whole process ends
static int
child_trap_ignored_thread(void* unused)
{
	(void)unused;
	signal(SIGSYS, SIG_IGN);
	if (set_nnp() != 0)
		return 50;
	pthread_t thread;
	if (pthread_create(&thread, NULL, ignored_thread, NULL) != 0)
		return 51;
	pthread_join(thread, NULL);
	return 56;
}


// #pragma mark - defer


/*!	Haiku's user area (the kernel's user_thread blocks, one per thread, 64
	bytes each, defer_signals at offset 16) from /proc/self/maps. Returns
	its bounds, or 0 when there is none (Linux).
*/
static int
find_user_area(uintptr_t* _start, uintptr_t* _end)
{
	FILE* maps = fopen("/proc/self/maps", "r");
	if (maps == NULL)
		return 0;
	char line[512];
	int found = 0;
	while (fgets(line, sizeof(line), maps) != NULL) {
		if (strstr(line, "user area") == NULL)
			continue;
		unsigned long start, end;
		if (sscanf(line, "%lx-%lx", &start, &end) == 2) {
			*_start = start;
			*_end = end;
			found = 1;
			break;
		}
	}
	fclose(maps);
	return found;
}


static void
set_deferred(uintptr_t start, uintptr_t end, int32_t value)
{
	for (uintptr_t slot = start; slot + 64 <= end; slot += 64)
		*(volatile int32_t*)(slot + 16) = value;
}


static void
on_sigsys_count(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	(void)info;
	ucontext_t* uc = (ucontext_t*)context;
	uc->uc_mcontext.gregs[REG_RAX] = 4242;
	sSigsys++;
}


//! exec'ed: the main thread's user_thread is the area's first (or only)
static int
defer_probe(int blocked)
{
	uintptr_t start, end;
	if (!find_user_area(&start, &end))
		return 100;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_sigsys_count;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGSYS, &action, NULL);
	if (blocked) {
		sigset_t set;
		sigemptyset(&set);
		sigaddset(&set, SIGSYS);
		sigprocmask(SIG_BLOCK, &set, NULL);
	}
	if (set_nnp() != 0 || install_on(NR_GETPPID, RET_TRAP, 0) != 0)
		return 20;
	set_deferred(start, end, 1);
	long result = getppid_raw();
	int handled = sSigsys;
	set_deferred(start, end, 0);
	if (blocked)
		return 21;		// must not be reached
	if (handled != 1)
		return 22;
	if (result != 4242)
		return 23;
	return 0;
}


static int
child_defer(void* argument)
{
	char* arguments[] = { (char*)sSelf, (char*)argument, NULL };
	execv(sSelf, arguments);
	return 60;
}


// #pragma mark - core


static char sCoreDir[64];


static int
core_files(const char* directory)
{
	DIR* dir = opendir(directory);
	if (dir == NULL)
		return -1;
	int count = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strncmp(entry->d_name, "core", 4) == 0)
			count++;
	}
	closedir(dir);
	return count;
}


static void
remove_core_files(const char* directory)
{
	DIR* dir = opendir(directory);
	if (dir == NULL)
		return;
	struct dirent* entry;
	char path[384];
	while ((entry = readdir(dir)) != NULL) {
		if (entry->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "%s/%s", directory, entry->d_name);
		unlink(path);
	}
	closedir(dir);
}


enum { CORE_KILL_PROCESS, CORE_SEGV, CORE_ABORT };

static volatile int* volatile sNowhere = NULL;


//! A confined child with RLIMIT_CORE at its hard limit, in the core
//! directory, that ends by a core-dumping signal.
static int
core_child(int how)
{
	struct rlimit limit;
	if (getrlimit(RLIMIT_CORE, &limit) != 0)
		return 40;
	limit.rlim_cur = limit.rlim_max;
	if (setrlimit(RLIMIT_CORE, &limit) != 0)
		return 41;
	if (chdir(sCoreDir) != 0)
		return 42;
	if (set_nnp() != 0)
		return 43;
	switch (how) {
		case CORE_KILL_PROCESS:
			if (install_on(NR_GETPPID, RET_KILL_PROCESS, 0) != 0)
				return 44;
			getppid_raw();
			break;
		case CORE_SEGV:
			*sNowhere = 1;
			break;
		case CORE_ABORT:
			abort();
	}
	return 45;
}


static void
expect_core(int how, int signal, const char* what)
{
	fflush(stdout);
	fflush(stderr);
	pid_t pid = fork();
	if (pid < 0)
		exit(1);
	if (pid == 0)
		_exit(core_child(how));
	int status = wait_for(pid, 30);
	expect_signal(status, signal, what);
	int files = core_files(sCoreDir);
	if (status > 0 && WIFSIGNALED(status) && !sHost) {
		// Renguin: no core is written yet (section 6.3), so no flag
		if (WCOREDUMP(status) || files != 0) {
			fprintf(stderr, "FAIL %s: %s: core flag %d, %d core files\n",
				sPart, what, WCOREDUMP(status) ? 1 : 0, files);
			sPartFailures++;
		}
	} else if (status > 0 && WIFSIGNALED(status) && files > 0
		&& !WCOREDUMP(status)) {
		// Linux: a core file in the directory comes with the flag (the
		// flag alone may mean a core_pattern pipe, systemd-coredump)
		fprintf(stderr, "FAIL %s: %s: a core file but no core flag\n", sPart,
			what);
		sPartFailures++;
	}
	remove_core_files(sCoreDir);
}


// #pragma mark - logname


//! A copy of this program at \a path
static int
copy_self(const char* path)
{
	int in = open(sSelf, O_RDONLY);
	if (in < 0)
		return -1;
	int out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	if (out < 0) {
		close(in);
		return -1;
	}
	char buffer[65536];
	ssize_t length;
	int result = 0;
	while ((length = read(in, buffer, sizeof(buffer))) > 0) {
		if (write(out, buffer, length) != length) {
			result = -1;
			break;
		}
	}
	close(in);
	close(out);
	return result;
}


// the program's name in logname: ESC, a backslash and \x01 among it
static const char kLogName[] = "rg-\x1b[7m-\\-\x01";


static int
logname_probe(void)
{
	// a window of the kernel's rate limit (10 lines in 5 seconds) of its
	// own, after the earlier parts' kills
	sleep(6);
	if (set_nnp() != 0 || install_on(NR_GETPPID, RET_LOG, 0) != 0)
		return 30;
	if (getppid_raw() <= 0)
		return 31;
	return 0;
}


static int
child_logname(void* unused)
{
	(void)unused;
	char directory[] = "/tmp/rg-logname.XXXXXX";
	if (mkdtemp(directory) == NULL)
		return 60;
	char path[128];
	snprintf(path, sizeof(path), "%s/%s", directory, kLogName);
	if (copy_self(path) != 0)
		return 61;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		char* arguments[] = { path, (char*)"--logname-probe", NULL };
		execv(path, arguments);
		_exit(62);
	}
	int status = wait_for(pid, 20);
	unlink(path);
	rmdir(directory);
	if (status == -1 || !WIFEXITED(status))
		return 63;
	return WEXITSTATUS(status);
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	sSelf = argv[0];
	if (argc > 1 && strcmp(argv[1], "--defer-probe") == 0)
		return defer_probe(0);
	if (argc > 1 && strcmp(argv[1], "--defer-blocked-probe") == 0)
		return defer_probe(1);
	if (argc > 1 && strcmp(argv[1], "--logname-probe") == 0)
		return logname_probe();
	if (argc > 1 && strcmp(argv[1], "--host") == 0)
		sHost = 1;

	// absolute, for the exec of a copy from another directory
	static char self[1024];
	if (sSelf[0] != '/') {
		if (getcwd(self, sizeof(self) - 64) == NULL)
			return 2;
		strncat(self, "/", sizeof(self) - strlen(self) - 1);
		strncat(self, sSelf, sizeof(self) - strlen(self) - 1);
		sSelf = self;
	}

	int status;

	begin_part("tsync");
	expect_exit(in_child(child_tsync, NULL), 0, "the checks");
	end_part();

	begin_part("tsync_shared");
	expect_exit(in_child(child_tsync_shared, NULL), 0, "the checks");
	end_part();

	begin_part("tsync_diverged");
	expect_exit(in_child(child_diverged, (void*)(uintptr_t)FLAG_TSYNC), 0,
		"a thread with its own filter");
	expect_exit(in_child(child_diverged_main, NULL), 0,
		"the main thread with its own filter");
	end_part();

	begin_part("tsync_esrch");
	expect_exit(in_child(child_diverged,
		(void*)(uintptr_t)(FLAG_TSYNC | FLAG_TSYNC_ESRCH)), 0,
		"TSYNC | TSYNC_ESRCH");
	expect_exit(in_child(child_diverged, (void*)(uintptr_t)FLAG_TSYNC_ESRCH),
		0, "TSYNC_ESRCH alone");
	end_part();

	begin_part("tsync_strict");
	expect_exit(in_child(child_strict, (void*)(uintptr_t)FLAG_TSYNC), 0,
		"TSYNC");
	expect_exit(in_child(child_strict,
		(void*)(uintptr_t)(FLAG_TSYNC | FLAG_TSYNC_ESRCH)), 0,
		"TSYNC | TSYNC_ESRCH");
	end_part();

	begin_part("tsync_create");
	expect_exit(in_child(child_tsync_create, NULL), 0, "the checks");
	end_part();

	begin_part("tsync_sandbox");
	expect_exit(in_child(child_sandbox, NULL), 0, "the checks");
	end_part();

	begin_part("tsync_nodata");
	expect_exit(in_child(child_nodata, NULL), 0, "the checks");
	end_part();

	begin_part("trap_restart");
	expect_exit(in_child(child_trap_restart, NULL), 0, "the checks");
	end_part();

	begin_part("restart_block");
	// Linux restarts the sleep as restart_syscall (219); Renguin with the
	// original number (section 6.1, a deviation)
	struct restart_request refuse219 = { 0 };
	expect_exit(stopped_child(child_restart_block, &refuse219),
		sHost ? 99 : 0, "a filter that refuses restart_syscall");
	struct restart_request refuseSleep = { 1 };
	expect_exit(stopped_child(child_restart_block, &refuseSleep),
		sHost ? 0 : 98, "a filter that refuses nanosleep, set mid-sleep");
	end_part();

	begin_part("trap_handler");
	expect_signal(in_child(child_trap_in_handler, NULL), SIGSYS,
		"a forbidden call in the SIGSYS handler");
	expect_signal(in_child(child_trap_handler_blocked, NULL), SIGSYS,
		"a handler, SIGSYS blocked");
	expect_signal(in_child(child_trap_in_masked_handler, NULL), SIGSYS,
		"SIGSYS in the calling handler's sa_mask");
	expect_signal(in_child(child_trap_ignored_thread, NULL), SIGSYS,
		"SIGSYS ignored, a second thread");
	end_part();

	begin_part("defer");
	status = in_child(child_defer, (void*)"--defer-probe");
	if (!(sHost && WIFEXITED(status) && WEXITSTATUS(status) == 100))
		expect_exit(status, 0, "SIGSYS delivered at once");
	status = in_child(child_defer, (void*)"--defer-blocked-probe");
	if (!(sHost && WIFEXITED(status) && WEXITSTATUS(status) == 100))
		expect_signal(status, SIGSYS, "SIGSYS blocked: the end");
	end_part();

	begin_part("core");
	strcpy(sCoreDir, "/tmp/rg-core.XXXXXX");
	if (mkdtemp(sCoreDir) == NULL) {
		fprintf(stderr, "FAIL core: mkdtemp\n");
		sPartFailures++;
	} else {
		expect_core(CORE_KILL_PROCESS, SIGSYS, "KILL_PROCESS");
		expect_core(CORE_SEGV, SIGSEGV, "SIGSEGV");
		expect_core(CORE_ABORT, SIGABRT, "SIGABRT");
		rmdir(sCoreDir);
	}
	end_part();

	begin_part("logname");
	expect_exit(in_child(child_logname, NULL), 0, "the LOG call");
	end_part();

	if (sFailures != 0)
		return 1;
	printf("ok\n");
	return 0;
}
