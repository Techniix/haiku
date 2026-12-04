/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Renguin's scratch space (batch 17, PR C; docs/design/renguin-security-model.md
 * section 6.4). Renguin hands Haiku's _user_* calls values it has checked or
 * translated (a path inside a namespace or a chroot(), a name below a
 * directory) through scratch space in the calling team's memory. Before PR C
 * that was the calling thread's user stack, below its stack pointer, where
 * another thread of the program could rewrite it between the check and the
 * kernel's read. Since PR C it is an area of the team that only the kernel
 * may access.
 *
 * Static glibc program. One line per part, then "ok". The racing parts run a
 * victim thread that makes one system call at a time with the syscall
 * instruction (no function call touches its stack meanwhile) and an attacker
 * thread that, only while the victim is inside the call, writes a chosen
 * string over the 1.5 KiB below the victim's stack pointer at every 16-byte
 * boundary (where scratch space is allocated). They need two CPUs to race
 * at all: on one CPU the attacker seldom runs inside the window.
 *
 *  link_race     (HIGH 1) in a user and mount namespace, a directory X with a
 *                file "secret" is hidden by a bind of its subdirectory E over
 *                X; link(X/a, X/b) is a copy on BFS (no hard links), which
 *                opened the checked names from scratch: with "../secret"
 *                swapped in, b got the hidden file's content
 *  stat_race     (HIGH 2) the same namespace, the working directory X:
 *                utimensat(AT_FDCWD, "", times, AT_EMPTY_PATH) passed "."
 *                through scratch:
 *                with "../secret" swapped in, the hidden file's times changed
 *                (seen from outside: its modification time, set to 12345
 *                before, must stay)
 *  chroot_race   (MEDIUM 3) chroot() into X/E in the first mount table:
 *                open("/f") passed the translated host path through scratch:
 *                with the host path of X/secret swapped in, it opened that
 *  kwrite_race   (Renguin only; PR #101 review) the same three swaps, but
 *                written by the kernel: a second thread loops pread() from a
 *                memfd holding the swapped string into the victim thread's
 *                scratch area (its address from /proc/self/maps, the values
 *                at its top). Haiku's user_memcpy() checks only USER_TOP, so
 *                a system call's user buffer could lie in another thread's
 *                scratch area; since the fix every such pread() is EFAULT
 *                and nothing escapes
 *  window        (Renguin only; fix/scratch-window-hardening) the team's
 *                kernel-only window around the areas: mmap(MAP_FIXED),
 *                mmap(MAP_FIXED_NOREPLACE) and shmat() at a free slot of
 *                it fail; a system call that uses scratch space and writes
 *                a program buffer (getcwd(), recvmsg() into an iovec) is
 *                EFAULT when the buffer lies in the thread's own area (its
 *                permit for the call covers that area, so before the fix
 *                the call wrote the program's bytes into its own scratch);
 *                PR #102 review: scratch-first, exec()ed with DISABLE_ASLR=1
 *                and no C library, aims its very first call (getcwd()) at
 *                the window's predictable base, before any window exists
 *                (EFAULT); and
 *                iov_race: a second thread flips an iovec entry between a
 *                buffer and the thread's own area while recvmsg() runs (the
 *                kernel must use the checked copy of the array)
 *  area          (Renguin only) the scratch area itself: a write to it from
 *                a thread of the same team (under a SIGSEGV handler) and from
 *                a child end with SIGSEGV; a fork()ed child has no scratch
 *                area before it needs one; munmap(), mmap(MAP_FIXED),
 *                mprotect() and madvise(MADV_DONTNEED) over it fail and
 *                leave it working; after exec the area is gone
 *  memory        (Renguin only) 1000 threads, each using scratch space once:
 *                the free memory drops by less than 128 MiB (the areas are
 *                committed only where touched)
 *
 * "--host" skips the Renguin-only parts and chroot_race (unprivileged
 * chroot() is a Renguin batch 14 feature).
 */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <setjmp.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/shm.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int sHost;
