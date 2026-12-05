/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * The namespace kinds of R4 (batch 17; docs/design/renguin-security-model.md
 * section 4.4): one part per check, setns() through /proc/<pid>/ns/<kind>. Static
 * glibc program, as libc-userns (R2) and libc-mountns (R3). One line per
 * part, then "ok"; each part runs in fork()ed children inside a user
 * namespace of their own (unshare(CLONE_NEWUSER), the caller mapped to 0).
 * The expectations were written from the Linux 6.1 sources
 * (kernel/pid_namespace.c: create_pid_namespace(), zap_pid_ns_processes(),
 * pidns_install(); kernel/pid.c; kernel/signal.c: kill_something_info(),
 * sig_task_ignored(); kernel/fork.c: copy_process(), copy_pid_ns via
 * kernel/nsproxy.c) and checked by running this program natively on a
 * Linux host as an unprivileged user ("libc-ns --host"). "--only <part>"
 * runs one part.
 *
 * PID namespaces (PR A of R4):
 *  pid_unshare    unshare(CLONE_NEWPID): the caller keeps its pid; its
 *                 ns/pid_for_children is ENOENT until the namespace has its
 *                 pid 1, then differs from ns/pid ("pid:[inode]", the
 *                 inode stat() gives); its first child is pid 1 there
 *                 (getpid, gettid 1, getppid 0), whose ns/pid is the
 *                 caller's pid_for_children; that child's child is pid 2
 *                 (getppid 1); wait*() inside names it 2 (waitpid's result,
 *                 waitid's si_pid, SIGCHLD's si_pid); the caller waits for
 *                 its child by its own number; a second unshare(CLONE_NEWPID)
 *                 is EINVAL
 *  pid_isolation  inside: a pid from outside does not exist (kill, getpgid,
 *                 sched_getaffinity, pidfd_open ESRCH; waitpid ECHILD);
 *                 kill(-1) reaches the namespace's other teams but neither
 *                 pid 1 nor any team outside
 *  pid_init       pid 1 inside drops SIGTERM and SIGKILL sent from inside
 *                 (no handler), gets SIGUSR1 it handles; SIGKILL from
 *                 outside ends it
 *  pid_zap        when pid 1 exits, the namespace's other teams end
 *                 (SIGKILL); a later fork() into it is ENOMEM
 *  pid_proc       a proc mounted inside lists the namespace's teams only, by
 *                 their numbers: self is "1", <pid>/status Pid and PPid,
 *                 <pid>/stat's ppid, task/ with a second thread
 *  pid_tid        threads inside have the namespace's numbers: gettid() of a
 *                 second thread, tgkill() to it, its task/ entry
 *  pid_setns      setns() through /proc/<pid>/ns/pid by a team outside: with
 *                 the user namespace first, CLONE_NEWNS is EINVAL,
 *                 CLONE_NEWPID changes only pid_for_children; its next child
 *                 is the namespace's next number (getppid 0); a namespace
 *                 above the caller's is EINVAL
 *  pid_clone      clone() and clone3() with CLONE_NEWPID: the child is pid 1;
 *                 with CLONE_THREAD EINVAL
 *  pid_errors     unshare(CLONE_NEWPID) without CAP_SYS_ADMIN EPERM
 *
 * Regressions of the PR A review (R4 review fix round):
 *  fix_threads    unshare(CLONE_NEWPID) while another thread forks in a
 *                 loop (no crash, the forks keep working); setns(CLONE_NEWPID)
 *                 from a multi-threaded team EINVAL (Renguin only: a
 *                 deviation, Linux allows it)
 *  fix_sigign     a parent that ignores SIGCHLD forks more children inside
 *                 than a namespace has numbers (4096 on Renguin): their
 *                 numbers come back, no fork fails
 *  fix_sigqueue   rt_sigqueueinfo() and rt_tgsigqueueinfo() of SIGKILL to
 *                 pid 1 from inside, with a negative si_code: dropped
 *  fix_timer      a SIGEV_THREAD timer inside (glibc's SIGEV_THREAD_ID to its
 *                 helper thread, by the namespace's number) fires
 *  fix_ids        F_GETLK's l_pid, shmctl IPC_STAT's cpid and lpid are the
 *                 namespace's numbers
 *  native_signal  (Renguin only) a confined team (no_new_privs) signalling a
 *                 native team: kill(), tgkill(), rt_sigqueueinfo() EPERM
 *
 * Regressions of the second review of PR A (review fix round 2):
 *  thread_storm   3000 threads made inside a PID namespace (fewer if
 *                 creation fails first, then with EAGAIN): every one has a
 *                 TID of the namespace (never 0, all different). They wait
 *                 on a futex, not by polling (the polling of 3000 threads
 *                 saturated one CPU: 4-48 s, twice past the 60 s timeout)
 *  kill_all       (Renguin only) kill(-1) of a confined team in the first
 *                 PID namespace reaches the other Linux teams (a sibling
 *                 that counts SIGUSR2) and no native team (the run goes on)
 *
 * The other kinds (PR B of R4); each part also has a team outside join the
 * namespace with setns() through /proc/<pid>/ns/<kind> (after joining the
 * user namespace that owns it):
 *  uts            unshare(CLONE_NEWUTS): the names start as the outer ones;
 *                 sethostname() and setdomainname() change uname() and
 *                 /proc/sys/kernel/hostname inside only; 65 bytes EINVAL;
 *                 without the capability EPERM; a joining team sees the
 *                 names; the wrong type EINVAL; from a multi-threaded team
 *                 EINVAL (Renguin only: a deviation)
 *  ipc            unshare(CLONE_NEWIPC): a key made outside is not found
 *                 inside (ENOENT), an ID from outside is EINVAL; the same
 *                 key makes a new object (shm, sem, msg), whose IPC_STAT
 *                 shows the key; a joining team finds it by the key
 *  net            unshare(CLONE_NEWNET): the loopback interface only
 *                 (if_nameindex(), SIOCGIFCONF); no route off the host
 *                 (connect ENETUNREACH), no other address (bind
 *                 EADDRNOTAVAIL); TCP over loopback inside works; an
 *                 abstract AF_UNIX name bound outside is not found inside
 *                 (ECONNREFUSED) and the same name can be bound there;
 *                 a joining team sees the loopback interface only; raw
 *                 sockets EPERM (Renguin only: Linux gives the owner
 *                 CAP_NET_RAW there)
 *  cgroup         unshare(CLONE_NEWCGROUP): /proc/self/cgroup is "0::/",
 *                 ns/cgroup a new inode; a joining team has it
 *
 * Regressions of the review of PR B (review fix round 2):
 *  net_unbound    (Renguin only) inside a network namespace, listen() and
 *                 sendto() of a socket never bound bind it to 127.0.0.1,
 *                 not the unspecified address (Linux: its own loopback-only
 *                 stack, where 0.0.0.0 is harmless)
 *  net_race       a thread connect()s a UDP socket to 127.0.0.1 in a loop
 *                 while another thread writes a sockaddr of 8.8.8.8 over the
 *                 stack below the first one's stack pointer: the socket
 *                 never connects anywhere but loopback
 *  abstract       an abstract name in the autobind form bound inside is the
 *                 namespace's (ECONNREFUSED outside); outside, a name under
 *                 the namespaces' tag prefix cannot be bound (Renguin only,
 *                 EINVAL)
 *  ipc_checks     a key found again: a larger shm size EINVAL, more
 *                 semaphores EINVAL
 *  ipc_teardown   an object of an IPC namespace whose last holder is a team
 *                 outside (an open ns/ipc) is refused to that team before and
 *                 after it closes the file (Renguin only: Linux's IDs are per
 *                 namespace)
 *
 * Regression of the review of PR B (review fix round 3):
 *  connect_race   a thread connect()s a UDP socket to 127.0.0.1 inside a
 *                 network namespace 3000 times while another thread
 *                 watches the stack below its stack pointer and replaces a
 *                 Haiku sockaddr of 127.0.0.1 there by 0.0.0.0 and one of
 *                 AF_UNSPEC by 8.8.8.8:53: no
 *                 connect() to loopback fails with ENETUNREACH (Linux's
 *                 answer when no route exists, which Renguin found by
 *                 reading the local address back from the stack) and no
 *                 socket ends up connected off the host (the AF_UNSPEC
 *                 disconnect read from the stack)
 *  net_loopback   (R5) loopback per network namespace: inside, a TCP and a
 *                 UDP port bound outside give ECONNREFUSED; the namespace's
 *                 own work (connect, write, read; sendto, recv); outside,
 *                 its ports give ECONNREFUSED, and so does its abstract name
 *                 with the namespace's tag spelled out (UDP and the tag:
 *                 Renguin only); PR #108 review: a port number bound in
 *                 the other address family inside does not open the
 *                 host's (IPv4 and IPv6 each way)
 *  net_bwrap      (R5) bubblewrap's loopback setup in new user, network and
 *                 PID namespaces, by the first process: RTM_NEWADDR
 *                 127.0.0.1/8 and RTM_NEWLINK up on lo are acknowledged
 *                 with the caller's own pid as nlmsg_pid; another address
 *                 is EPERM (Renguin only)
 *  depth          nested PID namespaces until the limit: how many, and the
 *                 errno (Linux: 32 below the first, ENOSPC; a host that
 *                 runs the test inside PID namespaces of its own, as WSL2
 *                 does, shows fewer)
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <net/if.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/ioctl.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <sys/sem.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/utsname.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <limits.h>
#include <linux/futex.h>
#include <unistd.h>

#ifndef CLONE_NEWPID
#define CLONE_NEWPID 0x20000000
#endif
#ifndef SYS_clone3
#define SYS_clone3 435
#endif
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

struct clone_args_ {
	uint64_t flags, pidfd, child_tid, parent_tid, exit_signal, stack,
		stack_size, tls, set_tid, set_tid_size, cgroup;
};

static int sHost;
static const char* sOnly;
static const char* sPart;
static int sPartFailures;
static int sFailures;
static int sChildFailures;
static char sBase[4096];


// #pragma mark - helpers


static long
call(long result)
{
	return result == -1 ? -errno : result;
}


/*!	A failure also goes to the kernel log on Renguin (/dev/dprintf, the
	harness's serial log): renguin_test shows only the start of the output
*/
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
		char text[300];
		snprintf(text, sizeof(text), "libc-ns FAIL %s: %s gave %ld, want %ld\n",
			sPart, what, result, want);
		log_failure(text);
		printf("FAIL %s: %s gave %ld, want %ld\n", sPart, what, result, want);
		fflush(stdout);
		sChildFailures++;
	}
}


static void
cexpect_true(int condition, const char* what)
{
	if (!condition) {
		char text[300];
		snprintf(text, sizeof(text), "libc-ns FAIL %s: %s\n", sPart, what);
		log_failure(text);
		printf("FAIL %s: %s\n", sPart, what);
		fflush(stdout);
		sChildFailures++;
	}
}


