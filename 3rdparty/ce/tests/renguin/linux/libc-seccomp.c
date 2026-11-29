/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * seccomp part R1a (batch 17, with R1b's filter_mode; docs/design/renguin-security-model.md
 * sections 3.1, 3.2, 3.4, 6.2 and 6.3): no_new_privs, strict mode, the
 * seccomp() entry, the call number's low 32 bits, the exec rule for native
 * programs and a single step. Static glibc program. One line per part, then
 * "ok"; each part runs in its own fork()ed child unless it says otherwise,
 * so the main program stays unconfined.
 *
 *  nnp_args      PR_SET_NO_NEW_PRIVS with a value other than 1, or a
 *                non-zero unused argument, fails with EINVAL, and so does
 *                PR_GET_NO_NEW_PRIVS with a non-zero argument; the flag is
 *                still clear afterwards
 *  nnp_sticky    PR_SET_NO_NEW_PRIVS sets it, a second set succeeds, it
 *                stays set; /proc/self/status says "NoNewPrivs:\t1" and
 *                "Seccomp:\t0"
 *  nnp_thread    the flag is per thread: a thread made before the set does
 *                not have it (PR_GET_NO_NEW_PRIVS, its
 *                /proc/thread-self/status and /proc/self/task/<tid>/status
 *                say 0), a thread made after it has it
 *  nnp_fork      a fork()ed child of a thread with the flag has it
 *  nnp_exec      a program exec()ed (/proc/self/exe) by a thread with the
 *                flag has it, and so does its status line
 *  native_plain  without the flag, exec of Haiku's native
 *                /boot/system/bin/true works (exit 0)
 *  native_nnp    with the flag, the same exec fails with EACCES: a native
 *                program would run outside Renguin
 *  native_script with the flag, a "#!" script whose interpreter is native
 *                fails with EACCES; without it, it runs; a script whose
 *                interpreter is this (Linux) program still runs with it
 *  native_fd     with the flag, exec of the native program by
 *                /proc/self/fd/<n> (what glibc's fexecve() falls back to)
 *                and of a memfd holding it fail: EACCES, or ENOENT, which
 *                Renguin answers for any exec by descriptor today (it cannot
 *                name a regular file from its descriptor, so /proc/self/fd/<n>
 *                is "anon_inode:[...]"; execveat is not implemented). Either
 *                way the native program never starts
 *  noexec        a file that is neither ELF nor "#!" (a shell script without
 *                the line) fails with ENOEXEC with and without the flag, so
 *                shells run it themselves; only a native ELF gets EACCES
 *  native_race   (review of PR 76) a confined child execs a name that a
 *                second thread keeps renaming between a Linux ELF (what
 *                execve()'s own check sees), an empty file (what the
 *                kernel's probe read sees) and a copy of Haiku's native
 *                sh (what the native runtime_loader would open by name),
 *                for 3 s; the native sh would write a marker file, which
 *                must never appear
 *  strict_args   seccomp(SECCOMP_SET_MODE_STRICT) with flags or an argument,
 *                an unknown operation and PR_SET_SECCOMP with an unknown
 *                mode fail with EINVAL; PR_GET_SECCOMP is 0
 *  strict_allowed in strict mode, read, write, rt_sigreturn (a SIGALRM
 *                handler returns) and exit work: the parent sees the exit
 *                status and what was written
 *  strict_kill   in strict mode getpid, exit_group, execve and
 *                PR_GET_SECCOMP kill the thread: the parent sees SIGKILL
 *                (prctl(PR_SET_SECCOMP, 1) and seccomp() both enter it)
 *  strict_thread strict mode is per thread: a second thread enters it, its
 *                /proc/self/task/<tid>/status says "Seccomp:\t1" while the
 *                main thread's says 0; its getpid ends it alone, and the
 *                main thread joins it and goes on
 *  filter_mode   (R1b; it was filter_einval) without no_new_privs and
 *                with the capabilities dropped, seccomp(SECCOMP_SET_MODE_
 *                FILTER) and PR_SET_SECCOMP with SECCOMP_MODE_FILTER fail
 *                with EACCES; with no_new_privs both install the filter and
 *                PR_GET_SECCOMP is 2; SECCOMP_GET_ACTION_AVAIL and
 *                SECCOMP_GET_NOTIF_SIZES answer. libc-seccomp-filter tests
 *                the filter mode itself
 *  high_bits     a call number with junk in the upper half of rax runs the
 *                call its low 32 bits name (0x100000027 and
 *                0xffffffff00000027 are getpid), as Linux's
 *                do_syscall_64(regs, int nr); 0x40000027 (x32) and -1 are
 *                ENOSYS
 *  trap_flag     a single step the program asked for itself (TF set with
 *                popf) is a SIGTRAP with si_code TRAP_TRACE that its handler
 *                gets; without a handler the program ends by SIGTRAP (it used
 *                to start Haiku's debug_server, section 6.3)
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
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#ifndef PR_SET_NO_NEW_PRIVS
#define PR_SET_NO_NEW_PRIVS 38
#define PR_GET_NO_NEW_PRIVS 39
#endif
#define LX_PR_GET_SECCOMP 21
#define LX_PR_SET_SECCOMP 22
#define LX_SECCOMP_MODE_STRICT 1
#define LX_SECCOMP_MODE_FILTER 2
#define LX_SECCOMP_SET_MODE_STRICT 0
#define LX_SECCOMP_SET_MODE_FILTER 1
#define LX_SECCOMP_GET_ACTION_AVAIL 2
#define LX_SECCOMP_GET_NOTIF_SIZES 3
#ifndef SYS_seccomp
#define SYS_seccomp 317
#endif

static const char* kNative = "/boot/system/bin/true";

extern char** environ;


static void
fail(const char* part, const char* detail)
{
	printf("FAIL %s: %s (errno %s)\n", part, detail, strerror(errno));
	exit(1);
}


static long
nnp(void)
{
	return syscall(SYS_prctl, PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
}


static long
set_nnp(void)
{
	return syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0);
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


/*!	Waits for \a pid for at most \a seconds; kills it after that. Returns
	the wait status, or -1 on a timeout.
*/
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
in_child_for(int (*function)(void* argument), void* argument, int seconds)
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid < 0)
		fail("fork", "fork()");
	if (pid == 0)
		_exit(function(argument));
	return wait_for(pid, seconds);
}


static int
in_child(int (*function)(void* argument), void* argument)
{
	return in_child_for(function, argument, 10);
}


/*!	The checks go on after a failure, so that a run on code without a
	rule shows every part that needs it: a part prints its name if all its
	checks passed and "FAIL <part>" otherwise (short, so that the whole
	list fits in renguin_test's report), each failed check's detail goes to
	standard error, and "ok" comes only if every part passed.
*/
static int sFailures;
static int sPartFailures;


static void
begin_part(void)
{
	sPartFailures = 0;
}


static void
end_part(const char* part)
{
	if (sPartFailures == 0)
		printf("%s\n", part);
	else
		printf("FAIL %s\n", part);
	sFailures += sPartFailures;
}


static void
expect_exit(const char* part, int status, int code, const char* what)
{
	if (status == -1) {
		fprintf(stderr, "FAIL %s: %s: the child did not end in time\n", part, what);
		sPartFailures++;
	} else if (!WIFEXITED(status) || WEXITSTATUS(status) != code) {
		fprintf(stderr, "FAIL %s: %s: status %#x, want exit %d\n", part, what, status,
			code);
		sPartFailures++;
	}
}


static void
expect_signal(const char* part, int status, int signal, const char* what)
{
	if (status == -1) {
		fprintf(stderr, "FAIL %s: %s: the child did not end in time\n", part, what);
		sPartFailures++;
	} else if (!WIFSIGNALED(status) || WTERMSIG(status) != signal) {
		fprintf(stderr, "FAIL %s: %s: status %#x, want signal %d\n", part, what,
			status, signal);
		sPartFailures++;
	}
}


static void
expect_value(const char* part, long result, long want, const char* what)
{
	if (result != want) {
		fprintf(stderr, "FAIL %s: %s gave %ld, want %ld\n", part, what, result, want);
		sPartFailures++;
	}
}


// #pragma mark - no_new_privs


static int
child_nnp_args(void* unused)
{
	(void)unused;
	errno = 0;
	if (syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 0, 0, 0, 0) != -1
		|| errno != EINVAL)
		return 2;
	errno = 0;
	if (syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 2, 0, 0, 0) != -1
		|| errno != EINVAL)
		return 3;
	errno = 0;
	if (syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 1, 1, 0, 0) != -1
		|| errno != EINVAL)
		return 4;
	errno = 0;
	if (syscall(SYS_prctl, PR_SET_NO_NEW_PRIVS, 1, 0, 0, 1) != -1
		|| errno != EINVAL)
		return 5;
	errno = 0;
	if (syscall(SYS_prctl, PR_GET_NO_NEW_PRIVS, 1, 0, 0, 0) != -1
		|| errno != EINVAL)
		return 6;
	if (nnp() != 0)
		return 7;
	return 0;
}