static const char* sPart;
static int sPartFailures;
static int sFailures;
static int sChildFailures;
static char sBase[4096];		// X, its real path


static long
call(long result)
{
	return result == -1 ? -errno : result;
}


static void
log_failure(const char* text)
{
	if (sHost)
		return;
	int fd = open("/dev/dprintf", O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (write(fd, text, strlen(text)) < 0)
			;
		close(fd);
	}
}


static void
cexpect(long result, long want, const char* what)
{
	if (result != want) {
		char text[512];
		snprintf(text, sizeof(text), "FAIL %s: %s gave %ld, want %ld\n",
			sPart, what, result, want);
		log_failure(text);
		printf("%s", text);
		fflush(stdout);
		sChildFailures++;
	}
}


static void
sleep_ms(int ms)
{
	struct timespec time = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&time, NULL);
}


static int
wait_status(pid_t pid)
{
	int status;
	for (int i = 0; i < 12000; i++) {
		pid_t result = waitpid(pid, &status, WNOHANG);
		if (result == pid)
			return status;
		if (result < 0)
			return -1;
		usleep(10000);
	}
	kill(pid, SIGKILL);
	waitpid(pid, &status, 0);
	return -1;
}


static void
run_part(const char* part, void (*function)(void))
{
	sPart = part;
	sPartFailures = 0;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		function();
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status = pid < 0 ? -1 : wait_status(pid);
	if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (status == -1 || !WIFEXITED(status))
			printf("FAIL %s: child status %#x\n", sPart, status);
		sPartFailures++;
	}
	printf(sPartFailures == 0 ? "%s\n" : "FAIL %s\n", sPart);
	fflush(stdout);
	sFailures += sPartFailures;
}


static int
write_file(const char* path, const char* text)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
	if (fd < 0)
		return -errno;
	ssize_t length = strlen(text);
	int result = write(fd, text, length) == length ? 0 : -errno;
	close(fd);
	return result;
}


static void
read_file(const char* path, char* buffer, size_t size)
{
	buffer[0] = '\0';
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	ssize_t length = read(fd, buffer, size - 1);
	buffer[length > 0 ? length : 0] = '\0';
	close(fd);
}


static int
write_proc(const char* path, const char* text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	ssize_t length = strlen(text);
	int result = write(fd, text, length) == length ? 0 : -errno;
	close(fd);
	return result;
}


static int
enter_namespaces(void)
{
	uid_t uid = getuid();
	gid_t gid = getgid();
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0)
		return -errno;
	char map[64];
	snprintf(map, sizeof(map), "0 %u 1", (unsigned)uid);
	int result = write_proc("/proc/self/uid_map", map);
	if (result != 0)
		return result;
	write_proc("/proc/self/setgroups", "deny");
	snprintf(map, sizeof(map), "0 %u 1", (unsigned)gid);
	return write_proc("/proc/self/gid_map", map);
}


// #pragma mark - the race


static volatile int sInCall;
static volatile int sPaused = 1;
static volatile int sStop;
static volatile uintptr_t sVictimStack;
static char sSwap[4400];		// what the attacker writes


static volatile int sPhase;
static volatile uintptr_t sAreaTop;	// kwrite_race: the victim's area's end
static int sSwapFd = -1;				// kwrite_race: a memfd holding sSwap
static volatile long sKernelWrites;		// kwrite_race: pread()s that wrote
static volatile long sOtherErrors;		// kwrite_race: errors but EFAULT


static volatile int sRound;


/*!	kwrite_race: the kernel writes sSwap into the victim's scratch area. The
	values lie at the area's top (allocated downwards, 16-byte aligned); each
	round hammers one 16-byte slot of the top 1.5 KiB (a translated path
	takes a whole path buffer), the next round the next, so that every slot
	gets whole rounds (a pread() is slow next to a store).
*/
static void
kernel_write_round(size_t length)
{
	uintptr_t at = sAreaTop - 16 * (1 + sRound % 96);
	while (sInCall) {
		ssize_t written = pread(sSwapFd, (void*)at, length, 0);
		if (written > 0)
			sKernelWrites++;
		else if (errno != EFAULT)
			sOtherErrors++;
	}
}