//! Waits for \a pid at most 90 s; -1 if it did not end
static int
wait_status(pid_t pid)
{
	int status;
	for (int i = 0; i < 9000; i++) {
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


//! Runs \a function in a fork()ed child; its failures count for the part
static void
run_part(const char* part, void (*function)(void))
{
	if (sOnly != NULL && strcmp(sOnly, part) != 0)
		return;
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
	if (sPartFailures == 0)
		printf("%s\n", sPart);
	else
		printf("FAIL %s\n", sPart);
	fflush(stdout);
	sFailures += sPartFailures;
}


//! A child that runs \a function and exits with its failures
static pid_t
spawn(void (*function)(void* cookie), void* cookie)
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		function(cookie);
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	return pid;
}


static void
expect_child(pid_t pid, const char* what)
{
	int status = pid < 0 ? -1 : wait_status(pid);
	if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		printf("FAIL %s: %s: status %#x\n", sPart, what, status);
		fflush(stdout);
		sChildFailures++;
	}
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


//! unshare(CLONE_NEWUSER | \a extra), the caller's IDs mapped to 0
static int
enter_user_namespace(int extra)
{
	uid_t uid = getuid();
	gid_t gid = getgid();
	if (unshare(CLONE_NEWUSER | extra) != 0)
		return -errno;
	char map[64];
	snprintf(map, sizeof(map), "0 %u 1", (unsigned)uid);
	int result = write_proc("/proc/self/uid_map", map);
	if (result != 0)
		return result;
	result = write_proc("/proc/self/setgroups", "deny");
	if (result != 0 && result != -EPERM)
		return result;
	snprintf(map, sizeof(map), "0 %u 1", (unsigned)gid);
	return write_proc("/proc/self/gid_map", map);
}


/*!	Whether the namespaces were made; a part goes no further without them
	(kill(-1) outside a PID namespace would reach every team of the user).
*/
static int
entered(int result)
{
	cexpect(result, 0, "unshare() and the maps");
	return result == 0;
}


//! The inode of /proc/<who>/ns/<kind>, or -errno
static long
ns_inode(const char* who, const char* kind)
{
	char path[128];
	snprintf(path, sizeof(path), "/proc/%s/ns/%s", who, kind);
	struct stat st;
	if (stat(path, &st) != 0)
		return -errno;
	char link[64];
	ssize_t length = readlink(path, link, sizeof(link) - 1);
	if (length < 0)
		return -errno;
	link[length] = '\0';
	char want[64];
	snprintf(want, sizeof(want), "pid:[%lu]", (unsigned long)st.st_ino);
	if (strcmp(link, want) != 0) {
		printf("FAIL %s: %s is \"%s\", stat says %lu\n", sPart, path, link,
			(unsigned long)st.st_ino);
		sChildFailures++;
	}
	return (long)st.st_ino;
}


//! The value of a "Key:\t<number>" line of a /proc status file, or -errno
static long
status_field(const char* path, const char* key)
{
	FILE* file = fopen(path, "re");
	if (file == NULL)
		return -errno;
	char line[256];
	long value = -1000;
	size_t length = strlen(key);
	while (fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, key, length) == 0 && line[length] == ':') {
			value = strtol(line + length + 1, NULL, 10);
			break;
		}
	}
	fclose(file);
	return value;
}


static void
sleep_ms(int ms)
{
	struct timespec time = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&time, NULL);
}


static volatile sig_atomic_t sSignals;
static volatile pid_t sSignalSender;
static volatile pid_t sSignalTid;


static void
count_signal(int signal, siginfo_t* info, void* context)
{
	sSignals++;
	sSignalSender = info->si_pid;
	sSignalTid = (pid_t)syscall(SYS_gettid);
}


static void
handle(int signal)
{
	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = count_signal;
	action.sa_flags = SA_SIGINFO | SA_RESTART;
	sigaction(signal, &action, NULL);
}


// #pragma mark - pid_unshare


static void
grandchild_exit_7(void* cookie)
{
	cexpect(getpid(), 2, "getpid() of the second team");
	cexpect(getppid(), 1, "its getppid()");
	_exit(7);
}


static int sPipe[2];


static void
first_child(void* cookie)
{
	long childrenInode = 0;
	if (read(sPipe[0], &childrenInode, sizeof(childrenInode))
			!= sizeof(childrenInode)) {
		sChildFailures++;
	}
	cexpect(getpid(), 1, "getpid() of the first child");
	cexpect(syscall(SYS_gettid), 1, "its gettid()");
	cexpect(getppid(), 0, "its getppid()");
	cexpect(ns_inode("self", "pid"), childrenInode,
		"its ns/pid (the parent's pid_for_children)");
	cexpect(ns_inode("self", "pid_for_children"), childrenInode,
		"its pid_for_children");

	pid_t pid = spawn(grandchild_exit_7, NULL);
	cexpect(pid, 2, "fork() inside");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	cexpect(call(waitid(P_PID, 2, &info, WEXITED | WNOWAIT)), 0,
		"waitid(P_PID, 2, WNOWAIT)");
	cexpect(info.si_pid, 2, "its si_pid");
	cexpect(info.si_status, 7, "its si_status");
	int status;
	cexpect(waitpid(2, &status, 0), 2, "waitpid(2)");
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 7, 1, "its status");
	cexpect(call(waitpid(2, &status, WNOHANG)), -ECHILD,
		"waitpid(2) once it has been waited for");
}


static void
part_pid_unshare(void)
{
	if (!entered(enter_user_namespace(0)))
		return;
	pid_t self = getpid();
	long before = ns_inode("self", "pid");
	cexpect(call(unshare(CLONE_NEWPID)), 0, "unshare(CLONE_NEWPID)");
	cexpect(getpid(), self, "getpid() after unshare()");
	cexpect(ns_inode("self", "pid"), before, "ns/pid after unshare()");
	// pidns_for_children_get(): no link until the namespace has its pid 1
	cexpect(ns_inode("self", "pid_for_children"), -ENOENT,
		"pid_for_children before the first child");
	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t pid = spawn(first_child, NULL);
	cexpect_true(pid > 1, "fork() gives the child's outer pid");
	long children = ns_inode("self", "pid_for_children");
	cexpect_true(children > 0 && children != before,
		"pid_for_children is a new namespace");
	if (write(sPipe[1], &children, sizeof(children)) != sizeof(children))
		sChildFailures++;
	cexpect(call(unshare(CLONE_NEWPID)), -EINVAL,
		"a second unshare(CLONE_NEWPID)");
	expect_child(pid, "the first child, waited for by its outer pid");
}


// #pragma mark - pid_isolation


static void
sibling_waits_for_signal(void* cookie)
{
	handle(SIGUSR2);
	char byte = 'r';
	if (write(sPipe[1], &byte, 1) != 1)
		sChildFailures++;
	for (int i = 0; i < 500 && sSignals == 0; i++)
		sleep_ms(10);
	cexpect(sSignals, 1, "SIGUSR2 from kill(-1) inside");
	cexpect(sSignalSender, 3, "its si_pid");
}


static void
kills_everyone(void* cookie)
{
	cexpect(call(kill(-1, SIGUSR2)), 0, "kill(-1, SIGUSR2)");
}


static void
inside_isolation(void* cookie)
{
	pid_t outside = (pid_t)(intptr_t)cookie;
	cexpect(call(kill(outside, 0)), -ESRCH, "kill() of a pid outside");
	cexpect(call(getpgid(outside)), -ESRCH, "getpgid() of a pid outside");
	cpu_set_t set;
	cexpect(call(sched_getaffinity(outside, sizeof(set), &set)), -ESRCH,
		"sched_getaffinity() of a pid outside");
	cexpect(call(syscall(SYS_pidfd_open, outside, 0)), -ESRCH,
		"pidfd_open() of a pid outside");
	int status;
	cexpect(call(waitpid(outside, &status, WNOHANG)), -ECHILD,
		"waitpid() of a pid outside");

	// kill(-1) from pid 3 reaches pid 2, not pid 1 (no handler: it would
	// be ignored anyway; it has one here), and nothing outside
	handle(SIGUSR2);
	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t sibling = spawn(sibling_waits_for_signal, NULL);
	char byte;
	if (read(sPipe[0], &byte, 1) != 1)
		sChildFailures++;
	pid_t killer = spawn(kills_everyone, NULL);
	cexpect(killer, 3, "the third team");
	expect_child(killer, "kill(-1)");
	expect_child(sibling, "the team kill(-1) reached");
	sleep_ms(100);
	cexpect(sSignals, 0, "kill(-1) inside reached pid 1");
}


static void
part_pid_isolation(void)
{
	handle(SIGUSR2);
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid_t pid = spawn(inside_isolation, (void*)(intptr_t)getpid());
	expect_child(pid, "the checks inside");
	sleep_ms(100);
	cexpect(sSignals, 0, "kill(-1) inside reached a team outside");
}


// #pragma mark - pid_init


static void
signals_pid_1(void* cookie)
{
	cexpect(call(kill(1, SIGTERM)), 0, "kill(1, SIGTERM) inside");
	cexpect(call(kill(1, SIGKILL)), 0, "kill(1, SIGKILL) inside");
	cexpect(call(kill(1, SIGUSR1)), 0, "kill(1, SIGUSR1) inside");
}


static void
init_signals(void* cookie)
{
	handle(SIGUSR1);
	pid_t pid = spawn(signals_pid_1, NULL);
	expect_child(pid, "the sender");
	for (int i = 0; i < 300 && sSignals == 0; i++)
		sleep_ms(10);
	// still here after SIGTERM and SIGKILL
	cexpect(sSignals, 1, "SIGUSR1, which pid 1 handles");
	cexpect(sSignalSender, 2, "its si_pid");
}


static void
init_waits(void* cookie)
{
	for (;;)
		pause();
}


static void
part_pid_init(void)
{
	// SIGKILL from outside, in a namespace of its own
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		if (!entered(enter_user_namespace(CLONE_NEWPID)))
			_exit(1);
		pid_t init = spawn(init_waits, NULL);
		sleep_ms(100);
		cexpect(call(kill(init, SIGKILL)), 0, "SIGKILL from outside");
		int status = wait_status(init);
		cexpect(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, 1,
			"pid 1 ended by SIGKILL from outside");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	expect_child(pid, "SIGKILL from outside");

	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid = spawn(init_signals, NULL);
	expect_child(pid, "pid 1 after the signals");
}


// #pragma mark - pid_zap


static void
sleeps_holding_pipe(void* cookie)
{
	close(sPipe[0]);
	for (;;)
		pause();
}


static void
init_leaves_child(void* cookie)
{
	pid_t pid = spawn(sleeps_holding_pipe, NULL);
	cexpect(pid, 2, "the second team");
	close(sPipe[1]);
	sleep_ms(100);
	_exit(sChildFailures > 0 ? 1 : 0);
}