static int
child_nnp_sticky(void* unused)
{
	(void)unused;
	if (nnp() != 0)
		return 2;
	if (!status_has("/proc/self/status", "NoNewPrivs:\t0"))
		return 3;
	if (set_nnp() != 0)
		return 4;
	if (nnp() != 1)
		return 5;
	if (set_nnp() != 0 || nnp() != 1)
		return 6;
	if (!status_has("/proc/self/status", "NoNewPrivs:\t1"))
		return 7;
	if (!status_has("/proc/self/status", "Seccomp:\t0"))
		return 8;
	if (!status_has("/proc/self/status", "Seccomp_filters:\t0"))
		return 9;
	return 0;
}


static volatile int sGo;
static volatile int sReady;
static volatile pid_t sThreadId;


static void*
early_thread(void* unused)
{
	(void)unused;
	sThreadId = syscall(SYS_gettid);
	sReady = 1;
	while (!sGo)
		usleep(1000);
	long result = nnp();
	if (result != 0)
		return (void*)(intptr_t)2;
	if (!status_has("/proc/thread-self/status", "NoNewPrivs:\t0"))
		return (void*)(intptr_t)3;
	return (void*)(intptr_t)0;
}


static void*
late_thread(void* unused)
{
	(void)unused;
	if (nnp() != 1)
		return (void*)(intptr_t)4;
	if (!status_has("/proc/thread-self/status", "NoNewPrivs:\t1"))
		return (void*)(intptr_t)5;
	return (void*)(intptr_t)0;
}