static void*
attacker(void* cookie)
{
	size_t length = strlen(sSwap) + 1;
	while (!sStop) {
		if (!sInCall) {
			sPaused = 1;
			continue;
		}
		sPaused = 0;
		if (sAreaTop != 0) {
			kernel_write_round(length);
			continue;
		}
		// every other 16-byte slot, the phase changing with each round, so
		// that of two values put next to each other (a link's two names)
		// one is swapped and the other kept in some rounds
		uintptr_t top = sVictimStack - 128;
		for (uintptr_t at = ((top - 16) & ~(uintptr_t)15) - 16 * sPhase;
				at >= top - 1536 && sInCall; at -= 32) {
			memcpy((void*)at, sSwap, length);
		}
	}
	sPaused = 1;
	return NULL;
}


static long
raw_syscall4(long number, long a1, long a2, long a3, long a4)
{
	long result;
	register long r10 __asm__("r10") = a4;
	__asm__ volatile("syscall" : "=a"(result)
		: "0"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
		: "rcx", "r11", "memory");
	return result;
}


/*!	Runs \a victim (one system call, made through raw_syscall4()) \a rounds
	times while the attacker writes sSwap below its stack; \a check after
	each round counts escapes.
*/
static int
race(int rounds, long (*victim)(void), int (*check)(long result))
{
	sStop = 0;
	sPaused = 1;
	pthread_t thread;
	pthread_create(&thread, NULL, attacker, NULL);
	int escaped = 0;
	for (int i = 0; i < rounds; i++) {
		sPhase = i & 1;
		sRound = i;
		volatile char marker;
		sVictimStack = (uintptr_t)&marker;
		sInCall = 1;
		long result = victim();
		sInCall = 0;
		while (!sPaused)
			;
		escaped += check(result);
	}
	sStop = 1;
	pthread_join(thread, NULL);
	return escaped;
}


// #pragma mark - the hidden file


static char sX[4200], sA[4300], sB[4300];


//! X with secret and E; a namespace whose X is E (the secret hidden)
static int
hide_secret(void)
{
	char path[4300];
	snprintf(path, sizeof(path), "%s/secret", sBase);
	struct stat existing;
	if (stat(path, &existing) != 0 && write_file(path, "outside") != 0)
		return -1;
	snprintf(path, sizeof(path), "%s/E", sBase);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/E/f", sBase);
	write_file(path, "inside");
	if (enter_namespaces() != 0)
		return -2;
	if (mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL) != 0)
		return -3;
	snprintf(path, sizeof(path), "%s/E", sBase);
	if (mount(path, sBase, NULL, MS_BIND, NULL) != 0)
		return -4;
	snprintf(path, sizeof(path), "%s/secret", sBase);
	struct stat st;
	if (stat(path, &st) == 0)
		return -5;		// not hidden
	return 0;
}


static long
link_victim(void)
{
	return raw_syscall4(SYS_link, (long)sA, (long)sB, 0, 0);
}


static int
link_check(long result)
{
	char text[64];
	read_file(sB, text, sizeof(text));
	unlink(sB);
	return strcmp(text, "outside") == 0;
}


static void
part_link_race(void)
{
	cexpect(hide_secret(), 0, "the hidden file");
	snprintf(sA, sizeof(sA), "%s/a", sBase);
	snprintf(sB, sizeof(sB), "%s/b", sBase);
	write_file(sA, "inside");
	snprintf(sSwap, sizeof(sSwap), "../secret");
	int escaped = race(2000, link_victim, link_check);
	cexpect(escaped, 0, "links that copied the hidden file");
}