static void
part_pid_zap(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t pid = spawn(init_leaves_child, NULL);
	close(sPipe[1]);
	expect_child(pid, "pid 1");
	// the second team ends with pid 1: its end of the pipe closes
	int flags = fcntl(sPipe[0], F_GETFL);
	fcntl(sPipe[0], F_SETFL, flags | O_NONBLOCK);
	long result = -EAGAIN;
	for (int i = 0; i < 500 && result == -EAGAIN; i++) {
		char byte;
		result = call(read(sPipe[0], &byte, 1));
		if (result == -EAGAIN)
			sleep_ms(10);
	}
	cexpect(result, 0, "the second team's end of the pipe (EOF)");
	cexpect(call(fork()), -ENOMEM, "fork() into a namespace without pid 1");
}


// #pragma mark - pid_proc


static void*
thread_sleeps(void* cookie)
{
	*(pid_t*)cookie = (pid_t)syscall(SYS_gettid);
	for (;;)
		pause();
	return NULL;
}


static void
proc_second(void* cookie)
{
	close(sPipe[0]);
	char byte = 'r';
	if (write(sPipe[1], &byte, 1) != 1)
		sChildFailures++;
	for (;;)
		pause();
}


static void
proc_inside(void* cookie)
{
	char proc[4200];
	snprintf(proc, sizeof(proc), "%s/proc", sBase);
	cexpect(call(mount("none", "/", NULL, MS_REC | MS_PRIVATE, NULL)), 0,
		"making the mounts private");
	cexpect(call(mount("proc", proc, "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC,
		NULL)), 0, "mount(proc)");

	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t second = spawn(proc_second, NULL);
	char byte;
	if (read(sPipe[0], &byte, 1) != 1)
		sChildFailures++;
	cexpect(second, 2, "the second team");
	pid_t tid = 0;
	pthread_t thread;
	pthread_create(&thread, NULL, thread_sleeps, &tid);
	for (int i = 0; i < 100 && tid == 0; i++)
		sleep_ms(10);

	char path[4300], link[64];
	snprintf(path, sizeof(path), "%s/self", proc);
	ssize_t length = readlink(path, link, sizeof(link) - 1);
	link[length > 0 ? length : 0] = '\0';
	cexpect_true(strcmp(link, "1") == 0, "proc/self is \"1\"");

	int count = 0, large = 0;
	DIR* dir = opendir(proc);
	if (dir != NULL) {
		struct dirent* entry;
		while ((entry = readdir(dir)) != NULL) {
			char* end;
			long pid = strtol(entry->d_name, &end, 10);
			if (*end != '\0' || end == entry->d_name)
				continue;
			count++;
			if (pid > 2)
				large++;
		}
		closedir(dir);
	}
	cexpect(count, 2, "pid directories in the listing");
	cexpect(large, 0, "pid directories of teams outside");

	snprintf(path, sizeof(path), "%s/1/status", proc);
	cexpect(status_field(path, "Pid"), 1, "1/status Pid");
	cexpect(status_field(path, "PPid"), 0, "1/status PPid");
	snprintf(path, sizeof(path), "%s/2/status", proc);
	cexpect(status_field(path, "PPid"), 1, "2/status PPid");
	snprintf(path, sizeof(path), "%s/2/stat", proc);
	FILE* file = fopen(path, "re");
	int statPid = -1, statParent = -1;
	if (file != NULL) {
		if (fscanf(file, "%d %*s %*c %d", &statPid, &statParent) != 2)
			statPid = -2;
		fclose(file);
	}
	cexpect(statPid, 2, "2/stat pid");
	cexpect(statParent, 1, "2/stat ppid");

	snprintf(path, sizeof(path), "%s/self/task", proc);
	count = 0;
	int sawThread = 0, sawMain = 0;
	dir = opendir(path);
	if (dir != NULL) {
		struct dirent* entry;
		while ((entry = readdir(dir)) != NULL) {
			if (entry->d_name[0] == '.')
				continue;
			count++;
			long id = strtol(entry->d_name, NULL, 10);
			sawMain |= id == 1;
			sawThread |= id == tid;
		}
		closedir(dir);
	}
	cexpect(count, 2, "self/task entries");
	cexpect(sawMain && sawThread, 1, "self/task names 1 and the thread");
	snprintf(path, sizeof(path), "%s/%d", proc, (int)(intptr_t)cookie);
	struct stat st;
	cexpect(call(stat(path, &st)), -ENOENT, "a pid outside in proc");
	kill(second, SIGKILL);
	waitpid(second, NULL, 0);
	_exit(sChildFailures > 0 ? 1 : 0);
}


static void
part_pid_proc(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID | CLONE_NEWNS)))
		return;
	pid_t outside = getpid();
	pid_t pid = spawn(proc_inside, (void*)(intptr_t)outside);
	expect_child(pid, "the checks inside");
}


// #pragma mark - pid_tid


static void*
thread_waits_for_signal(void* cookie)
{
	*(pid_t*)cookie = (pid_t)syscall(SYS_gettid);
	for (int i = 0; i < 500 && sSignals == 0; i++)
		sleep_ms(10);
	return NULL;
}


static void
tid_inside(void* cookie)
{
	handle(SIGUSR1);
	pid_t tid = 0;
	pthread_t thread;
	pthread_create(&thread, NULL, thread_waits_for_signal, &tid);
	for (int i = 0; i < 100 && tid == 0; i++)
		sleep_ms(10);
	cexpect_true(tid > 1 && tid < 100, "the thread's gettid() is small");
	cexpect(call(syscall(SYS_tgkill, 1, tid, SIGUSR1)), 0,
		"tgkill(1, tid, SIGUSR1)");
	pthread_join(thread, NULL);
	cexpect(sSignalTid, tid, "the thread that ran the handler");
	cexpect(call(syscall(SYS_tgkill, 1, 4000000, SIGUSR1)), -ESRCH,
		"tgkill() of a tid that does not exist inside");
}


static void
part_pid_tid(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid_t pid = spawn(tid_inside, NULL);
	expect_child(pid, "the checks inside");
}


// #pragma mark - pid_setns


static int sGo[2], sBack[2];


static void
setns_init(void* cookie)
{
	// waits until told to go on, then checks setns() of a namespace above
	char byte;
	if (read(sGo[0], &byte, 1) != 1)
		sChildFailures++;
	int above = open("/proc/self/ns/pid", O_RDONLY | O_CLOEXEC);
	cexpect_true(above >= 0, "open(ns/pid) inside");
	cexpect(call(unshare(CLONE_NEWPID)), 0, "a namespace below");
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(getpid(), 1, "pid 1 of the namespace below");
		cexpect(call(setns(above, CLONE_NEWPID)), -EINVAL,
			"setns() of the namespace above");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	expect_child(pid, "the namespace below");
}


static void
part_pid_setns(void)
{
	if (pipe(sGo) != 0 || pipe(sBack) != 0)
		sChildFailures++;
	// Q: outside, joins later
	pid_t outsider = fork();
	if (outsider == 0) {
		// only the read end: if the namespaces cannot be made (an old
		// Renguin), the writer's exit ends the wait
		close(sBack[1]);
		close(sGo[0]);
		close(sGo[1]);
		sChildFailures = 0;
		pid_t init;
		if (read(sBack[0], &init, sizeof(init)) != sizeof(init))
			_exit(1);
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)init);
		int userFD = open(path, O_RDONLY | O_CLOEXEC);
		snprintf(path, sizeof(path), "/proc/%d/ns/pid", (int)init);
		int pidFD = open(path, O_RDONLY | O_CLOEXEC);
		cexpect_true(userFD >= 0 && pidFD >= 0, "open(ns/user, ns/pid)");
		long own = ns_inode("self", "pid");
		char initName[16];
		snprintf(initName, sizeof(initName), "%d", (int)init);
		long target = ns_inode(initName, "pid");
		cexpect(call(setns(pidFD, CLONE_NEWPID)), -EPERM,
			"setns() without the capability");
		cexpect(call(setns(userFD, CLONE_NEWUSER)), 0, "setns(ns/user)");
		cexpect(call(setns(pidFD, CLONE_NEWNS)), -EINVAL,
			"setns(ns/pid, CLONE_NEWNS)");
		cexpect(call(setns(pidFD, CLONE_NEWPID)), 0,
			"setns(ns/pid, CLONE_NEWPID)");
		cexpect(ns_inode("self", "pid"), own, "ns/pid after setns()");
		cexpect(ns_inode("self", "pid_for_children"), target,
			"pid_for_children after setns()");
		pid_t child = fork();
		if (child == 0) {
			sChildFailures = 0;
			cexpect(getpid(), 2, "the next number of the namespace");
			cexpect(getppid(), 0, "getppid() of a parent outside");
			_exit(sChildFailures > 0 ? 1 : 0);
		}
		expect_child(child, "the child made in the namespace");
		_exit(sChildFailures > 0 ? 1 : 0);
	}

	close(sBack[0]);
	if (!entered(enter_user_namespace(CLONE_NEWPID))) {
		close(sBack[1]);
		expect_child(outsider, "the team that joins");
		return;
	}
	pid_t init = spawn(setns_init, NULL);
	if (write(sBack[1], &init, sizeof(init)) != sizeof(init))
		sChildFailures++;
	expect_child(outsider, "the team that joins");
	char byte = 'g';
	if (write(sGo[1], &byte, 1) != 1)
		sChildFailures++;
	expect_child(init, "pid 1");
}


// #pragma mark - pid_clone


static void
part_pid_clone(void)
{
	if (!entered(enter_user_namespace(0)))
		return;
	fflush(stdout);
	long pid = syscall(SYS_clone, CLONE_NEWPID | SIGCHLD, 0, 0, 0, 0);
	if (pid == 0)
		_exit(getpid() == 1 && getppid() == 0 ? 0 : 1);
	cexpect_true(pid > 1, "clone(CLONE_NEWPID)");
	expect_child((pid_t)pid, "the clone()d pid 1");

	struct clone_args_ args;
	memset(&args, 0, sizeof(args));
	args.flags = CLONE_NEWPID;
	args.exit_signal = SIGCHLD;
	pid = syscall(SYS_clone3, &args, sizeof(args));
	if (pid == 0)
		_exit(getpid() == 1 ? 0 : 1);
	cexpect_true(pid > 1, "clone3(CLONE_NEWPID)");
	expect_child((pid_t)pid, "the clone3()d pid 1");

	memset(&args, 0, sizeof(args));
	args.flags = CLONE_NEWPID | CLONE_THREAD | CLONE_SIGHAND | CLONE_VM;
	cexpect(call(syscall(SYS_clone3, &args, sizeof(args))), -EINVAL,
		"clone3(CLONE_NEWPID | CLONE_THREAD)");
}


// #pragma mark - review fix round (PR A)


static volatile int sStopForking;


static void*
fork_loop(void* cookie)
{
	int* forks = (int*)cookie;
	while (!sStopForking && *forks < 400) {
		pid_t pid = fork();
		if (pid == 0)
			_exit(0);
		if (pid > 0) {
			waitpid(pid, NULL, 0);
			(*forks)++;
		}
	}
	return NULL;
}