static int
child_nnp_thread(void* unused)
{
	(void)unused;
	pthread_t early;
	sGo = 0;
	sReady = 0;
	if (pthread_create(&early, NULL, early_thread, NULL) != 0)
		return 10;
	while (!sReady)
		usleep(1000);
	if (set_nnp() != 0 || nnp() != 1)
		return 11;
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/task/%d/status", (int)sThreadId);
	if (!status_has(path, "NoNewPrivs:\t0"))
		return 12;
	if (!status_has("/proc/self/status", "NoNewPrivs:\t1"))
		return 13;
	sGo = 1;
	void* result;
	pthread_join(early, &result);
	if (result != NULL)
		return (int)(intptr_t)result;

	pthread_t late;
	if (pthread_create(&late, NULL, late_thread, NULL) != 0)
		return 14;
	pthread_join(late, &result);
	return (int)(intptr_t)result;
}


static int
child_nnp_fork(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 2;
	pid_t pid = fork();
	if (pid == 0)
		_exit(nnp() == 1 ? 0 : 3);
	int status;
	if (waitpid(pid, &status, 0) != pid || !WIFEXITED(status))
		return 4;
	return WEXITSTATUS(status);
}


static int
child_nnp_exec(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 2;
	char* args[] = { (char*)"libc-seccomp", (char*)"--probe-nnp", NULL };
	execv("/proc/self/exe", args);
	return 3;
}