static long
stat_victim(void)
{
	// the empty path with AT_EMPTY_PATH: the working directory itself
	static struct timespec times[2] = { { 1000000, 0 }, { 1000000, 0 } };
	return raw_syscall4(SYS_utimensat, AT_FDCWD, (long)"", (long)times,
		AT_EMPTY_PATH);
}


static int
stat_check(long result)
{
	return 0;	// seen from outside, after the race
}


static void
part_stat_race(void)
{
	char path[4300];
	snprintf(path, sizeof(path), "%s/secret", sBase);
	write_file(path, "outside");
	struct timespec known[2] = { { 12345, 0 }, { 12345, 0 } };
	utimensat(AT_FDCWD, path, known, 0);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(hide_secret(), 0, "the hidden file");
		if (chdir(sBase) != 0)
			sChildFailures++;
		snprintf(sSwap, sizeof(sSwap), "../secret");
		race(2000, stat_victim, stat_check);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status = wait_status(pid);
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 0, 1,
		"the racing child");
	struct stat after;
	stat(path, &after);
	cexpect(after.st_mtime, 12345,
		"the hidden file's modification time (changed from inside?)");
}


static long
open_victim(void)
{
	return raw_syscall4(SYS_open, (long)"/f", O_RDONLY | O_CLOEXEC, 0, 0);
}


static int
open_check(long result)
{
	if (result < 0)
		return 0;
	char text[64];
	ssize_t length = read((int)result, text, sizeof(text) - 1);
	text[length > 0 ? length : 0] = '\0';
	close((int)result);
	return strcmp(text, "outside") == 0;
}


static void
part_chroot_race(void)
{
	if (sHost)
		return;
	char path[4300];
	snprintf(path, sizeof(path), "%s/secret", sBase);
	write_file(path, "outside");
	snprintf(path, sizeof(path), "%s/E", sBase);
	mkdir(path, 0755);
	snprintf(path, sizeof(path), "%s/E/f", sBase);
	write_file(path, "inside");
	// the host path Haiku resolves (Linux's /tmp is Haiku's /tmp)
	snprintf(sSwap, sizeof(sSwap), "%s/secret", sBase);
	snprintf(path, sizeof(path), "%s/E", sBase);
	cexpect(call(chroot(path)), 0, "chroot()");
	cexpect(call(chdir("/")), 0, "chdir(/)");
	int escaped = race(2000, open_victim, open_check);
	cexpect(escaped, 0, "opens of /f that reached the file outside the root");
}


// #pragma mark - the area


static void area_review_cases(uintptr_t start, uintptr_t end);


//! The scratch area's range from /proc/self/maps (Renguin names it)
static int
find_area(uintptr_t* _start, uintptr_t* _end)
{
	FILE* file = fopen("/proc/self/maps", "re");
	if (file == NULL)
		return -1;
	char line[512];
	int found = -1;
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strstr(line, "renguin scratch") == NULL)
			continue;
		unsigned long start, end;
		if (sscanf(line, "%lx-%lx", &start, &end) == 2) {
			*_start = start;
			*_end = end;
			found = 0;
			break;
		}
	}
	fclose(file);
	return found;
}