static void
init_sleeps(void* cookie)
{
	for (;;)
		pause();
}


static void
part_fix_threads(void)
{
	if (pipe(sPipe) != 0)
		sChildFailures++;
	if (!entered(enter_user_namespace(0)))
		return;
	pid_t holder = fork();
	if (holder == 0) {
		close(sPipe[0]);
		if (unshare(CLONE_NEWPID) != 0)
			_exit(1);
		pid_t init = spawn(init_sleeps, NULL);
		if (write(sPipe[1], &init, sizeof(init)) != sizeof(init))
			_exit(1);
		int status;
		waitpid(init, &status, 0);
		_exit(0);
	}
	pid_t init = -1;
	if (read(sPipe[0], &init, sizeof(init)) != sizeof(init))
		sChildFailures++;
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/pid", (int)init);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	cexpect_true(fd >= 0, "open(ns/pid)");

	int forks = 0;
	pthread_t thread;
	pthread_create(&thread, NULL, fork_loop, &forks);
	cexpect(call(unshare(CLONE_NEWPID)), 0,
		"unshare(CLONE_NEWPID) while another thread forks");
	if (!sHost) {
		// Renguin only: Linux allows it (Renguin's deviation, as for user
		// namespaces: the team's pid_for_children changes under its other
		// threads' forks)
		cexpect(call(setns(fd, CLONE_NEWPID)), -EINVAL,
			"setns(CLONE_NEWPID) from a multi-threaded team");
	}
	sleep_ms(200);
	sStopForking = 1;
	pthread_join(thread, NULL);
	cexpect_true(forks > 0, "the forks went on");
	close(fd);
	kill(init, SIGKILL);
	expect_child(holder, "the namespace's holder");
}


static void
sigign_inside(void* cookie)
{
	signal(SIGCHLD, SIG_IGN);
	int failures = 0;
	long error = 0;
	for (int i = 0; i < 4200; i++) {
		pid_t pid = fork();
		if (pid == 0)
			_exit(0);
		if (pid < 0) {
			failures++;
			error = -errno;
			break;
		}
		// let it end; with SIGCHLD ignored nobody waits
		if ((i & 63) == 63)
			sleep_ms(5);
	}
	cexpect(failures, 0, "forks that failed");
	if (failures > 0)
		printf("FAIL %s: the error was %ld\n", sPart, error);
}


static void
part_fix_sigign(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid_t pid = spawn(sigign_inside, NULL);
	int status = -1;
	// many forks: up to two minutes
	for (int i = 0; i < 12000; i++) {
		if (waitpid(pid, &status, WNOHANG) == pid)
			break;
		sleep_ms(10);
	}
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 0, 1,
		"the forks inside");
}


static void
sigqueue_pid_1(void* cookie)
{
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	info.si_signo = SIGKILL;
	info.si_code = SI_QUEUE;
	info.si_pid = getpid();
	info.si_uid = getuid();
	cexpect(call(syscall(SYS_rt_sigqueueinfo, 1, SIGKILL, &info)), 0,
		"rt_sigqueueinfo(1, SIGKILL)");
	cexpect(call(syscall(SYS_rt_tgsigqueueinfo, 1, 1, SIGKILL, &info)), 0,
		"rt_tgsigqueueinfo(1, 1, SIGKILL)");
}


static void
init_survives(void* cookie)
{
	pid_t pid = spawn(sigqueue_pid_1, NULL);
	expect_child(pid, "the sender");
	sleep_ms(100);
	// still here
}


static void
part_fix_sigqueue(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid_t pid = spawn(init_survives, NULL);
	expect_child(pid, "pid 1 after rt_sigqueueinfo(SIGKILL)");
}


static volatile int sTimerFired;


static void
timer_function(union sigval value)
{
	sTimerFired = 1;
}


static void
timer_inside(void* cookie)
{
	struct sigevent event;
	memset(&event, 0, sizeof(event));
	event.sigev_notify = SIGEV_THREAD;
	event.sigev_notify_function = timer_function;
	timer_t timer;
	cexpect(call(timer_create(CLOCK_MONOTONIC, &event, &timer)), 0,
		"timer_create(SIGEV_THREAD)");
	struct itimerspec spec;
	memset(&spec, 0, sizeof(spec));
	spec.it_value.tv_nsec = 20 * 1000000;
	cexpect(call(timer_settime(timer, 0, &spec, NULL)), 0, "timer_settime()");
	for (int i = 0; i < 200 && !sTimerFired; i++)
		sleep_ms(10);
	cexpect(sTimerFired, 1, "the timer fired");
}


static void
part_fix_timer(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid_t pid = spawn(timer_inside, NULL);
	expect_child(pid, "the checks inside");
}


static void
lock_holder(void* cookie)
{
	int fd = *(int*)cookie;
	struct flock lock;
	memset(&lock, 0, sizeof(lock));
	lock.l_type = F_WRLCK;
	lock.l_whence = SEEK_SET;
	lock.l_len = 1;
	if (fcntl(fd, F_SETLK, &lock) != 0)
		_exit(2);
	char byte = 'r';
	if (write(sPipe[1], &byte, 1) != 1)
		_exit(3);
	pause();
}


static void
ids_inside(void* cookie)
{
	char path[4200];
	snprintf(path, sizeof(path), "%s/lockfile", sBase);
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t holder = spawn(lock_holder, &fd);
	char byte;
	if (read(sPipe[0], &byte, 1) != 1)
		sChildFailures++;
	struct flock lock;
	memset(&lock, 0, sizeof(lock));
	lock.l_type = F_WRLCK;
	lock.l_whence = SEEK_SET;
	lock.l_len = 1;
	cexpect(call(fcntl(fd, F_GETLK, &lock)), 0, "F_GETLK");
	cexpect(lock.l_pid, holder, "its l_pid");
	kill(holder, SIGKILL);
	waitpid(holder, NULL, 0);
	close(fd);
	unlink(path);

	int id = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0600);
	void* address = shmat(id, NULL, 0);
	struct shmid_ds stat;
	memset(&stat, 0, sizeof(stat));
	cexpect(call(shmctl(id, IPC_STAT, &stat)), 0, "IPC_STAT");
	cexpect(stat.shm_cpid, getpid(), "shm_cpid");
	cexpect(stat.shm_lpid, getpid(), "shm_lpid");
	shmdt(address);
	shmctl(id, IPC_RMID, NULL);
}


static void
part_fix_ids(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	pid_t pid = spawn(ids_inside, NULL);
	expect_child(pid, "the checks inside");
}


static pid_t sNativeParent;


static void
part_native_signal(void)
{
	if (sHost)
		return;
	// renguin_test runs this program under the native timeout
	cexpect(call(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)), 0, "no_new_privs");
	cexpect(call(kill(sNativeParent, 0)), -EPERM, "kill() of a native team");
	cexpect(call(syscall(SYS_tgkill, sNativeParent, sNativeParent, 0)),
		-EPERM, "tgkill() of a native team");
	siginfo_t info;
	memset(&info, 0, sizeof(info));
	info.si_signo = SIGCONT;
	info.si_code = SI_QUEUE;
	info.si_pid = getpid();
	info.si_uid = getuid();
	cexpect(call(syscall(SYS_rt_sigqueueinfo, sNativeParent, SIGCONT, &info)),
		-EPERM, "rt_sigqueueinfo() of a native team");
}


// #pragma mark - review fix round 2 (PR A)


static volatile int sStormStop;


/*!	Writes its TID, then sleeps on a futex until the storm ends: no CPU
	while it waits (each of 3000 threads polling every 20 ms kept one CPU
	busy, and the last threads made waited seconds to run once)
*/
static void*
storm_thread(void* cookie)
{
	*(pid_t*)cookie = (pid_t)syscall(SYS_gettid);
	while (!sStormStop) {
		syscall(SYS_futex, (int*)&sStormStop, FUTEX_WAIT_PRIVATE, 0, NULL,
			NULL, 0);
	}
	return NULL;
}


static long
storm_ms(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return now.tv_sec * 1000L + now.tv_nsec / 1000000L;
}


static void
storm_inside(void* cookie)
{
	enum { kMax = 3000 };
	long started = storm_ms();
	static pthread_t threads[kMax];
	static pid_t tids[kMax];
	int count = 0;
	int error = 0;
	pthread_attr_t attributes;
	pthread_attr_init(&attributes);
	pthread_attr_setstacksize(&attributes, 64 * 1024);
	for (; count < kMax; count++) {
		tids[count] = -1;
		int result = pthread_create(&threads[count], &attributes,
			storm_thread, &tids[count]);
		if (result != 0) {
			error = result;
			break;
		}
	}
	long created = storm_ms();
	// wait until every thread has written its TID
	for (int i = 0; i < count; i++) {
		for (int j = 0; j < 500 && tids[i] == -1; j++)
			sleep_ms(2);
	}
	int zero = 0, duplicates = 0;
	for (int i = 0; i < count; i++) {
		if (tids[i] <= 0)
			zero++;
		for (int j = 0; j < i && duplicates == 0; j++) {
			if (tids[j] == tids[i])
				duplicates++;
		}
	}
	long named = storm_ms();
	sStormStop = 1;
	syscall(SYS_futex, (int*)&sStormStop, FUTEX_WAKE_PRIVATE, INT_MAX, NULL,
		NULL, 0);
	for (int i = 0; i < count; i++)
		pthread_join(threads[i], NULL);
	long joined = storm_ms();
	char text[200];
	snprintf(text, sizeof(text), "libc-ns thread_storm: %d threads (error %d); "
		"created %ld ms, TIDs %ld ms, joined %ld ms\n", count, error,
		created - started, named - created, joined - named);
	log_failure(text);
	cexpect(zero, 0, "threads with a TID of 0 or none");
	cexpect(duplicates, 0, "TIDs given twice");
	cexpect_true(count > 10, "threads made");
	if (count < kMax)
		cexpect(error, EAGAIN, "the creation that failed");
}


static void
part_thread_storm(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWPID)))
		return;
	long started = storm_ms();
	pid_t pid = spawn(storm_inside, NULL);
	expect_child(pid, "the threads inside");
	char text[120];
	snprintf(text, sizeof(text), "libc-ns thread_storm: part %ld ms\n",
		storm_ms() - started);
	log_failure(text);
}


static volatile sig_atomic_t sUsr2;


static void
count_usr2(int signal)
{
	sUsr2++;
}


static void
sibling_counts_usr2(void* cookie)
{
	signal(SIGUSR2, count_usr2);
	char byte = 'r';
	if (write(sPipe[1], &byte, 1) != 1)
		_exit(3);
	for (int i = 0; i < 300 && sUsr2 == 0; i++)
		sleep_ms(10);
	_exit(sUsr2 > 0 ? 0 : 1);
}