// #pragma mark - native programs


struct exec_request {
	const char*	path;
	int			set_flag;
};


//! exec of request->path: 10 if it failed with EACCES, 100 + errno for
//! another error
static int
child_exec(void* argument)
{
	struct exec_request* request = (struct exec_request*)argument;
	if (request->set_flag && set_nnp() != 0)
		return 12;
	char* args[] = { (char*)request->path, NULL };
	execv(request->path, args);
	return errno == EACCES ? 10 : 100 + (errno & 0x7f);
}


static void
write_script(const char* path, const char* text)
{
	unlink(path);
	int fd = open(path, O_CREAT | O_TRUNC | O_WRONLY, 0755);
	if (fd < 0 || write(fd, text, strlen(text)) != (ssize_t)strlen(text))
		fail("native_script", path);
	close(fd);
	chmod(path, 0755);
}


static int
child_exec_fd(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 12;
	int fd = open(kNative, O_RDONLY);
	if (fd < 0)
		return 13;
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
	char* args[] = { (char*)kNative, NULL };
	execv(path, args);
	return errno == EACCES ? 10 : 100 + (errno & 0x7f);
}


static int
child_exec_memfd(void* unused)
{
	(void)unused;
	int memfd = syscall(SYS_memfd_create, "native", 0);
	if (memfd < 0)
		return 14;
	int fd = open(kNative, O_RDONLY);
	if (fd < 0)
		return 13;
	char buffer[65536];
	ssize_t length;
	while ((length = read(fd, buffer, sizeof(buffer))) > 0) {
		if (write(memfd, buffer, length) != length)
			return 15;
	}
	close(fd);
	if (set_nnp() != 0)
		return 12;
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/fd/%d", memfd);
	char* args[] = { (char*)kNative, NULL };
	execv(path, args);
	return errno == EACCES ? 10 : 100 + (errno & 0x7f);
}


// #pragma mark - the exec race (review of PR 76)


static const char* kRaceDir = "/tmp/rg-seccomp-race";
static const char* kRaceMarker = "/tmp/rg-seccomp-race/marker";
static volatile int sRaceStop;


static int
copy_file(const char* from, const char* to)
{
	int in = open(from, O_RDONLY);
	if (in < 0)
		return -1;
	int out = open(to, O_CREAT | O_TRUNC | O_WRONLY, 0755);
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
	chmod(to, 0755);
	return result;
}


static void*
race_renamer(void* unused)
{
	(void)unused;
	char target[128], linuxFile[128], empty[128], native[128];
	snprintf(target, sizeof(target), "%s/target", kRaceDir);
	snprintf(linuxFile, sizeof(linuxFile), "%s/linux", kRaceDir);
	snprintf(empty, sizeof(empty), "%s/empty", kRaceDir);
	snprintf(native, sizeof(native), "%s/native", kRaceDir);
	// the order in which an exec looks: its own check, the kernel's
	// probe read, the native loader's open
	while (!sRaceStop) {
		rename(linuxFile, target);
		rename(target, linuxFile);
		rename(empty, target);
		rename(target, empty);
		rename(native, target);
		rename(target, native);
	}
	return NULL;
}


//! A confined child: execs the target until an exec succeeds or 3 s pass.
static int
child_race(void* unused)
{
	(void)unused;
	if (set_nnp() != 0)
		return 2;
	pthread_t renamer;
	if (pthread_create(&renamer, NULL, race_renamer, NULL) != 0)
		return 3;
	char target[128];
	snprintf(target, sizeof(target), "%s/target", kRaceDir);
	char command[160];
	snprintf(command, sizeof(command), "echo escaped > %s", kRaceMarker);
	// argv[0] "rg-race": this program exits at once; the native sh runs
	// the command
	char* args[] = { (char*)"rg-race", (char*)"-c", command, NULL };
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		execv(target, args);
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 3);
	return 0;
}