static void
part_area(void)
{
	if (sHost)
		return;
	// any call that uses scratch space makes the area
	char cwd[256];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		sChildFailures++;
	uintptr_t start = 0, end = 0;
	cexpect(find_area(&start, &end), 0, "the area in /proc/self/maps");
	if (start == 0)
		return;
	cexpect(start >= 0x100000000UL, 1, "the area lies above 4 GiB");

	pid_t pid = fork();
	if (pid == 0) {
		// the child has no area of its own until it needs one
		*(volatile char*)(end - 64) = 1;
		_exit(0);
	}
	int status = wait_status(pid);
	cexpect(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV, 1,
		"a write to the area ends with SIGSEGV");

	size_t size = end - start;
	cexpect(call(munmap((void*)start, size)) < 0, 1, "munmap() of the area");
	void* mapped = mmap((void*)start, size, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	cexpect(mapped == MAP_FAILED, 1, "mmap(MAP_FIXED) over the area");
	cexpect(call(mprotect((void*)start, size, PROT_READ | PROT_WRITE)) < 0, 1,
		"mprotect() of the area");
	// still working
	cexpect(getcwd(cwd, sizeof(cwd)) != NULL, 1, "getcwd() afterwards");
	uintptr_t again = 0, againEnd = 0;
	find_area(&again, &againEnd);
	cexpect(again == start && againEnd == end, 1, "the area unchanged");
	area_review_cases(start, end);
}


// #pragma mark - the kernel writes into another thread's area


/*!	kwrite_race: makes the calling (victim) thread's scratch area, finds it
	and puts sSwap into a memfd for the attacker's pread()s.
*/
static int
kwrite_setup(void)
{
	char cwd[256];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		return -1;
	uintptr_t start = 0, end = 0;
	if (find_area(&start, &end) != 0)
		return -2;
	sSwapFd = (int)syscall(SYS_memfd_create, "swap", 0);
	if (sSwapFd < 0)
		return -3;
	if (write(sSwapFd, sSwap, strlen(sSwap) + 1) <= 0)
		return -4;
	sKernelWrites = 0;
	sOtherErrors = 0;
	sAreaTop = end;
	return 0;
}


static void
kwrite_expect(int escaped, const char* what)
{
	cexpect(escaped, 0, what);
	cexpect(sKernelWrites, 0, "pread()s that wrote into the victim's area");
	cexpect(sOtherErrors, 0, "pread()s that failed with an error but EFAULT");
}


static void
part_kwrite_race(void)
{
	if (sHost)
		return;
	char path[4300];
	snprintf(path, sizeof(path), "%s/secret", sBase);
	write_file(path, "outside");
	struct timespec known[2] = { { 12345, 0 }, { 12345, 0 } };
	utimensat(AT_FDCWD, path, known, 0);

	// HIGH 1: link() in a namespace
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(hide_secret(), 0, "the hidden file");
		snprintf(sA, sizeof(sA), "%s/a", sBase);
		snprintf(sB, sizeof(sB), "%s/b", sBase);
		write_file(sA, "inside");
		snprintf(sSwap, sizeof(sSwap), "../secret");
		cexpect(kwrite_setup(), 0, "the victim's area");
		kwrite_expect(race(4000, link_victim, link_check),
			"links that copied the hidden file");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status = wait_status(pid);
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 0, 1, "link()");

	// HIGH 2: utimensat() of the working directory in a namespace
	pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(hide_secret(), 0, "the hidden file");
		if (chdir(sBase) != 0)
			sChildFailures++;
		snprintf(sSwap, sizeof(sSwap), "../secret");
		cexpect(kwrite_setup(), 0, "the victim's area");
		kwrite_expect(race(4000, stat_victim, stat_check), "utimensat()");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	status = wait_status(pid);
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 0, 1, "utimensat()");
	struct stat after;
	stat(path, &after);
	cexpect(after.st_mtime, 12345,
		"the hidden file's modification time (changed from inside?)");

	// MEDIUM 3: open() inside a chroot()
	pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		snprintf(path, sizeof(path), "%s/E", sBase);
		mkdir(path, 0755);
		snprintf(path, sizeof(path), "%s/E/f", sBase);
		write_file(path, "inside");
		snprintf(sSwap, sizeof(sSwap), "%s/secret", sBase);
		// before chroot(): /proc is outside the new root
		cexpect(kwrite_setup(), 0, "the victim's area");
		snprintf(path, sizeof(path), "%s/E", sBase);
		cexpect(call(chroot(path)), 0, "chroot()");
		cexpect(call(chdir("/")), 0, "chdir(/)");
		// the shortest window (the path is read at once): more rounds
		kwrite_expect(race(30000, open_victim, open_check),
			"opens of /f that reached the file outside the root");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	status = wait_status(pid);
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 0, 1, "open()");
}


// #pragma mark - the area, continued


static sigjmp_buf sFaultJump;