static void
part_kill_all(void)
{
	if (sHost)
		return;
	// the main test process counts SIGUSR2 too (main()); the native
	// timeout renguin_test runs this under must not get it
	signal(SIGUSR2, count_usr2);
	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t sibling = spawn(sibling_counts_usr2, NULL);
	char byte;
	if (read(sPipe[0], &byte, 1) != 1)
		sChildFailures++;
	cexpect(call(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)), 0, "no_new_privs");
	cexpect(call(kill(-1, SIGUSR2)), 0, "kill(-1, SIGUSR2) of a confined team");
	expect_child(sibling, "the Linux sibling got SIGUSR2");
	cexpect(sUsr2, 0, "the caller itself got it");
	cexpect(call(kill(sNativeParent, 0)), -EPERM,
		"the native parent is still there (kill(0) EPERM, not ESRCH)");
}


// #pragma mark - the other kinds (PR B)


/*!	A team outside joins the namespace of \a kind of the team \a target
	(after its user namespace) through /proc/<pid>/ns/<kind>, then runs
	\a check. Returns its exit status (0: passed).
*/
static int sJoinPipe[2];


static void
join_and_check(const char* kind, int type, void (*check)(void))
{
	pid_t target;
	if (read(sJoinPipe[0], &target, sizeof(target)) != sizeof(target))
		_exit(1);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)target);
	int userFD = open(path, O_RDONLY | O_CLOEXEC);
	snprintf(path, sizeof(path), "/proc/%d/ns/%s", (int)target, kind);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	cexpect_true(userFD >= 0 && fd >= 0, "open(ns/user, ns/<kind>)");
	char link[64], want[64];
	ssize_t length = readlink(path, link, sizeof(link) - 1);
	link[length > 0 ? length : 0] = '\0';
	struct stat st;
	fstat(fd, &st);
	snprintf(want, sizeof(want), "%s:[%lu]", kind, (unsigned long)st.st_ino);
	cexpect_true(strcmp(link, want) == 0, "the link names the inode");
	cexpect(call(setns(fd, type)), -EPERM,
		"setns() without the user namespace");
	cexpect(call(setns(userFD, CLONE_NEWUSER)), 0, "setns(ns/user)");
	cexpect(call(setns(fd, type == CLONE_NEWIPC ? CLONE_NEWUTS
		: CLONE_NEWIPC)), -EINVAL, "setns() with the wrong type");
	cexpect(call(setns(fd, type)), 0, "setns(ns/<kind>)");
	snprintf(path, sizeof(path), "/proc/self/ns/%s", kind);
	struct stat self;
	stat(path, &self);
	cexpect(self.st_ino == st.st_ino, 1, "ns/<kind> after setns()");
	check();
}


//! Forks the team that joins; the caller writes its pid to sJoinPipe
static pid_t
spawn_joiner(const char* kind, int type, void (*check)(void))
{
	if (pipe(sJoinPipe) != 0)
		return -1;
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		close(sJoinPipe[1]);
		sChildFailures = 0;
		join_and_check(kind, type, check);
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	close(sJoinPipe[0]);
	return pid;
}


static void
let_join(pid_t joiner)
{
	pid_t self = getpid();
	if (write(sJoinPipe[1], &self, sizeof(self)) != sizeof(self))
		sChildFailures++;
	close(sJoinPipe[1]);
	expect_child(joiner, "the team that joins");
}


static void
abandon_join(pid_t joiner)
{
	close(sJoinPipe[1]);
	expect_child(joiner, "the team that joins");
}


// uts


static void*
thread_sleeps_briefly(void* cookie)
{
	*(pid_t*)cookie = (pid_t)syscall(SYS_gettid);
	sleep_ms(300);
	return NULL;
}


static void
check_uts_joined(void)
{
	struct utsname names;
	uname(&names);
	cexpect_true(strcmp(names.nodename, "rg-uts") == 0,
		"uname() after setns() names the namespace's host");
}


static void
part_uts(void)
{
	struct utsname outer;
	uname(&outer);
	cexpect(call(sethostname("rg-uts", 6)), -EPERM,
		"sethostname() without the capability");
	pid_t joiner = spawn_joiner("uts", CLONE_NEWUTS, check_uts_joined);
	if (!entered(enter_user_namespace(CLONE_NEWUTS))) {
		abandon_join(joiner);
		return;
	}
	struct utsname names;
	uname(&names);
	cexpect_true(strcmp(names.nodename, outer.nodename) == 0,
		"the names start as the outer ones");
	char long_name[65];
	memset(long_name, 'x', sizeof(long_name));
	cexpect(call(sethostname(long_name, 65)), -EINVAL, "65 bytes");
	if (!sHost) {
		// Renguin only: unshare() of these kinds from a multi-threaded
		// team is EINVAL (a deviation: Linux changes the calling thread's)
		pid_t tid = 0;
		pthread_t thread;
		pthread_create(&thread, NULL, thread_sleeps_briefly, &tid);
		for (int i = 0; i < 100 && tid == 0; i++)
			sleep_ms(10);
		cexpect(call(unshare(CLONE_NEWUTS)), -EINVAL,
			"unshare(CLONE_NEWUTS) from a multi-threaded team");
		pthread_join(thread, NULL);
	}
	cexpect(call(sethostname("rg-uts", 6)), 0, "sethostname()");
	cexpect(call(setdomainname("rg-domain", 9)), 0, "setdomainname()");
	uname(&names);
	cexpect_true(strcmp(names.nodename, "rg-uts") == 0, "uname() nodename");
	cexpect_true(strcmp(names.domainname, "rg-domain") == 0,
		"uname() domainname");
	int fd = open("/proc/sys/kernel/hostname", O_RDONLY | O_CLOEXEC);
	char text[80] = "";
	if (fd >= 0) {
		ssize_t length = read(fd, text, sizeof(text) - 1);
		text[length > 0 ? length : 0] = '\0';
		close(fd);
	}
	cexpect_true(strcmp(text, "rg-uts\n") == 0,
		"/proc/sys/kernel/hostname");
	// a team outside still has the outer name
	pid_t pid = fork();
	if (pid == 0) {
		// a fork()ed child is in the namespace too
		struct utsname child;
		uname(&child);
		_exit(strcmp(child.nodename, "rg-uts") == 0 ? 0 : 1);
	}
	expect_child(pid, "a child shares the names");
	let_join(joiner);
}


// ipc


static const key_t kKey = 0x52470001;


static void
check_ipc_joined(void)
{
	int id = shmget(kKey, 4096, 0);
	cexpect_true(id >= 0, "shmget(key) after setns() finds the object");
}


static void
part_ipc(void)
{
	int outer = shmget(kKey, 4096, IPC_CREAT | 0600);
	cexpect_true(outer >= 0, "shmget() outside");
	int outerMsg = msgget(kKey, IPC_CREAT | 0600);
	pid_t joiner = spawn_joiner("ipc", CLONE_NEWIPC, check_ipc_joined);
	if (!entered(enter_user_namespace(CLONE_NEWIPC))) {
		abandon_join(joiner);
		shmctl(outer, IPC_RMID, NULL);
		msgctl(outerMsg, IPC_RMID, NULL);
		return;
	}
	cexpect(call(shmget(kKey, 4096, 0)), -ENOENT,
		"shmget() of the outer key inside");
	struct shmid_ds stat;
	if (!sHost) {
		// Linux's IDs are per namespace and may coincide; Renguin's are the
		// host's, and the outer one is not the namespace's
		cexpect(call(shmctl(outer, IPC_STAT, &stat)), -EINVAL,
			"IPC_STAT of an ID from outside");
		cexpect(call(msgctl(outerMsg, IPC_RMID, NULL)), -EINVAL,
			"IPC_RMID of a queue from outside");
	}
	int inner = shmget(kKey, 4096, IPC_CREAT | IPC_EXCL | 0600);
	cexpect_true(inner >= 0, "the same key makes a new object inside");
	cexpect(call(shmget(kKey, 4096, IPC_CREAT | IPC_EXCL | 0600)), -EEXIST,
		"IPC_EXCL of it again");
	cexpect(call(shmget(kKey, 4096, 0)), inner, "shmget() finds it");
	memset(&stat, 0, sizeof(stat));
	cexpect(call(shmctl(inner, IPC_STAT, &stat)), 0, "IPC_STAT inside");
	cexpect(stat.shm_perm.__key, kKey, "its key");
	int sem = semget(kKey, 1, IPC_CREAT | 0600);
	int msg = msgget(kKey, IPC_CREAT | 0600);
	cexpect_true(sem >= 0 && msg >= 0, "semget() and msgget() inside");
	cexpect(call(semget(kKey, 1, 0)), sem, "semget() finds it");
	let_join(joiner);
	shmctl(inner, IPC_RMID, NULL);
	semctl(sem, 0, IPC_RMID);
	msgctl(msg, IPC_RMID, NULL);
	cexpect(call(shmget(kKey, 4096, 0)), -ENOENT, "the key after IPC_RMID");
	// the outer objects go from outside (remove_outer_ipc())
}


static void
remove_outer_ipc(void)
{
	int id = shmget(kKey, 4096, 0);
	if (id >= 0)
		shmctl(id, IPC_RMID, NULL);
	id = msgget(kKey, 0);
	if (id >= 0)
		msgctl(id, IPC_RMID, NULL);
}


// net


static int
only_loopback(void)
{
	struct if_nameindex* names = if_nameindex();
	if (names == NULL)
		return 0;
	int count = 0, loopback = 0;
	for (struct if_nameindex* name = names; name->if_index != 0; name++) {
		count++;
		loopback += strcmp(name->if_name, "lo") == 0;
	}
	if_freenameindex(names);
	return count == 1 && loopback == 1;
}


static void
check_net_joined(void)
{
	cexpect(only_loopback(), 1, "the loopback interface only, after setns()");
}


static void
loopback_up(void)
{
	// a new Linux network namespace's lo is down; Renguin's is up
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	struct ifreq request;
	memset(&request, 0, sizeof(request));
	strcpy(request.ifr_name, "lo");
	if (ioctl(fd, SIOCGIFFLAGS, &request) == 0
		&& (request.ifr_flags & IFF_UP) == 0) {
		request.ifr_flags |= IFF_UP;
		cexpect(call(ioctl(fd, SIOCSIFFLAGS, &request)), 0, "lo up");
	}
	close(fd);
}


static void
abstract_address(struct sockaddr_un* address, socklen_t* length,
	const char* name)
{
	memset(address, 0, sizeof(*address));
	address->sun_family = AF_UNIX;
	size_t nameLength = strlen(name);
	memcpy(address->sun_path + 1, name, nameLength);
	*length = offsetof(struct sockaddr_un, sun_path) + 1 + nameLength;
}