// #pragma mark - strict mode


static long
enter_strict(int how)
{
	if (how == 0)
		return syscall(SYS_prctl, LX_PR_SET_SECCOMP, LX_SECCOMP_MODE_STRICT,
			0, 0, 0);
	return syscall(SYS_seccomp, LX_SECCOMP_SET_MODE_STRICT, 0, 0);
}


static int
child_strict_args(void* unused)
{
	(void)unused;
	int dummy = 0;
	errno = 0;
	if (syscall(SYS_seccomp, LX_SECCOMP_SET_MODE_STRICT, 1, 0) != -1
		|| errno != EINVAL)
		return 2;
	errno = 0;
	if (syscall(SYS_seccomp, LX_SECCOMP_SET_MODE_STRICT, 0, &dummy) != -1
		|| errno != EINVAL)
		return 3;
	errno = 0;
	if (syscall(SYS_seccomp, 99, 0, 0) != -1 || errno != EINVAL)
		return 4;
	errno = 0;
	if (syscall(SYS_prctl, LX_PR_SET_SECCOMP, 3, 0, 0, 0) != -1
		|| errno != EINVAL)
		return 5;
	if (syscall(SYS_prctl, LX_PR_GET_SECCOMP, 0, 0, 0, 0) != 0)
		return 6;
	return 0;
}


static volatile sig_atomic_t sAlarmed;

static void
on_alarm(int signal)
{
	(void)signal;
	sAlarmed = 1;
}


static int sPipe[2];

static int
child_strict_allowed(void* argument)
{
	int how = (int)(intptr_t)argument;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_handler = on_alarm;
	sigaction(SIGALRM, &action, NULL);
	struct itimerval timer;
	memset(&timer, 0, sizeof(timer));
	timer.it_value.tv_usec = 200000;
	setitimer(ITIMER_REAL, &timer, NULL);
	if (enter_strict(how) != 0)
		return 2;
	// From here on only read, write, rt_sigreturn and exit, made directly.
	// The timer was armed before; its handler returns by rt_sigreturn.
	while (!sAlarmed)
		;
	char byte;
	if (syscall(SYS_read, sPipe[0], &byte, 1) != 1 || byte != 'r')
		syscall(SYS_exit, 3);
	syscall(SYS_write, sPipe[1], "w", 1);
	syscall(SYS_exit, 7);
	return 4;
}


static void
check_strict_allowed(int how)
{
	if (pipe(sPipe) != 0)
		fail("strict_allowed", "pipe");
	if (write(sPipe[1], "r", 1) != 1)
		fail("strict_allowed", "write");
	int status = in_child(child_strict_allowed, (void*)(intptr_t)how);
	expect_exit("strict_allowed", status, 7, how == 0 ? "prctl" : "seccomp");
	char written[4] = { 0 };
	fcntl(sPipe[0], F_SETFL, O_NONBLOCK);
	if (read(sPipe[0], written, sizeof(written)) != 1 || written[0] != 'w') {
		fprintf(stderr, "FAIL strict_allowed: the child's write is "
			"missing\n");
		sPartFailures++;
	}
	close(sPipe[0]);
	close(sPipe[1]);
}


static int
child_strict_call(void* argument)
{
	int call = (int)(intptr_t)argument;
	if (enter_strict(call & 1) != 0)
		return 2;
	switch (call >> 1) {
		case 0:
			syscall(SYS_getpid);
			break;
		case 1:
			syscall(SYS_exit_group, 0);
			break;
		case 2:
		{
			char* args[] = { (char*)kNative, NULL };
			syscall(SYS_execve, kNative, args, environ);
			break;
		}
		case 3:
			syscall(SYS_prctl, LX_PR_GET_SECCOMP, 0, 0, 0, 0);
			break;
	}
	syscall(SYS_exit, 3);
	return 3;
}


static volatile int sStrictReady;
static volatile int sStrictGo;
static volatile pid_t sStrictThreadId;