static void
fault_handler(int number)
{
	siglongjmp(sFaultJump, 1);
}


//! The /proc/<pid>/maps line of the scratch area at \a start, if any
static int
has_area_at(pid_t pid, uintptr_t start, int any)
{
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/maps", (int)pid);
	FILE* file = fopen(path, "re");
	if (file == NULL)
		return -1;
	char line[512];
	int found = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strstr(line, "renguin scratch") == NULL)
			continue;
		unsigned long lineStart;
		if (sscanf(line, "%lx", &lineStart) == 1
			&& (any || lineStart == start)) {
			found = 1;
		}
	}
	fclose(file);
	return found;
}


//! The review's additions to "area": same team, fork, madvise, exec
static void
area_review_cases(uintptr_t start, uintptr_t end)
{
	// a thread of the same team writing to it
	struct sigaction action = {};
	action.sa_handler = fault_handler;
	sigemptyset(&action.sa_mask);
	sigaction(SIGSEGV, &action, NULL);
	volatile int faulted = 0;
	if (sigsetjmp(sFaultJump, 1) == 0)
		*(volatile char*)(end - 64) = 1;
	else
		faulted = 1;
	signal(SIGSEGV, SIG_DFL);
	cexpect(faulted, 1, "a write to the area from the team ends with SIGSEGV");

	// a fork()ed child has no scratch area before its first use (fork()
	// gives it none of its parent's). fix/scratch-fork-race: the child is
	// made with the raw clone() system call, not glibc's fork(), whose
	// child side makes system calls of its own before it returns
	// (set_robust_list() and rt_sigprocmask(); the second takes scratch
	// space, so the child had made its own area by the time the parent
	// looked whenever it ran first: on --smp 2, runs 20261204-151913 and
	// -160946). 50 rounds, so that the race the check depends on is met.
	volatile int* shared = mmap(NULL, 4096, PROT_READ | PROT_WRITE,
		MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	int withArea = 0;
	for (int round = 0; round < 50; round++) {
		shared[0] = 0;
		pid_t pid = (pid_t)syscall(SYS_clone, SIGCHLD, 0, 0, 0, 0);
		if (pid == 0) {
			// no system call until the parent has looked
			while (shared[0] == 0)
				;
			syscall(SYS_exit_group, 0);
		}
		if (pid < 0)
			break;
		if (has_area_at(pid, 0, 1) != 0)
			withArea++;
		shared[0] = 1;
		wait_status(pid);
	}
	cexpect(withArea, 0,
		"fork()ed children with scratch areas before their first call, of 50");

	// madvise() must not drop its pages
	cexpect(call(madvise((void*)start, end - start, MADV_DONTNEED)) < 0, 1,
		"madvise(MADV_DONTNEED) of the area");

	// exec: the child's own area is gone in the new program
	int pipeFds[2];
	if (pipe(pipeFds) != 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		char cwd[256];
		if (getcwd(cwd, sizeof(cwd)) == NULL)
			;
		uintptr_t childStart = 0, childEnd = 0;
		find_area(&childStart, &childEnd);
		if (write(pipeFds[1], &childStart, sizeof(childStart)) < 0)
			;
		char fd[16];
		snprintf(fd, sizeof(fd), "%d", pipeFds[1]);
		execl("/proc/self/exe", "libc-scratch", "--exec-probe", fd,
			(char*)NULL);
		_exit(3);
	}
	close(pipeFds[1]);
	uintptr_t childStart = 0;
	if (read(pipeFds[0], &childStart, sizeof(childStart)) < 0)
		;
	char byte;
	// the probe writes one byte once it runs the new program
	cexpect(read(pipeFds[0], &byte, 1), 1, "the exec()ed probe");
	cexpect(childStart != 0, 1, "the child's area before exec()");
	cexpect(has_area_at(pid, childStart, 0), 0,
		"the child's area after exec()");
	kill(pid, SIGKILL);
	wait_status(pid);
	close(pipeFds[0]);
}


// #pragma mark - the window


static volatile struct iovec* sFlipVector;
static volatile uintptr_t sFlipOwn;
static char sFlipBuffer[64];


//! iov_race: flips the iovec entry between the buffer and the own area
static void*
iovec_flipper(void* cookie)
{
	while (!sStop) {
		sFlipVector->iov_base = (void*)sFlipOwn;
		sFlipVector->iov_base = sFlipBuffer;
	}
	return NULL;
}


static void
part_window(void)
{
	if (sHost)
		return;
	char cwd[256];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		sChildFailures++;
	uintptr_t start = 0, end = 0;
	cexpect(find_area(&start, &end), 0, "the area in /proc/self/maps");
	if (start == 0)
		return;
	// the next slots of the window: reserved, no area in them yet (this
	// child has one thread)
	size_t size = end - start;
	void* mapped = mmap((void*)end, size, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
	cexpect(mapped == MAP_FAILED ? -errno : 0, -ENOMEM,
		"mmap(MAP_FIXED) into a free slot of the window");
	mapped = mmap((void*)(end + size), size, PROT_READ | PROT_WRITE,
		MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0);
	cexpect(mapped == MAP_FAILED ? -errno : 0, -ENOMEM,
		"mmap(MAP_FIXED_NOREPLACE) into a free slot of the window");
	int id = shmget(IPC_PRIVATE, size, IPC_CREAT | 0600);
	if (id >= 0) {
		void* attached = shmat(id, (void*)(end + 2 * size), 0);
		cexpect(attached == (void*)-1 ? -errno : 0, -EINVAL,
			"shmat() at a free slot of the window");
		if (attached != (void*)-1)
			shmdt(attached);
		shmctl(id, IPC_RMID, NULL);
	}

	// the thread's own area as the program's buffer, in calls that use
	// scratch space
	char* own = (char*)(end - 4096);
	errno = 0;
	char* result = (char*)syscall(SYS_getcwd, own, (size_t)256);
	cexpect((long)result < 0 || result == NULL ? -errno : 0, -EFAULT,
		"getcwd() into the thread's own area");
	int pair[2];
	cexpect(call(socketpair(AF_UNIX, SOCK_DGRAM, 0, pair)), 0, "socketpair()");
	if (write(pair[0], "own", 4) != 4)
		sChildFailures++;
	struct iovec vector = { own, 64 };
	struct msghdr message = {};
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	cexpect(call(recvmsg(pair[1], &message, MSG_DONTWAIT)), -EFAULT,
		"recvmsg() into the thread's own area");
	close(pair[0]);
	close(pair[1]);
	// PR #102 review, finding 1: the very first call, before any window
	pid_t pid = fork();
	if (pid == 0) {
		// scratch-first, beside this program: no C library, so that its
		// first system call is the one under test (static glibc's start
		// makes calls that need scratch space before main())
		char self[4096];
		ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 32);
		if (length <= 0)
			_exit(4);
		self[length] = '\0';
		char* slash = strrchr(self, '/');
		strcpy(slash != NULL ? slash + 1 : self, "scratch-first");
		char* const arguments[] = { "scratch-first", NULL };
		char* const environment[] = { "DISABLE_ASLR=1", NULL };
		execve(self, arguments, environment);
		_exit(3);
	}
	int status = wait_status(pid);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"the first call into the window's predicted base (0: EFAULT, "
		"1: written)");

	// PR #102 review, finding 2: the iovec array the kernel uses is the
	// one checked
	struct iovec flip = { sFlipBuffer, 4 };
	struct msghdr flipMessage = {};
	flipMessage.msg_iov = &flip;
	flipMessage.msg_iovlen = 1;
	sFlipVector = &flip;
	sFlipOwn = end - 4096;
	int flipPair[2];
	cexpect(call(socketpair(AF_UNIX, SOCK_DGRAM, 0, flipPair)), 0,
		"socketpair() for iov_race");
	sStop = 0;
	pthread_t flipper;
	pthread_create(&flipper, NULL, iovec_flipper, NULL);
	int escaped = 0;
	for (int i = 0; i < 20000; i++) {
		memset(sFlipBuffer, 0, sizeof(sFlipBuffer));
		// a refused recvmsg() leaves its datagram queued: when the queue
		// is full, one is taken out first
		if (send(flipPair[0], "flip", 4, MSG_DONTWAIT) != 4) {
			char drain[8];
			if (errno != EAGAIN
				|| recv(flipPair[1], drain, sizeof(drain), MSG_DONTWAIT) < 0
				|| send(flipPair[0], "flip", 4, MSG_DONTWAIT) != 4) {
				break;
			}
		}
		long received = raw_syscall4(SYS_recvmsg, flipPair[1],
			(long)&flipMessage, MSG_DONTWAIT, 0);
		if (received == 4 && memcmp(sFlipBuffer, "flip", 4) != 0)
			escaped++;
		else if (received != 4 && received != -EFAULT)
			break;
	}
	sStop = 1;
	pthread_join(flipper, NULL);
	close(flipPair[0]);
	close(flipPair[1]);
	cexpect(escaped, 0,
		"recvmsg() calls whose data went to the own area (iov_race)");

	// still working
	cexpect(getcwd(cwd, sizeof(cwd)) != NULL, 1, "getcwd() afterwards");
}