static void
part_net(void)
{
	char name[64];
	snprintf(name, sizeof(name), "rg-libc-ns-%d", (int)getpid());
	struct sockaddr_un unixAddress;
	socklen_t unixLength;
	abstract_address(&unixAddress, &unixLength, name);
	int outer = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(bind(outer, (struct sockaddr*)&unixAddress, unixLength)), 0,
		"bind() of an abstract name outside");
	listen(outer, 4);

	pid_t joiner = spawn_joiner("net", CLONE_NEWNET, check_net_joined);
	if (!entered(enter_user_namespace(CLONE_NEWNET))) {
		abandon_join(joiner);
		return;
	}
	cexpect(only_loopback(), 1, "the loopback interface only");
	loopback_up();

	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_in address;
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons(80);
	inet_pton(AF_INET, "192.0.2.1", &address.sin_addr);
	cexpect(call(connect(fd, (struct sockaddr*)&address, sizeof(address))),
		-ENETUNREACH, "connect() off the host");
	close(fd);
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	address.sin_port = 0;
	cexpect(call(bind(fd, (struct sockaddr*)&address, sizeof(address))),
		-EADDRNOTAVAIL, "bind() to an address the namespace has not");
	address.sin_port = htons(53);
	cexpect(call(sendto(fd, "x", 1, 0, (struct sockaddr*)&address,
		sizeof(address))), -ENETUNREACH, "sendto() off the host");
	close(fd);

	// TCP over loopback inside
	int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(address);
	cexpect(call(bind(listener, (struct sockaddr*)&address, sizeof(address))),
		0, "bind(127.0.0.1)");
	listen(listener, 4);
	getsockname(listener, (struct sockaddr*)&address, &length);
	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(fd, (struct sockaddr*)&address, sizeof(address))),
		0, "connect() over loopback");
	int accepted = accept(listener, NULL, NULL);
	cexpect_true(accepted >= 0, "accept()");
	close(accepted);
	close(fd);
	close(listener);

	// abstract AF_UNIX names are the namespace's own
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(fd, (struct sockaddr*)&unixAddress, unixLength)),
		-ECONNREFUSED, "connect() to an abstract name bound outside");
	close(fd);
	int inner = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(bind(inner, (struct sockaddr*)&unixAddress, unixLength)), 0,
		"bind() of the same abstract name inside");
	struct sockaddr_un bound;
	socklen_t boundLength = sizeof(bound);
	getsockname(inner, (struct sockaddr*)&bound, &boundLength);
	cexpect_true(boundLength == unixLength
		&& memcmp(&bound, &unixAddress, unixLength) == 0,
		"getsockname() gives the name as bound");
	listen(inner, 4);
	fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(fd, (struct sockaddr*)&unixAddress, unixLength)), 0,
		"connect() to it inside");
	close(fd);
	close(inner);

	if (!sHost) {
		cexpect(call(socket(AF_INET, SOCK_RAW | SOCK_CLOEXEC, IPPROTO_ICMP)),
			-EPERM, "a raw socket");
	}
	let_join(joiner);
	close(outer);
}


// cgroup


static void
check_cgroup_joined(void)
{
}


static void
part_cgroup(void)
{
	struct stat before;
	stat("/proc/self/ns/cgroup", &before);
	pid_t joiner = spawn_joiner("cgroup", CLONE_NEWCGROUP,
		check_cgroup_joined);
	if (!entered(enter_user_namespace(CLONE_NEWCGROUP))) {
		abandon_join(joiner);
		return;
	}
	struct stat after;
	stat("/proc/self/ns/cgroup", &after);
	cexpect_true(after.st_ino != before.st_ino, "a new ns/cgroup");
	int fd = open("/proc/self/cgroup", O_RDONLY | O_CLOEXEC);
	char text[256] = "";
	if (fd >= 0) {
		ssize_t length = read(fd, text, sizeof(text) - 1);
		text[length > 0 ? length : 0] = '\0';
		close(fd);
	}
	cexpect_true(strcmp(text, "0::/\n") == 0, "/proc/self/cgroup");
	let_join(joiner);
}


// #pragma mark - review fix round 2 (PR B)


static int loopback_socket(int type, struct sockaddr_in* address);


static void
net_unbound_inside(void)
{
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(listen(fd, 4)), 0, "listen() of a socket never bound");
	struct sockaddr_in local;
	socklen_t length = sizeof(local);
	memset(&local, 0, sizeof(local));
	getsockname(fd, (struct sockaddr*)&local, &length);
	cexpect(ntohl(local.sin_addr.s_addr), INADDR_LOOPBACK,
		"its local address");
	close(fd);
	// R5: to a port the namespace bound (one it did not is refused)
	struct sockaddr_in to;
	int receiver = loopback_socket(SOCK_DGRAM, &to);
	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	sendto(fd, "x", 1, 0, (struct sockaddr*)&to, sizeof(to));
	close(receiver);
	length = sizeof(local);
	memset(&local, 0, sizeof(local));
	getsockname(fd, (struct sockaddr*)&local, &length);
	cexpect(ntohl(local.sin_addr.s_addr), INADDR_LOOPBACK,
		"the local address after sendto() unbound");
	close(fd);
}


static void
part_net_unbound(void)
{
	if (sHost)
		return;
	if (!entered(enter_user_namespace(CLONE_NEWNET)))
		return;
	net_unbound_inside();
}


static volatile int sRaceInSyscall;
static volatile int sRacePaused = 1;
static volatile int sRaceStop;
static volatile uintptr_t sRaceStack;


static void*
race_writer(void* cookie)
{
	// a Haiku sockaddr_in of 8.8.8.8:53 (sin_len, sin_family AF_INET 1)
	unsigned char pattern[16] = { 16, 1, 0, 53, 8, 8, 8, 8 };
	while (!sRaceStop) {
		if (!sRaceInSyscall) {
			sRacePaused = 1;
			continue;
		}
		sRacePaused = 0;
		uintptr_t top = sRaceStack - 128;
		for (uintptr_t at = top - 16; at >= top - 1536 && sRaceInSyscall;
				at -= 8) {
			memcpy((void*)at, pattern, 16);
		}
	}
	sRacePaused = 1;
	return NULL;
}


static long
raw_connect(int fd, const void* address, int length)
{
	long result;
	__asm__ volatile("syscall" : "=a"(result)
		: "0"(42L), "D"((long)fd), "S"(address), "d"((long)length)
		: "rcx", "r11", "memory");
	return result;
}


static void
part_net_race(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWNET)))
		return;
	loopback_up();
	// R5: to a port the namespace bound (one it did not is refused)
	struct sockaddr_in to;
	int receiver = loopback_socket(SOCK_DGRAM, &to);
	pthread_t writer;
	pthread_create(&writer, NULL, race_writer, NULL);
	int escaped = 0, connected = 0;
	for (int i = 0; i < 3000; i++) {
		int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		volatile char marker;
		sRaceStack = (uintptr_t)&marker;
		sRaceInSyscall = 1;
		long result = raw_connect(fd, &to, sizeof(to));
		sRaceInSyscall = 0;
		while (!sRacePaused)
			;
		if (result == 0) {
			connected++;
			struct sockaddr_in peer;
			socklen_t length = sizeof(peer);
			memset(&peer, 0, sizeof(peer));
			getpeername(fd, (struct sockaddr*)&peer, &length);
			if (ntohl(peer.sin_addr.s_addr) != INADDR_LOOPBACK)
				escaped++;
		}
		close(fd);
	}
	sRaceStop = 1;
	pthread_join(writer, NULL);
	close(receiver);
	cexpect(escaped, 0, "connects that reached an address off the host");
	cexpect_true(connected > 0, "connects to loopback");
}


static volatile uintptr_t sRaceSp;


//! connect() by raw syscall; the stack pointer at the call goes to sRaceSp
static long
raw_connect_sp(int fd, const void* address, int length)
{
	long result;
	// the store goes straight to sRaceSp, before the syscall (an "=m"
	// output may be a temporary that is copied after the asm)
	__asm__ volatile("movq %%rsp, (%[sp])\n\tsyscall"
		: "=a"(result)
		: "0"(42L), "D"((long)fd), "S"(address), "d"((long)length),
			[sp] "r"(&sRaceSp)
		: "rcx", "r11", "memory");
	return result;
}


/*!	Renguin's scratch space starts 128 bytes below the stack pointer (the
	red zone) and gives out 16-byte aligned blocks downwards
	(renguin_scratch_alloc()). The writer watches the blocks from 512 bytes
	below the stack pointer up to the red zone while the call runs, and
	replaces a value of the kernel's as soon as it appears there: a Haiku
	sockaddr_in of 127.0.0.1 (the local address the old ENETUNREACH check
	read back) by 0.0.0.0, a Haiku sockaddr of AF_UNSPEC (the old undo's
	address) by 8.8.8.8:53. On Linux, and with the fix, nothing reads them
	back.
*/
static void*
race_writer_reactive(void* cookie)
{
	// Haiku's sockaddr and sockaddr_in are 32 bytes (sa_len 32)
	static const unsigned char kAny[16] = { 32, 1, 0, 53, 0, 0, 0, 0 };
	static const unsigned char kOff[16] = { 32, 1, 0, 53, 8, 8, 8, 8 };
	while (!sRaceStop) {
		uintptr_t sp = sRaceSp;
		if (!sRaceInSyscall || sp == 0) {
			sRacePaused = 1;
			continue;
		}
		sRacePaused = 0;
		// every 16-byte block from 512 bytes below the stack pointer up to
		// the red zone
		uintptr_t low = (sp - 512) & ~(uintptr_t)15;
		uintptr_t high = sp - 128;
		while (sRaceInSyscall) {
			for (uintptr_t at = low; at < high; at += 16) {
				volatile unsigned char* block = (volatile unsigned char*)at;
				if (block[0] != 32)
					continue;
				// a Haiku sockaddr_in (sin_len 32, AF_INET 1) of 127.0.0.1
				if (block[1] == 1 && block[4] == 127) {
					memcpy((void*)at, kAny, 16);
				} else if (block[1] == 0) {
					// a Haiku sockaddr of AF_UNSPEC (sa_len 32, family 0)
					memcpy((void*)at, kOff, 16);
				}
			}
		}
	}
	sRacePaused = 1;
	return NULL;
}


static void
part_connect_race(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWNET)))
		return;
	loopback_up();
	sRaceStop = 0;
	sRaceInSyscall = 0;
	sRacePaused = 1;
	// R5: to a port the namespace bound (one it did not is refused)
	struct sockaddr_in to;
	int receiver = loopback_socket(SOCK_DGRAM, &to);
	pthread_t writer;
	pthread_create(&writer, NULL, race_writer_reactive, NULL);
	int unreachable = 0, escaped = 0, connected = 0;
	for (int i = 0; i < 3000; i++) {
		int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
		sRaceSp = 0;
		sRaceInSyscall = 1;
		long result = raw_connect_sp(fd, &to, sizeof(to));
		sRaceInSyscall = 0;
		while (!sRacePaused)
			;
		if (result == -ENETUNREACH)
			unreachable++;
		struct sockaddr_in peer;
		socklen_t length = sizeof(peer);
		memset(&peer, 0, sizeof(peer));
		if (getpeername(fd, (struct sockaddr*)&peer, &length) == 0) {
			if (result == 0)
				connected++;
			if (ntohl(peer.sin_addr.s_addr) != INADDR_LOOPBACK)
				escaped++;
		}
		close(fd);
	}
	sRaceStop = 1;
	pthread_join(writer, NULL);
	close(receiver);
	cexpect(unreachable, 0, "connects to loopback that failed ENETUNREACH");
	cexpect(escaped, 0, "sockets connected to an address off the host");
	cexpect_true(connected > 0, "connects to loopback");
}