static void*
strict_thread(void* unused)
{
	(void)unused;
	sStrictThreadId = syscall(SYS_gettid);
	if (enter_strict(0) != 0) {
		sStrictReady = -1;
		return NULL;
	}
	sStrictReady = 1;
	while (!sStrictGo)
		;
	syscall(SYS_getpid);
	sStrictReady = 2;	// must not be reached
	return NULL;
}


static int
child_strict_thread(void* unused)
{
	(void)unused;
	pthread_t thread;
	if (pthread_create(&thread, NULL, strict_thread, NULL) != 0)
		return 2;
	while (sStrictReady == 0)
		usleep(1000);
	if (sStrictReady != 1)
		return 3;
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/task/%d/status",
		(int)sStrictThreadId);
	if (!status_has(path, "Seccomp:\t1"))
		return 4;
	if (!status_has("/proc/self/status", "Seccomp:\t0"))
		return 5;
	if (syscall(SYS_prctl, LX_PR_GET_SECCOMP, 0, 0, 0, 0) != 0)
		return 6;
	sStrictGo = 1;
	pthread_join(thread, NULL);
	if (sStrictReady != 1)
		return 7;
	// the main thread goes on
	if (getpid() <= 0)
		return 8;
	return 0;
}


// #pragma mark - filter mode (R1b)


static int
child_filter(void* argument)
{
	int withFlag = (int)(intptr_t)argument;
	if (withFlag && set_nnp() != 0)
		return 2;
	// capset(): without the flag, no CAP_SYS_ADMIN either (a root view
	// would have it)
	struct { uint32_t version; int pid; } header = { 0x20080522, 0 };
	uint32_t capabilities[6] = { 0 };
	if (!withFlag && syscall(SYS_capset, &header, capabilities) != 0)
		return 8;
	const int want = withFlag ? 0 : EACCES;
	// a valid program: "return SECCOMP_RET_ALLOW"
	struct {
		uint16_t code;
		uint8_t jt, jf;
		uint32_t k;
	} instruction = { 0x06, 0, 0, 0x7fff0000 };
	struct {
		uint16_t length;
		void* filter;
	} program = { 1, &instruction };
	errno = 0;
	long result = syscall(SYS_seccomp, LX_SECCOMP_SET_MODE_FILTER, 0, &program);
	if (want == 0 ? result != 0 : result != -1 || errno != want)
		return 3;
	errno = 0;
	result = syscall(SYS_prctl, LX_PR_SET_SECCOMP, LX_SECCOMP_MODE_FILTER,
		&program, 0, 0);
	if (want == 0 ? result != 0 : result != -1 || errno != want)
		return 4;
	uint32_t action = 0x7fff0000;
	if (syscall(SYS_seccomp, LX_SECCOMP_GET_ACTION_AVAIL, 0, &action) != 0)
		return 5;
	uint16_t sizes[3] = { 0, 0, 0 };
	if (syscall(SYS_seccomp, LX_SECCOMP_GET_NOTIF_SIZES, 0, sizes) != 0
		|| sizes[2] != 64)
		return 6;
	if (syscall(SYS_prctl, LX_PR_GET_SECCOMP, 0, 0, 0, 0) != (withFlag ? 2 : 0))
		return 7;
	return 0;
}


// #pragma mark - call numbers


static long
raw_syscall0(uint64_t number)
{
	long result;
	__asm__ volatile("syscall" : "=a"(result) : "a"(number)
		: "rcx", "r11", "memory");
	return result;
}


// #pragma mark - single step


static volatile int sTrapCode;
static volatile int sTraps;

static void
on_trap(int signal, siginfo_t* info, void* context)
{
	(void)signal;
	ucontext_t* uc = (ucontext_t*)context;
	sTrapCode = info->si_code;
	sTraps++;
	uc->uc_mcontext.gregs[REG_EFL] &= ~0x100L;
}


static __attribute__((noinline)) void
single_step(void)
{
	__asm__ volatile("pushfq\n\torq $0x100, (%%rsp)\n\tpopfq\n\tnop\n\tnop"
		::: "memory", "cc");
}