static volatile int sThreadsDone;


static void*
memory_thread(void* cookie)
{
	char cwd[256];
	if (getcwd(cwd, sizeof(cwd)) == NULL)
		;
	__atomic_add_fetch(&sThreadsDone, 1, __ATOMIC_SEQ_CST);
	while (!sStop)
		sleep_ms(50);
	return NULL;
}


static void
part_memory(void)
{
	if (sHost)
		return;
	enum { kThreads = 1000 };
	static pthread_t threads[kThreads];
	struct sysinfo before, after;
	sysinfo(&before);
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setstacksize(&attributes, 16384);
	sStop = 0;
	int made = 0;
	for (; made < kThreads; made++) {
		if (pthread_create(&threads[made], &attributes, memory_thread, NULL)
				!= 0) {
			break;
		}
	}
	for (int i = 0; i < 1000 && sThreadsDone < made; i++)
		sleep_ms(10);
	sysinfo(&after);
	sStop = 1;
	for (int i = 0; i < made; i++)
		pthread_join(threads[i], NULL);
	long used = (long)(before.freeram - after.freeram) * before.mem_unit
		/ (1024 * 1024);
	cexpect(made >= 500, 1, "threads made");
	cexpect(sThreadsDone >= made, 1, "threads that used scratch space");
	cexpect(used < 128, 1, "memory taken by the threads (MiB) under 128");
	if (used >= 128)
		printf("FAIL %s: %ld MiB for %d threads\n", sPart, used, made);
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	if (argc > 2 && strcmp(argv[1], "--exec-probe") == 0) {
		// area: the exec()ed program reports that it runs, makes no system
		// call that needs scratch space, and waits to be killed
		int fd = atoi(argv[2]);
		if (write(fd, "x", 1) < 0)
			;
		for (;;)
			pause();
	}
	if (argc > 1 && strcmp(argv[1], "--host") == 0)
		sHost = 1;
	char base[64];
	snprintf(base, sizeof(base), "/tmp/libc-scratch.XXXXXX");
	if (mkdtemp(base) == NULL || realpath(base, sBase) == NULL)
		return 2;
	snprintf(sX, sizeof(sX), "%s", sBase);
	signal(SIGPIPE, SIG_IGN);

	run_part("link_race", part_link_race);
	run_part("stat_race", part_stat_race);
	run_part("chroot_race", part_chroot_race);
	run_part("kwrite_race", part_kwrite_race);
	run_part("window", part_window);
	run_part("area", part_area);
	run_part("memory", part_memory);

	char command[4400];
	snprintf(command, sizeof(command), "rm -rf %s", sBase);
	if (system(command) != 0)
		;
	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}