static void
abstract_outside(void* cookie)
{
	struct sockaddr_un* address = (struct sockaddr_un*)cookie;
	socklen_t length = offsetof(struct sockaddr_un, sun_path) + 6;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(fd, (struct sockaddr*)address, length)),
		-ECONNREFUSED, "connect() outside to the name bound inside");
	close(fd);
}


static void
part_abstract(void)
{
	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	snprintf(address.sun_path + 1, sizeof(address.sun_path) - 1, "%05x",
		(unsigned)(getpid() & 0xfffff) ^ 0x5a5a5);
	socklen_t length = offsetof(struct sockaddr_un, sun_path) + 6;
	if (!sHost) {
		struct sockaddr_un tagged;
		memset(&tagged, 0, sizeof(tagged));
		tagged.sun_family = AF_UNIX;
		memcpy(tagged.sun_path + 1, "\x01rn00000000:x", 14);
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		cexpect(call(bind(fd, (struct sockaddr*)&tagged,
			offsetof(struct sockaddr_un, sun_path) + 15)), -EINVAL,
			"bind() outside under the namespaces' tag prefix");
		close(fd);
	}
	// the team outside is forked first, then told to try
	if (pipe(sGo) != 0)
		sChildFailures++;
	fflush(stdout);
	pid_t outside = fork();
	if (outside == 0) {
		close(sGo[1]);
		char byte;
		if (read(sGo[0], &byte, 1) != 1)
			_exit(1);
		sChildFailures = 0;
		abstract_outside(&address);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	close(sGo[0]);
	if (!entered(enter_user_namespace(CLONE_NEWNET))) {
		close(sGo[1]);
		expect_child(outside, "the team outside");
		return;
	}
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(bind(fd, (struct sockaddr*)&address, length)), 0,
		"bind() inside of a name in the autobind form");
	listen(fd, 4);
	char byte = 'g';
	if (write(sGo[1], &byte, 1) != 1)
		sChildFailures++;
	expect_child(outside, "the team outside");
	close(fd);
}


// #pragma mark - R5: loopback per network namespace, bubblewrap's loopback


static struct sockaddr_in sInsideTcp, sInsideUdp;
static struct sockaddr_in6 sHostTcp6;	// net_loopback: the host's [::1]
static char sInsideAbstract[80];
static size_t sInsideAbstractLength;


//! A socket of \a type bound to 127.0.0.1 port 0; its address in *address
static int
loopback_socket(int type, struct sockaddr_in* address)
{
	int fd = socket(AF_INET, type | SOCK_CLOEXEC, 0);
	memset(address, 0, sizeof(*address));
	address->sin_family = AF_INET;
	address->sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	socklen_t length = sizeof(*address);
	if (fd < 0 || bind(fd, (struct sockaddr*)address, sizeof(*address)) != 0
		|| getsockname(fd, (struct sockaddr*)address, &length) != 0) {
		sChildFailures++;
	}
	if (type == SOCK_STREAM)
		listen(fd, 4);
	return fd;
}


static long
try_connect(int type, const struct sockaddr_in* address)
{
	int fd = socket(AF_INET, type | SOCK_CLOEXEC, 0);
	long result = call(connect(fd, (const struct sockaddr*)address,
		sizeof(*address)));
	close(fd);
	return result;
}


static long
try_sendto(const struct sockaddr_in* address)
{
	int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	long result = call(sendto(fd, "x", 1, 0, (const struct sockaddr*)address,
		sizeof(*address)));
	close(fd);
	return result;
}


//! net_loopback: the team outside, after the namespace's services are up
static void
loopback_outside(void)
{
	char byte;
	if (read(sGo[0], &byte, 1) != 1 || read(sGo[0], &sInsideTcp,
			sizeof(sInsideTcp)) != sizeof(sInsideTcp)
		|| read(sGo[0], &sInsideUdp, sizeof(sInsideUdp)) != sizeof(sInsideUdp)
		|| read(sGo[0], &sInsideAbstractLength, sizeof(size_t))
			!= sizeof(size_t)
		|| read(sGo[0], sInsideAbstract, sInsideAbstractLength)
			!= (ssize_t)sInsideAbstractLength) {
		_exit(1);
	}
	cexpect(try_connect(SOCK_STREAM, &sInsideTcp), -ECONNREFUSED,
		"connect() from outside to a TCP port bound in the namespace");
	if (!sHost) {
		// Linux reports a UDP port nobody has later, not at sendto()
		cexpect(try_sendto(&sInsideUdp), -ECONNREFUSED,
			"sendto() from outside to a UDP port bound in the namespace");
		// the abstract name bound inside, with its tag spelled out
		struct sockaddr_un address;
		memset(&address, 0, sizeof(address));
		address.sun_family = AF_UNIX;
		memcpy(address.sun_path, sInsideAbstract, sInsideAbstractLength);
		int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
		cexpect(call(connect(fd, (struct sockaddr*)&address,
			offsetof(struct sockaddr_un, sun_path) + sInsideAbstractLength)),
			-ECONNREFUSED, "connect() from outside to the namespace's "
			"abstract name, tag included");
		close(fd);
	}
	byte = 'd';
	if (write(sBack[1], &byte, 1) != 1)
		sChildFailures++;
}


static void
part_net_loopback(void)
{
	// services on the host's loopback, bound outside
	struct sockaddr_in hostTcp, hostUdp;
	int hostTcpFd = loopback_socket(SOCK_STREAM, &hostTcp);
	int hostUdpFd = loopback_socket(SOCK_DGRAM, &hostUdp);
	// and a TCP service on the host's [::1] (IPv6 only)
	int hostTcp6Fd = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
	{
		int only = 1;
		setsockopt(hostTcp6Fd, IPPROTO_IPV6, IPV6_V6ONLY, &only,
			sizeof(only));
		memset(&sHostTcp6, 0, sizeof(sHostTcp6));
		sHostTcp6.sin6_family = AF_INET6;
		sHostTcp6.sin6_addr = in6addr_loopback;
		socklen_t length = sizeof(sHostTcp6);
		if (bind(hostTcp6Fd, (struct sockaddr*)&sHostTcp6, sizeof(sHostTcp6))
				!= 0
			|| listen(hostTcp6Fd, 4) != 0
			|| getsockname(hostTcp6Fd, (struct sockaddr*)&sHostTcp6, &length)
				!= 0) {
			sChildFailures++;
		}
	}

	if (pipe(sGo) != 0 || pipe(sBack) != 0)
		sChildFailures++;
	fflush(stdout);
	pid_t outside = fork();
	if (outside == 0) {
		close(sGo[1]);
		sChildFailures = 0;
		loopback_outside();
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	close(sGo[0]);
	if (!entered(enter_user_namespace(CLONE_NEWNET))) {
		close(sGo[1]);
		expect_child(outside, "the team outside");
		return;
	}
	loopback_up();

	// the host's services are not the namespace's
	cexpect(try_connect(SOCK_STREAM, &hostTcp), -ECONNREFUSED,
		"connect() to a TCP port bound outside");
	// PR #108 review, HIGH 1: binding the same port number in the other
	// family (another port space) does not make the host's the
	// namespace's: [::1]:P bound inside, the host's 127.0.0.1:P stays
	// refused; and the other way round
	{
		int six = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
		struct sockaddr_in6 in6;
		memset(&in6, 0, sizeof(in6));
		in6.sin6_family = AF_INET6;
		in6.sin6_addr = in6addr_loopback;
		in6.sin6_port = hostTcp.sin_port;
		cexpect(call(bind(six, (struct sockaddr*)&in6, sizeof(in6))), 0,
			"bind() of [::1] with the host's IPv4 port number");
		cexpect(try_connect(SOCK_STREAM, &hostTcp), -ECONNREFUSED,
			"connect() to the host's 127.0.0.1 port after binding it on "
			"[::1] inside");
		close(six);
		int four = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
		struct sockaddr_in in4;
		memset(&in4, 0, sizeof(in4));
		in4.sin_family = AF_INET;
		in4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		in4.sin_port = sHostTcp6.sin6_port;
		cexpect(call(bind(four, (struct sockaddr*)&in4, sizeof(in4))), 0,
			"bind() of 127.0.0.1 with the host's IPv6 port number");
		int fd = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
		cexpect(call(connect(fd, (struct sockaddr*)&sHostTcp6,
			sizeof(sHostTcp6))), -ECONNREFUSED,
			"connect() to the host's [::1] port after binding it on "
			"127.0.0.1 inside");
		close(fd);
		close(four);
	}
	if (!sHost) {
		cexpect(try_sendto(&hostUdp), -ECONNREFUSED,
			"sendto() to a UDP port bound outside");
	}

	// the namespace's own, over loopback
	struct sockaddr_in insideTcp, insideUdp;
	int listener = loopback_socket(SOCK_STREAM, &insideTcp);
	int receiver = loopback_socket(SOCK_DGRAM, &insideUdp);
	int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(fd, (struct sockaddr*)&insideTcp, sizeof(insideTcp))),
		0, "connect() to the namespace's own TCP port");
	int accepted = accept(listener, NULL, NULL);
	cexpect_true(accepted >= 0, "accept() inside");
	char text[4] = "ab";
	cexpect(call(write(fd, text, 2)), 2, "write() over the connection");
	char back[4] = "";
	cexpect(accepted >= 0 ? call(read(accepted, back, 2)) : -1, 2,
		"read() over the connection");
	close(accepted);
	close(fd);
	cexpect(try_sendto(&insideUdp), 1,
		"sendto() to the namespace's own UDP port");
	struct pollfd poller = { receiver, POLLIN, 0 };
	poll(&poller, 1, 2000);
	cexpect(call(recv(receiver, back, sizeof(back), MSG_DONTWAIT)), 1,
		"recv() of it");

	// an abstract name inside, its tagged form for the team outside
	struct sockaddr_un abstract;
	socklen_t abstractLength;
	char name[64];
	snprintf(name, sizeof(name), "rg-net-lo-%d", (int)getpid());
	abstract_address(&abstract, &abstractLength, name);
	int unixFd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(bind(unixFd, (struct sockaddr*)&abstract, abstractLength)), 0,
		"bind() of an abstract name inside");
	listen(unixFd, 4);
	struct stat nsStat;
	long inode = stat("/proc/self/ns/net", &nsStat) == 0
		? (long)nsStat.st_ino : -1;
	char tagged[80];
	tagged[0] = '\0';
	int taggedLength = 1 + snprintf(tagged + 1, sizeof(tagged) - 1,
		"\x01rn%08lx:%s", inode, name);

	// the team outside tries the namespace's
	char byte = 'g';
	size_t length = (size_t)taggedLength;
	if (write(sGo[1], &byte, 1) != 1
		|| write(sGo[1], &insideTcp, sizeof(insideTcp)) != sizeof(insideTcp)
		|| write(sGo[1], &insideUdp, sizeof(insideUdp)) != sizeof(insideUdp)
		|| write(sGo[1], &length, sizeof(length)) != sizeof(length)
		|| write(sGo[1], tagged, length) != (ssize_t)length) {
		sChildFailures++;
	}
	if (read(sBack[0], &byte, 1) != 1)
		sChildFailures++;
	expect_child(outside, "the team outside");
	close(unixFd);
	close(listener);
	close(receiver);
	close(hostTcpFd);
	close(hostUdpFd);
	close(hostTcp6Fd);
}