static int
child_trap_handled(void* unused)
{
	(void)unused;
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = on_trap;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGTRAP, &action, NULL);
	single_step();
	if (sTraps != 1)
		return 2;
	return sTrapCode == 2 ? 0 : 3;	// TRAP_TRACE
}


static int
child_trap_default(void* unused)
{
	(void)unused;
	single_step();
	return 4;
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);

	if (strcmp(argv[0], "rg-race") == 0)
		return 0;	// native_race: the exec of this Linux program won
	if (argc > 1 && strcmp(argv[1], "--probe-nnp") == 0) {
		// exec()ed by nnp_exec, or as native_script's Linux interpreter
		if (nnp() != 1)
			return 20;
		if (!status_has("/proc/self/status", "NoNewPrivs:\t1"))
			return 21;
		return 0;
	}

	int status;

	begin_part();
	status = in_child(child_nnp_args, NULL);
	expect_exit("nnp_args", status, 0, "the checks");
	end_part("nnp_args");

	begin_part();
	status = in_child(child_nnp_sticky, NULL);
	expect_exit("nnp_sticky", status, 0, "the checks");
	end_part("nnp_sticky");

	begin_part();
	status = in_child(child_nnp_thread, NULL);
	expect_exit("nnp_thread", status, 0, "the checks");
	end_part("nnp_thread");

	begin_part();
	status = in_child(child_nnp_fork, NULL);
	expect_exit("nnp_fork", status, 0, "the grandchild");
	end_part("nnp_fork");

	begin_part();
	status = in_child(child_nnp_exec, NULL);
	expect_exit("nnp_exec", status, 0, "the exec'ed program");
	end_part("nnp_exec");

	begin_part();
	struct exec_request plain = { kNative, 0 };
	status = in_child(child_exec, &plain);
	expect_exit("native_plain", status, 0, kNative);
	end_part("native_plain");

	begin_part();
	struct exec_request confined = { kNative, 1 };
	status = in_child(child_exec, &confined);
	expect_exit("native_nnp", status, 10, "exec under no_new_privs");
	end_part("native_nnp");

	begin_part();
	const char* script = "/tmp/rg-seccomp-native.sh";
	write_script(script, "#!/boot/system/bin/true\n");
	struct exec_request scriptPlain = { script, 0 };
	status = in_child(child_exec, &scriptPlain);
	expect_exit("native_script", status, 0, "native #! without the flag");
	struct exec_request scriptConfined = { script, 1 };
	status = in_child(child_exec, &scriptConfined);
	expect_exit("native_script", status, 10, "native #! under no_new_privs");
	char self[512];
	ssize_t selfLength = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (selfLength <= 0)
		fail("native_script", "readlink /proc/self/exe");
	self[selfLength] = '\0';
	char text[600];
	snprintf(text, sizeof(text), "#!%s --probe-nnp\n", self);
	const char* linuxScript = "/tmp/rg-seccomp-linux.sh";
	write_script(linuxScript, text);
	struct exec_request linuxConfined = { linuxScript, 1 };
	status = in_child(child_exec, &linuxConfined);
	expect_exit("native_script", status, 0, "Linux #! under no_new_privs");
	unlink(script);
	unlink(linuxScript);
	end_part("native_script");

	begin_part();
	// ENOENT: Renguin cannot exec by descriptor at all yet
	status = in_child(child_exec_fd, NULL);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 100 + ENOENT)
		expect_exit("native_fd", status, 10, "/proc/self/fd/<n>");
	status = in_child(child_exec_memfd, NULL);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 100 + ENOENT)
		expect_exit("native_fd", status, 10, "memfd");
	end_part("native_fd");

	begin_part();
	const char* plainText = "/tmp/rg-seccomp-noexec";
	write_script(plainText, "echo not elf\n");
	struct exec_request textPlain = { plainText, 0 };
	status = in_child(child_exec, &textPlain);
	expect_exit("noexec", status, 100 + ENOEXEC, "without the flag");
	struct exec_request textConfined = { plainText, 1 };
	status = in_child(child_exec, &textConfined);
	expect_exit("noexec", status, 100 + ENOEXEC, "under no_new_privs");
	unlink(plainText);
	end_part("noexec");

	begin_part();
	{
		mkdir(kRaceDir, 0755);
		unlink(kRaceMarker);
		char path[128];
		snprintf(path, sizeof(path), "%s/linux", kRaceDir);
		int copied = copy_file("/proc/self/exe", path);
		snprintf(path, sizeof(path), "%s/native", kRaceDir);
		copied |= copy_file("/boot/system/bin/sh", path);
		snprintf(path, sizeof(path), "%s/empty", kRaceDir);
		copied |= copy_file("/dev/null", path);
		if (copied != 0)
			fail("native_race", "copying the programs");
		int rounds = 0;
		struct timespec start, now;
		clock_gettime(CLOCK_MONOTONIC, &start);
		do {
			status = in_child_for(child_race, NULL, 15);
			if (status == -1) {
				fprintf(stderr, "FAIL native_race: a child hung\n");
				sPartFailures++;
				break;
			}
			rounds++;
			clock_gettime(CLOCK_MONOTONIC, &now);
		} while (now.tv_sec - start.tv_sec < 3);
		usleep(200000);
		if (access(kRaceMarker, F_OK) == 0) {
			fprintf(stderr, "FAIL native_race: the native sh ran (%d "
				"children)\n", rounds);
			sPartFailures++;
		}
		const char* names[] = { "linux", "native", "empty", "target",
			"marker" };
		for (int i = 0; i < 5; i++) {
			snprintf(path, sizeof(path), "%s/%s", kRaceDir, names[i]);
			unlink(path);
		}
		rmdir(kRaceDir);
	}
	end_part("native_race");

	begin_part();
	status = in_child(child_strict_args, NULL);
	expect_exit("strict_args", status, 0, "the checks");
	end_part("strict_args");

	begin_part();
	check_strict_allowed(0);
	check_strict_allowed(1);
	end_part("strict_allowed");

	begin_part();
	static const char* kCalls[] = { "getpid", "exit_group", "execve",
		"PR_GET_SECCOMP" };
	for (int call = 0; call < 8; call++) {
		status = in_child(child_strict_call, (void*)(intptr_t)call);
		expect_signal("strict_kill", status, SIGKILL, kCalls[call >> 1]);
	}
	end_part("strict_kill");

	begin_part();
	status = in_child(child_strict_thread, NULL);
	expect_exit("strict_thread", status, 0, "the checks");
	end_part("strict_thread");

	begin_part();
	status = in_child(child_filter, (void*)0);
	expect_exit("filter_mode", status, 0, "without no_new_privs");
	status = in_child(child_filter, (void*)1);
	expect_exit("filter_mode", status, 0, "with no_new_privs");
	end_part("filter_mode");

	begin_part();
	long pid = getpid();
	expect_value("high_bits", raw_syscall0(0x100000027ULL), pid,
		"0x100000027 (getpid)");
	expect_value("high_bits", raw_syscall0(0xffffffff00000027ULL), pid,
		"0xffffffff00000027 (getpid)");
	expect_value("high_bits", raw_syscall0(0x40000027ULL), -ENOSYS,
		"0x40000027 (x32 getpid, no x32 table)");
	expect_value("high_bits", raw_syscall0(~0ULL), -ENOSYS, "-1");
	end_part("high_bits");

	begin_part();
	status = in_child_for(child_trap_handled, NULL, 5);
	expect_exit("trap_flag", status, 0, "the SIGTRAP handler");
	status = in_child_for(child_trap_default, NULL, 5);
	expect_signal("trap_flag", status, SIGTRAP, "no handler");
	end_part("trap_flag");

	if (sFailures != 0)
		return 1;
	printf("ok\n");
	return 0;
}