//! One rtnetlink request with NLM_F_ACK; the acknowledgement's error (0
//! for success, -errno), its nlmsg_pid in *_pid; -1000 on no answer
static int
rtnl_request(int fd, uint16_t type, uint16_t flags, const void* body,
	size_t bodyLength, uint32_t* _pid)
{
	char buffer[256];
	memset(buffer, 0, sizeof(buffer));
	struct nlmsghdr* header = (struct nlmsghdr*)buffer;
	header->nlmsg_len = NLMSG_LENGTH(bodyLength);
	header->nlmsg_type = type;
	header->nlmsg_flags = NLM_F_REQUEST | NLM_F_ACK | flags;
	header->nlmsg_seq = 77;
	memcpy(NLMSG_DATA(header), body, bodyLength);
	if (send(fd, buffer, header->nlmsg_len, 0) < 0)
		return -errno;
	char reply[1024];
	ssize_t got = recv(fd, reply, sizeof(reply), 0);
	if (got < (ssize_t)NLMSG_LENGTH(sizeof(struct nlmsgerr)))
		return -1000;
	struct nlmsghdr* answer = (struct nlmsghdr*)reply;
	*_pid = answer->nlmsg_pid;
	if (answer->nlmsg_type != NLMSG_ERROR)
		return -1001;
	return ((struct nlmsgerr*)NLMSG_DATA(answer))->error;
}


//! RTM_NEWADDR of \a address/\a prefix on \a index, as bubblewrap sends it
static int
rtnl_new_address(int fd, int index, const char* address, int prefix,
	uint32_t* _pid)
{
	struct {
		struct ifaddrmsg message;
		struct rtattr localHeader;
		struct in_addr local;
		struct rtattr addressHeader;
		struct in_addr address;
	} body;
	memset(&body, 0, sizeof(body));
	body.message.ifa_family = AF_INET;
	body.message.ifa_prefixlen = prefix;
	body.message.ifa_flags = IFA_F_PERMANENT;
	body.message.ifa_scope = RT_SCOPE_HOST;
	body.message.ifa_index = index;
	body.localHeader.rta_len = RTA_LENGTH(sizeof(struct in_addr));
	body.localHeader.rta_type = IFA_LOCAL;
	inet_pton(AF_INET, address, &body.local);
	body.addressHeader.rta_len = RTA_LENGTH(sizeof(struct in_addr));
	body.addressHeader.rta_type = IFA_ADDRESS;
	inet_pton(AF_INET, address, &body.address);
	return rtnl_request(fd, RTM_NEWADDR, NLM_F_CREATE | NLM_F_EXCL, &body,
		sizeof(body), _pid);
}


static void
part_net_bwrap(void)
{
	// bubblewrap --unshare-net --unshare-pid: its loopback setup, as its
	// network.c does it, by the namespace's first process
	if (!entered(enter_user_namespace(CLONE_NEWNET | CLONE_NEWPID)))
		return;
	fflush(stdout);
	pid_t child = fork();
	if (child == 0) {
		sChildFailures = 0;
		int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
		cexpect_true(fd >= 0, "a NETLINK_ROUTE socket");
		struct sockaddr_nl local;
		memset(&local, 0, sizeof(local));
		local.nl_family = AF_NETLINK;
		cexpect(call(bind(fd, (struct sockaddr*)&local, sizeof(local))), 0,
			"bind() with port 0");
		int index = (int)if_nametoindex("lo");
		cexpect_true(index > 0, "the index of lo");
		uint32_t pid = 0;
		cexpect(rtnl_new_address(fd, index, "127.0.0.1", 8, &pid), 0,
			"RTM_NEWADDR 127.0.0.1/8 on lo");
		cexpect(pid, getpid(), "the answer's nlmsg_pid (the caller's pid)");
		struct ifinfomsg link;
		memset(&link, 0, sizeof(link));
		link.ifi_family = AF_UNSPEC;
		link.ifi_index = index;
		link.ifi_flags = IFF_UP;
		link.ifi_change = IFF_UP;
		cexpect(rtnl_request(fd, RTM_NEWLINK, 0, &link, sizeof(link), &pid),
			0, "RTM_NEWLINK lo up");
		if (!sHost) {
			// anything else is still Haiku's network preferences' job
			cexpect(rtnl_new_address(fd, index, "10.9.8.7", 8, &pid), -EPERM,
				"RTM_NEWADDR of another address");
		}
		close(fd);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	expect_child(child, "the namespace's first process");
}


static void
part_ipc_checks(void)
{
	if (!entered(enter_user_namespace(CLONE_NEWIPC)))
		return;
	int id = shmget(kKey, 4096, IPC_CREAT | 0600);
	cexpect_true(id >= 0, "shmget()");
	cexpect(call(shmget(kKey, 8192, 0)), -EINVAL, "a larger size again");
	cexpect(call(shmget(kKey, 4096, 0)), id, "the same size again");
	int sem = semget(kKey, 2, IPC_CREAT | 0600);
	cexpect(call(semget(kKey, 3, 0)), -EINVAL, "more semaphores again");
	cexpect(call(semget(kKey, 1, 0)), sem, "fewer semaphores again");
	shmctl(id, IPC_RMID, NULL);
	semctl(sem, 0, IPC_RMID);
}


static void
teardown_inside(void* cookie)
{
	int id = shmget(kKey, 4096, IPC_CREAT | 0600);
	if (write(sPipe[1], &id, sizeof(id)) != sizeof(id))
		_exit(2);
	// ends with the object still there; the team outside holds the
	// namespace through its open ns/ipc
}


static void
part_ipc_teardown(void)
{
	if (sHost)
		return;
	if (pipe(sPipe) != 0)
		sChildFailures++;
	pid_t holder = fork();
	if (holder == 0) {
		if (enter_user_namespace(CLONE_NEWIPC) != 0)
			_exit(1);
		pid_t pid = spawn(teardown_inside, NULL);
		expect_child(pid, "the team that made the object");
		_exit(0);
	}
	int id = -1;
	if (read(sPipe[0], &id, sizeof(id)) != sizeof(id))
		sChildFailures++;
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/ipc", (int)holder);
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	cexpect_true(fd >= 0, "open(ns/ipc) of the namespace");
	expect_child(holder, "the namespace's last team");
	struct shmid_ds stat;
	cexpect(call(shmctl(id, IPC_STAT, &stat)), -EINVAL,
		"the namespace's object, outside, while it lives");
	close(fd);
	sleep_ms(200);
	cexpect(call(shmctl(id, IPC_STAT, &stat)), -EINVAL,
		"the object of a namespace that is gone");
}


// #pragma mark - pid_errors, depth


static void
part_pid_errors(void)
{
	cexpect(call(unshare(CLONE_NEWPID)), -EPERM,
		"unshare(CLONE_NEWPID) without CAP_SYS_ADMIN");
}


//! Nested namespaces, one fork per level; prints its own line
static void
depth(void)
{
	if (sOnly != NULL && strcmp(sOnly, "depth") != 0)
		return;
	fflush(stdout);
	int report[2];
	if (pipe(report) != 0)
		return;
	pid_t pid = fork();
	if (pid == 0) {
		if (enter_user_namespace(0) != 0)
			_exit(1);
		int levels = 0;
		long error = 0;
		for (;;) {
			error = call(unshare(CLONE_NEWPID));
			if (error != 0)
				break;
			levels++;
			pid_t child = fork();
			if (child < 0) {
				error = -errno;
				break;
			}
			if (child > 0) {
				int status;
				waitpid(child, &status, 0);
				_exit(0);
			}
		}
		int out[2] = { levels, (int)-error };
		if (write(report[1], out, sizeof(out)) != sizeof(out))
			_exit(1);
		_exit(0);
	}
	close(report[1]);
	int in[2] = { -1, -1 };
	if (read(report[0], in, sizeof(in)) != sizeof(in))
		in[0] = -1;
	wait_status(pid);
	close(report[0]);
	printf("depth %d %s\n", in[0], in[1] == ENOSPC ? "ENOSPC"
		: in[1] == EUSERS ? "EUSERS" : strerror(in[1]));
	fflush(stdout);
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--host") == 0)
			sHost = 1;
		else if (strcmp(argv[i], "--only") == 0 && i + 1 < argc)
			sOnly = argv[++i];
	}
	char base[64];
	snprintf(base, sizeof(base), "/tmp/libc-ns.XXXXXX");
	if (mkdtemp(base) == NULL || realpath(base, sBase) == NULL)
		return 2;
	char proc[4200];
	snprintf(proc, sizeof(proc), "%s/proc", sBase);
	mkdir(proc, 0755);
	signal(SIGPIPE, SIG_IGN);
	sNativeParent = getppid();
	// kill_all's kill(-1) reaches this process too (a Linux team)
	signal(SIGUSR2, count_usr2);

	run_part("pid_unshare", part_pid_unshare);
	run_part("pid_isolation", part_pid_isolation);
	run_part("pid_init", part_pid_init);
	run_part("pid_zap", part_pid_zap);
	run_part("pid_proc", part_pid_proc);
	run_part("pid_tid", part_pid_tid);
	run_part("pid_setns", part_pid_setns);
	run_part("pid_clone", part_pid_clone);
	run_part("pid_errors", part_pid_errors);
	run_part("fix_threads", part_fix_threads);
	run_part("fix_sigign", part_fix_sigign);
	run_part("fix_sigqueue", part_fix_sigqueue);
	run_part("fix_timer", part_fix_timer);
	run_part("fix_ids", part_fix_ids);
	run_part("native_signal", part_native_signal);
	run_part("thread_storm", part_thread_storm);
	run_part("kill_all", part_kill_all);
	run_part("uts", part_uts);
	run_part("ipc", part_ipc);
	remove_outer_ipc();
	run_part("net", part_net);
	run_part("cgroup", part_cgroup);
	run_part("net_unbound", part_net_unbound);
	run_part("net_race", part_net_race);
	run_part("abstract", part_abstract);
	run_part("ipc_checks", part_ipc_checks);
	run_part("ipc_teardown", part_ipc_teardown);
	run_part("connect_race", part_connect_race);
	run_part("net_loopback", part_net_loopback);
	run_part("net_bwrap", part_net_bwrap);
	depth();

	rmdir(proc);
	rmdir(sBase);
	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}
