/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * User namespaces and ID maps, R2 (batch 17;
 * docs/design/renguin-security-model.md sections 4.1 and 4.2). Static glibc
 * program. One line per part, then "ok"; each part runs in fork()ed
 * children. The expectations were written from the Linux 6.1 sources
 * (kernel/user_namespace.c, kernel/nsproxy.c, kernel/fork.c,
 * security/commoncap.c, fs/exec.c, kernel/sys.c) and checked by running
 * this program natively on a Linux host as an unprivileged user:
 * "libc-userns --host" differs only where a host cannot do what the test
 * does on Renguin (a file owned by another user: the host uses the set-uid
 * root /usr/bin/su and the root-owned "/" instead).
 *
 *  unshare      unshare(CLONE_NEWUSER): 0; the IDs read as the overflow ID
 *               65534 until the maps are written; the maps are empty, the
 *               first namespace's are "0 0 4294967295"; setgroups "allow";
 *               the creator holds the full capability set
 *  errors       unknown flags; a second thread (EINVAL); after chroot()
 *               (EPERM); a namespace whose creator is unmapped in it
 *               (EPERM); clone() with CLONE_NEWUSER and CLONE_FS or
 *               CLONE_THREAD (EINVAL)
 *  depth        nested namespaces until the limit: how many, and the errno
 *  maps_unpriv  an unprivileged writer: one line, count 1, its own ID only;
 *               gid_map needs setgroups "deny" first; each map is written
 *               once (EPERM after); setgroups rules; the files read back
 *  maps_priv    a writer with the capabilities in the parent namespace: every
 *               outer ID must be mapped in the parent; a child namespace
 *               inherits "deny"
 *  maps_root    (Renguin only: a host user has no privileged form) a writer
 *               with CAP_SETUID and CAP_SETGID in the first namespace
 *               (RENGUIN_ROOT=1): several lines, no "deny" needed, setuid()
 *               inside to a mapped ID, which drops the capabilities
 *  maps_errors  341 lines (EINVAL; 340 get as far as the permission check),
 *               overlapping ranges, junk, a count of 0, wrapping ranges, an
 *               offset (ESPIPE), a page-sized write; a failed write leaves the map
 *               unwritten
 *  opener       the credentials are the opener's: a file opened before
 *               unshare() is the first namespace's map (EPERM); a file the
 *               namespace's creator opened, written by its parent through
 *               the descriptor passed over a socket
 *  ids          inside: getuid & co. 0, a host file owned by the user 0,
 *               a file owned by an unmapped user 65534, a new file 0,
 *               chown() to an unmapped ID EINVAL, /proc/self/status
 *  ids_cross    across the boundary: SO_PEERCRED, SCM_CREDENTIALS both ways
 *               (an unmapped ID: EINVAL), /proc/<pid>/status of a process
 *               inside, si_uid of signals in both directions
 *  caps         capget inside shows the full set; the bounding set
 *               (PR_CAPBSET_READ, PR_CAPBSET_DROP); outside nothing changes
 *  caps_exec    capabilities recomputed at execve(): kept for ID 0 in the
 *               namespace, dropped for any other ID, cut by the bounding
 *               set and by SECBIT_NOROOT, not regained under no_new_privs
 *  setid        setuid() & co. accept mapped IDs only (EINVAL); setgroups()
 *               after "deny" (EPERM)
 *  nslink       /proc/<pid>/ns/user: "user:[inode]", the inode stat() gives,
 *               the same for every process of a namespace, another for a
 *               new namespace
 *  setns        joining a user namespace: single-threaded (EINVAL), not the
 *               current one (EINVAL), the right type (EINVAL), capability
 *               over it (EPERM), the full set once inside
 *  clone        clone() and clone3() with CLONE_NEWUSER: the child is in a
 *               new namespace whose map its parent writes
 *  setuid_file  a set-uid file is ignored under no_new_privs and when its
 *               owner is unmapped in the namespace; honoured otherwise
 *
 * Regressions of the R2 security review:
 *
 *  handle_race  a thread dup2()s a victim file onto the numbers new /proc
 *               descriptors get while uid_map and ns/user are opened: the
 *               victim's writes still write and its fstat() is its own
 *  snapshot_names  another team, scanning the temporary directories while
 *               /proc files are opened, finds and opens no snapshot file
 *  handles_many another team holding 100 ns/user descriptors: a map write
 *               and a setns() through earlier descriptors still work
 *  at_secure    (Renguin only, RENGUIN_ROOT=1) a non-root user of a
 *               namespace with a multi-ID map runs a set-uid root copy:
 *               AT_SECURE 1, and glibc drops LD_PRELOAD; a plain exec: 0
 *  ipc_ids      IPC_STAT and signalfd's ssi_uid show the IDs as the
 *               namespace sees them; IPC_SET of an unmapped ID is EINVAL
 *  proc_budget  a large /proc/self/maps opened again and again: ENOMEM once
 *               the team's 8 MiB are spent (Linux: no limit), another team
 *               still opens /proc files, and opens work after the close
 *  maxns        (R5) bubblewrap's --disable-userns: root of a user namespace
 *               writes 1 to /proc/sys/user/max_user_namespaces (read back
 *               as 1); one namespace below it may be made, one more below
 *               that is ENOSPC (the limit counts at every level up), also
 *               after root of that one raised its own limit; a write
 *               without CAP_SYS_RESOURCE is EACCES
 */

#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/ipc.h>
#include <sys/mman.h>
#include <sys/msg.h>
#include <sys/prctl.h>
#include <sys/shm.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef CLONE_NEWUSER
#define CLONE_NEWUSER 0x10000000
#endif
#ifndef CLONE_NEWNET
#define CLONE_NEWNET 0x40000000
#endif
#ifndef SYS_clone3
#define SYS_clone3 435
#endif
#ifndef PR_SET_NO_NEW_PRIVS
#define PR_SET_NO_NEW_PRIVS 38
#endif
#define LX_PR_CAPBSET_READ 23
#define LX_PR_CAPBSET_DROP 24
#define LX_PR_GET_SECUREBITS 27
#define LX_PR_SET_SECUREBITS 28
#define LX_SECBIT_NOROOT 0x1

#define CAP_VERSION_3 0x20080522
#define ALL_CAPS ((1ULL << 41) - 1)		// CAP_LAST_CAP 40
#define CAP_NET_RAW_BIT 13
#define CAP_SETUID_BIT 7

#define OVERFLOW_ID 65534
#define OTHER_ID 4321		// an owner that no map names (Renguin only)

struct cap_header {
	uint32_t version;
	int pid;
};

struct cap_data {
	uint32_t effective;
	uint32_t permitted;
	uint32_t inheritable;
};

static int sHost;
static const char* sSelf;
static const char* sPart;
static int sPartFailures;
static int sFailures;
static int sChildFailures;
static uid_t sUid;
static gid_t sGid;


// #pragma mark - helpers


static long
call(long result)
{
	return result == -1 ? -errno : result;
}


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
		fprintf(stderr, "FAIL %s: %s gave %ld (%#lx), want %ld (%#lx)\n",
			sPart, what, result, result, want, want);
		sChildFailures++;
	}
}


static void
cexpect_text(const char* text, const char* want, const char* what)
{
	if (strcmp(text, want) != 0) {
		fprintf(stderr, "FAIL %s: %s gave \"%s\", want \"%s\"\n", sPart, what,
			text, want);
		sChildFailures++;
	}
}


static int
wait_status(pid_t pid)
{
	int status;
	for (int i = 0; i < 3000; i++) {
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


//! Runs \a function in a fork()ed child; its result is the exit status.
static int
in_child(int (*function)(void* argument), void* argument)
{
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		int result = function(argument);
		_exit(result != 0 ? result : (sChildFailures > 0 ? 1 : 0));
	}
	if (pid < 0)
		return -1;
	return wait_status(pid);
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


//! One write() of \a text to \a path: its length, or -errno.
static long
write_file(const char* path, const char* text)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return -errno;
	long result = call(write(fd, text, strlen(text)));
	close(fd);
	return result;
}


static long
write_fd(int fd, const char* text)
{
	return call(write(fd, text, strlen(text)));
}


//! The file's content (at most size - 1 bytes), or "" with -errno.
static long
read_file(const char* path, char* buffer, size_t size)
{
	buffer[0] = '\0';
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return -errno;
	size_t length = 0;
	while (length < size - 1) {
		ssize_t bytes = read(fd, buffer + length, size - 1 - length);
		if (bytes <= 0)
			break;
		length += bytes;
	}
	buffer[length] = '\0';
	close(fd);
	return length;
}


static long
do_unshare(int flags)
{
	return call(syscall(SYS_unshare, flags));
}


static long
do_setns(int fd, int type)
{
	return call(syscall(SYS_setns, fd, type));
}


//! The user namespace's maps for the calling process: uid 0 and gid 0 are
//! \a uid and \a gid outside (the unprivileged form).
static int
map_self(uid_t inside, uid_t uid, gid_t gid)
{
	char text[64];
	if (write_file("/proc/self/setgroups", "deny") != 4)
		return -1;
	snprintf(text, sizeof(text), "%u %u 1", (unsigned)inside, (unsigned)uid);
	if (write_file("/proc/self/uid_map", text) != (long)strlen(text))
		return -1;
	snprintf(text, sizeof(text), "0 %u 1", (unsigned)gid);
	if (write_file("/proc/self/gid_map", text) != (long)strlen(text))
		return -1;
	return 0;
}


//! A new user namespace in which the caller is root.
static int
become_root(void)
{
	uid_t uid = getuid();
	gid_t gid = getgid();
	if (do_unshare(CLONE_NEWUSER) != 0) {
		fprintf(stderr, "FAIL %s: unshare(CLONE_NEWUSER): %s\n", sPart,
			strerror(errno));
		sChildFailures++;
		return -1;
	}
	if (map_self(0, uid, gid) != 0) {
		fprintf(stderr, "FAIL %s: writing the maps: %s\n", sPart,
			strerror(errno));
		sChildFailures++;
		return -1;
	}
	return 0;
}


static int
get_caps(int pid, uint64_t* permitted, uint64_t* effective,
	uint64_t* inheritable)
{
	struct cap_header header = { CAP_VERSION_3, pid };
	struct cap_data data[2];
	memset(data, 0, sizeof(data));
	if (syscall(SYS_capget, &header, data) != 0)
		return -errno;
	*permitted = data[0].permitted | ((uint64_t)data[1].permitted << 32);
	*effective = data[0].effective | ((uint64_t)data[1].effective << 32);
	if (inheritable != NULL) {
		*inheritable = data[0].inheritable
			| ((uint64_t)data[1].inheritable << 32);
	}
	return 0;
}


static long
set_caps(uint64_t permitted, uint64_t effective, uint64_t inheritable)
{
	struct cap_header header = { CAP_VERSION_3, 0 };
	struct cap_data data[2];
	for (int i = 0; i < 2; i++) {
		data[i].permitted = (uint32_t)(permitted >> (32 * i));
		data[i].effective = (uint32_t)(effective >> (32 * i));
		data[i].inheritable = (uint32_t)(inheritable >> (32 * i));
	}
	return call(syscall(SYS_capset, &header, data));
}


static void
cexpect_caps(uint64_t permitted, uint64_t effective, const char* what)
{
	uint64_t p = 0, e = 0;
	if (get_caps(0, &p, &e, NULL) != 0 || p != permitted || e != effective) {
		fprintf(stderr, "FAIL %s: %s: capabilities %#llx/%#llx, want "
			"%#llx/%#llx\n", sPart, what, (unsigned long long)p,
			(unsigned long long)e, (unsigned long long)permitted,
			(unsigned long long)effective);
		sChildFailures++;
	}
}


//! The ns/user link of \a pid (0: self), "" if it cannot be read.
static void
ns_link(pid_t pid, char* target, size_t size)
{
	char path[64];
	if (pid == 0)
		strcpy(path, "/proc/self/ns/user");
	else
		snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)pid);
	ssize_t length = readlink(path, target, size - 1);
	target[length > 0 ? length : 0] = '\0';
}


//! A field line of /proc/<pid>/status ("Uid:"), tabs as spaces.
static void
status_line(pid_t pid, const char* key, char* line, size_t size)
{
	char path[64], content[4096];
	snprintf(path, sizeof(path), "/proc/%d/status", (int)pid);
	line[0] = '\0';
	if (read_file(path, content, sizeof(content)) <= 0)
		return;
	char* start = strstr(content, key);
	if (start == NULL)
		return;
	char* end = strchr(start, '\n');
	size_t length = end != NULL ? (size_t)(end - start) : strlen(start);
	if (length >= size)
		length = size - 1;
	memcpy(line, start, length);
	line[length] = '\0';
	for (char* c = line; *c != '\0'; c++) {
		if (*c == '\t')
			*c = ' ';
	}
}


static void
wait_byte(int fd)
{
	char c;
	if (read(fd, &c, 1) != 1)
		_exit(90);
}


static void
send_byte(int fd)
{
	char c = 'x';
	if (write(fd, &c, 1) != 1)
		_exit(91);
}


static int
send_fd(int socket, int fd)
{
	char byte = 'f';
	struct iovec vector = { &byte, 1 };
	char control[CMSG_SPACE(sizeof(int))];
	memset(control, 0, sizeof(control));
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof(control);
	struct cmsghdr* header = CMSG_FIRSTHDR(&message);
	header->cmsg_level = SOL_SOCKET;
	header->cmsg_type = SCM_RIGHTS;
	header->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(header), &fd, sizeof(int));
	return sendmsg(socket, &message, 0) == 1 ? 0 : -errno;
}


static int
receive_fd(int socket)
{
	char byte;
	struct iovec vector = { &byte, 1 };
	char control[CMSG_SPACE(sizeof(int))];
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof(control);
	if (recvmsg(socket, &message, 0) != 1)
		return -errno;
	struct cmsghdr* header = CMSG_FIRSTHDR(&message);
	if (header == NULL || header->cmsg_type != SCM_RIGHTS)
		return -EBADMSG;
	int fd;
	memcpy(&fd, CMSG_DATA(header), sizeof(int));
	return fd;
}


static void*
blocked_thread(void* argument)
{
	int fd = (int)(intptr_t)argument;
	char c;
	if (read(fd, &c, 1) < 0)
		return NULL;
	return NULL;
}


// #pragma mark - probes (exec'd)


/*!	--caps-probe <permitted> <effective>: exit 0 if the capabilities are
	those (hex), else 1.
*/
static int
caps_probe(const char* permitted, const char* effective)
{
	uint64_t p = 0, e = 0;
	if (get_caps(0, &p, &e, NULL) != 0)
		return 2;
	uint64_t wantP = strtoull(permitted, NULL, 16);
	uint64_t wantE = strtoull(effective, NULL, 16);
	if (p != wantP || e != wantE) {
		fprintf(stderr, "caps-probe: %#llx/%#llx, want %#llx/%#llx\n",
			(unsigned long long)p, (unsigned long long)e,
			(unsigned long long)wantP, (unsigned long long)wantE);
		return 1;
	}
	return 0;
}


//! --block <fd>: says it runs on \a fd, then waits for its input to end.
static int
block_probe(const char* fd)
{
	char c = 'r';
	if (write(atoi(fd), &c, 1) != 1)
		return 1;
	while (read(0, &c, 1) > 0)
		;
	return 0;
}


/*!	--root-probe (Renguin, RENGUIN_ROOT=1): root with every capability in
	the first namespace writes a child namespace's maps in the privileged
	form.
*/
static int
root_probe(void)
{
	sPart = "maps_root";
	sChildFailures = 0;
	cexpect(getuid(), 0, "getuid() of a RENGUIN_ROOT program");
	int toChild[2], toParent[2];
	if (pipe(toChild) != 0 || pipe(toParent) != 0)
		return 2;
	pid_t child = fork();
	if (child == 0) {
		sChildFailures = 0;
		cexpect(do_unshare(CLONE_NEWUSER), 0, "the child's unshare");
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		cexpect(getuid(), 0, "the child's getuid()");
		cexpect(getgid(), 0, "the child's getgid()");
		cexpect(call(setgid(3)), 0, "setgid() to a mapped ID");
		cexpect(call(setuid(5)), 0, "setuid() to a mapped ID");
		cexpect(getuid(), 5, "getuid() after setuid()");
		cexpect(geteuid(), 5, "geteuid() after setuid()");
		cexpect(getgid(), 3, "getgid() after setgid()");
		cexpect_caps(0, 0, "after setuid() to a non-root ID");
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	wait_byte(toParent[0]);
	char path[64], text[256];
	snprintf(path, sizeof(path), "/proc/%d/gid_map", (int)child);
	cexpect(write_file(path, "0 0 1\n1 5000 10\n"), 16,
		"gid_map, two lines, without deny");
	snprintf(path, sizeof(path), "/proc/%d/uid_map", (int)child);
	cexpect(write_file(path, "0 0 1\n1 5000 10\n"), 16, "uid_map, two lines");
	read_file(path, text, sizeof(text));
	cexpect_text(text, "         0          0          1\n"
		"         1       5000         10\n", "uid_map read back");
	send_byte(toChild[1]);
	wait_byte(toParent[0]);
	char line[128];
	status_line(child, "Uid:", line, sizeof(line));
	cexpect_text(line, "Uid: 5004 5004 5004 5004", "the child's IDs outside");
	send_byte(toChild[1]);
	cexpect(wait_status(child), 0, "the child");
	return sChildFailures > 0 ? 1 : 0;
}


static int
child_maps_root(void* argument)
{
	char* environment[] = { (char*)"RENGUIN_ROOT=1", NULL };
	execle(sSelf, sSelf, "--root-probe", (char*)NULL, environment);
	return 3;
}


// #pragma mark - unshare


static int
child_unshare(void* argument)
{
	char text[256];
	read_file("/proc/self/uid_map", text, sizeof(text));
	cexpect_text(text, "         0          0 4294967295\n",
		"the first namespace's uid_map");
	read_file("/proc/self/gid_map", text, sizeof(text));
	cexpect_text(text, "         0          0 4294967295\n",
		"the first namespace's gid_map");
	read_file("/proc/self/setgroups", text, sizeof(text));
	cexpect_text(text, "allow\n", "the first namespace's setgroups");
	cexpect(write_file("/proc/self/uid_map", "0 0 1"), -EPERM,
		"writing the first namespace's uid_map");

	cexpect(do_unshare(0), 0, "unshare(0)");
	cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare(CLONE_NEWUSER)");
	cexpect(getuid(), OVERFLOW_ID, "getuid() before the maps");
	cexpect(geteuid(), OVERFLOW_ID, "geteuid() before the maps");
	cexpect(getgid(), OVERFLOW_ID, "getgid() before the maps");
	cexpect(read_file("/proc/self/uid_map", text, sizeof(text)), 0,
		"the new uid_map's length");
	cexpect(read_file("/proc/self/gid_map", text, sizeof(text)), 0,
		"the new gid_map's length");
	read_file("/proc/self/setgroups", text, sizeof(text));
	cexpect_text(text, "allow\n", "the new setgroups");
	cexpect_caps(ALL_CAPS, ALL_CAPS, "the creator");
	cexpect(call(prctl(LX_PR_CAPBSET_READ, 21, 0, 0, 0)), 1,
		"PR_CAPBSET_READ(CAP_SYS_ADMIN)");
	return 0;
}


static int
child_errors(void* argument)
{
	cexpect(do_unshare(0x1), -EINVAL, "unshare(CSIGNAL bit)");
	cexpect(do_unshare(0x2000), -EINVAL, "unshare(CLONE_PTRACE)");

	// a second thread
	int fds[2];
	if (pipe(fds) != 0)
		return 2;
	pthread_t thread;
	if (pthread_create(&thread, NULL, blocked_thread,
			(void*)(intptr_t)fds[0]) != 0) {
		return 3;
	}
	cexpect(do_unshare(CLONE_NEWUSER), -EINVAL, "with a second thread");
	send_byte(fds[1]);
	pthread_join(thread, NULL);

	// clone() combinations Linux refuses (copy_process())
	cexpect(call(syscall(SYS_clone, CLONE_NEWUSER | CLONE_FS | SIGCHLD, 0, 0,
		0, 0)), -EINVAL, "clone(CLONE_NEWUSER | CLONE_FS)");
	cexpect(call(syscall(SYS_clone, CLONE_NEWUSER | CLONE_THREAD
		| CLONE_SIGHAND | CLONE_VM, 0, 0, 0, 0)), -EINVAL,
		"clone(CLONE_NEWUSER | CLONE_THREAD)");

	// The creator unmapped in the namespace: no child namespace.
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare");
		cexpect(do_unshare(CLONE_NEWUSER), -EPERM,
			"unshare with the creator unmapped");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	cexpect(wait_status(pid), 0, "the unmapped creator");

	// chroot()ed: EPERM (current_chrooted())
	pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		char dir[64];
		snprintf(dir, sizeof(dir), "/tmp/rg-userns-root-%d", (int)getpid());
		mkdir(dir, 0755);
		if (become_root() == 0) {
			cexpect(call(chroot(dir)), 0, "chroot()");
			cexpect(do_unshare(CLONE_NEWUSER), -EPERM, "chroot()ed");
		}
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	cexpect(wait_status(pid), 0, "the chroot()ed child");
	char dir[64];
	snprintf(dir, sizeof(dir), "/tmp/rg-userns-root-%d", (int)pid);
	rmdir(dir);

	// and the single-threaded caller again (the joined thread may still be
	// on its way out of the thread group for a moment: CLONE_CHILD_CLEARTID
	// wakes the joiner before that, on Linux as on Renguin)
	long again = -EINVAL;
	for (int i = 0; i < 200 && again == -EINVAL; i++) {
		again = do_unshare(CLONE_NEWUSER);
		if (again == -EINVAL)
			usleep(5000);
	}
	cexpect(again, 0, "single-threaded again");
	return 0;
}


static int
child_depth(void* argument)
{
	int levels = 0;
	long error = 0;
	for (int i = 0; i < 64; i++) {
		uid_t uid = getuid();
		gid_t gid = getgid();
		error = do_unshare(CLONE_NEWUSER);
		if (error != 0)
			break;
		levels++;
		if (map_self(0, uid, gid) != 0) {
			error = -1000 - errno;
			break;
		}
	}
	printf("depth %d %s\n", levels, error == -ENOSPC ? "ENOSPC"
		: error == -EUSERS ? "EUSERS" : "other");
	return 0;
}


// #pragma mark - maps


static int
child_maps_unpriv(void* argument)
{
	char text[128], want[128];
	cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare");

	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sGid);
	cexpect(write_file("/proc/self/gid_map", text), -EPERM,
		"gid_map before setgroups deny");
	snprintf(text, sizeof(text), "0 %u 2", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EPERM, "a count of 2");
	snprintf(text, sizeof(text), "0 %u 1\n1 %u 1", (unsigned)sUid,
		(unsigned)sUid + 1);
	cexpect(write_file("/proc/self/uid_map", text), -EPERM, "two lines");
	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sUid + 1);
	cexpect(write_file("/proc/self/uid_map", text), -EPERM,
		"another user's ID");

	snprintf(text, sizeof(text), "0 %u 1\n", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), (long)strlen(text),
		"its own ID");
	cexpect(write_file("/proc/self/uid_map", text), -EPERM, "a second write");
	cexpect(getuid(), 0, "getuid() after the map");
	cexpect(geteuid(), 0, "geteuid() after the map");
	cexpect(getgid(), OVERFLOW_ID, "getgid() before its map");
	read_file("/proc/self/uid_map", text, sizeof(text));
	snprintf(want, sizeof(want), "%10u %10u %10u\n", 0u, (unsigned)sUid, 1u);
	cexpect_text(text, want, "uid_map read back");

	cexpect(write_file("/proc/self/setgroups", "allow"), 5,
		"setgroups allow while allowed");
	cexpect(write_file("/proc/self/setgroups", "deny\n"), 5,
		"setgroups deny");
	cexpect(write_file("/proc/self/setgroups", "allow"), -EPERM,
		"setgroups allow after deny");
	cexpect(write_file("/proc/self/setgroups", "maybe"), -EINVAL,
		"setgroups junk");
	read_file("/proc/self/setgroups", text, sizeof(text));
	cexpect_text(text, "deny\n", "setgroups read back");

	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sGid);
	cexpect(write_file("/proc/self/gid_map", text), (long)strlen(text),
		"gid_map after deny");
	cexpect(getgid(), 0, "getgid() after the map");
	cexpect(write_file("/proc/self/gid_map", text), -EPERM,
		"a second gid_map write");
	cexpect(write_file("/proc/self/setgroups", "deny"), -EPERM,
		"setgroups deny after gid_map");
	cexpect(call(setgroups(0, NULL)), -EPERM, "setgroups() after deny");
	return 0;
}


static int
child_maps_priv(void* argument)
{
	// P: root in a first namespace of its own, with every capability in it
	if (become_root() != 0)
		return 1;
	int toChild[2], toParent[2];
	if (pipe(toChild) != 0 || pipe(toParent) != 0)
		return 2;
	pid_t child = fork();
	if (child == 0) {
		sChildFailures = 0;
		cexpect(do_unshare(CLONE_NEWUSER), 0, "the child's unshare");
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		cexpect(getuid(), 0, "the child's getuid()");
		cexpect(getgid(), 0, "the child's getgid()");
		char text[128], want[128];
		read_file("/proc/self/gid_map", text, sizeof(text));
		snprintf(want, sizeof(want), "%10u %10u %10u\n", 0u, 0u, 1u);
		cexpect_text(text, want, "the child's gid_map");
		// inherited from the parent namespace (create_user_ns())
		read_file("/proc/self/setgroups", text, sizeof(text));
		cexpect_text(text, "deny\n", "the child's setgroups");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	wait_byte(toParent[0]);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/gid_map", (int)child);
	cexpect(write_file(path, "0 0 1"), 5,
		"gid_map with CAP_SETGID, without deny");
	snprintf(path, sizeof(path), "/proc/%d/uid_map", (int)child);
	cexpect(write_file(path, "0 0 1\n1 1 1"), -EPERM,
		"an outer ID unmapped in the parent");
	cexpect(write_file(path, "0 0 1"), 5, "uid_map with CAP_SETUID");
	snprintf(path, sizeof(path), "/proc/%d/setgroups", (int)child);
	cexpect(write_file(path, "deny"), -EPERM, "deny after gid_map");
	send_byte(toChild[1]);
	cexpect(wait_status(child), 0, "the child");
	return 0;
}


static int
child_maps_errors(void* argument)
{
	cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare");
	static char text[8192];

	// 340 lines pass the parser (and fail as an unprivileged write); 341
	// do not
	size_t length = 0;
	for (int i = 0; i < 341; i++)
		length += sprintf(text + length, "%d %d 1\n", i, i);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "341 lines");
	length = 0;
	for (int i = 0; i < 340; i++)
		length += sprintf(text + length, "%d %d 1\n", i, i);
	cexpect(write_file("/proc/self/uid_map", text), -EPERM, "340 lines");

	snprintf(text, sizeof(text), "0 %u 1\n0 %u 1", (unsigned)sUid,
		(unsigned)sUid + 5);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL,
		"overlapping inside");
	snprintf(text, sizeof(text), "0 %u 1\n5 %u 1", (unsigned)sUid,
		(unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL,
		"overlapping outside");
	snprintf(text, sizeof(text), "0 %u 1 x", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "junk");
	snprintf(text, sizeof(text), "0 %u", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "two fields");
	snprintf(text, sizeof(text), "0 %u 0", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "a count of 0");
	snprintf(text, sizeof(text), "4294967295 %u 1", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "first -1");
	snprintf(text, sizeof(text), "4294967290 %u 10", (unsigned)sUid);
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "wrapping");
	cexpect(write_file("/proc/self/uid_map", "a b c"), -EINVAL, "words");
	memset(text, ' ', 4096);
	text[4096] = '\0';
	cexpect(write_file("/proc/self/uid_map", text), -EINVAL, "4096 bytes");

	int fd = open("/proc/self/uid_map", O_WRONLY);
	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sUid);
	// the map files are not seekable for writes (seq_file): ESPIPE
	cexpect(call(pwrite(fd, text, strlen(text), 1)), -ESPIPE, "at offset 1");
	cexpect(write_fd(fd, text), (long)strlen(text),
		"a valid map after the failures");
	close(fd);
	cexpect(getuid(), 0, "getuid()");
	return 0;
}


static int
child_opener(void* argument)
{
	char text[64];
	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sUid);

	// opened before unshare(): the first namespace's map
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		int fd = open("/proc/self/uid_map", O_WRONLY);
		cexpect(fd >= 0, 1, "open before unshare");
		cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare");
		cexpect(write_fd(fd, text), -EPERM, "the map opened before");
		cexpect(getuid(), OVERFLOW_ID, "getuid() after the refused write");
		cexpect(write_file("/proc/self/uid_map", text), (long)strlen(text),
			"the map opened after");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	cexpect(wait_status(pid), 0, "opened before unshare");

	// The creator opens its own map; its parent writes it through the
	// descriptor.
	int sockets[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0)
		return 2;
	pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		close(sockets[0]);
		cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare");
		int fd = open("/proc/self/uid_map", O_WRONLY);
		cexpect(send_fd(sockets[1], fd), 0, "sending the descriptor");
		close(fd);
		wait_byte(sockets[1]);
		cexpect(getuid(), 0, "getuid() after the parent's write");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	close(sockets[1]);
	int fd = receive_fd(sockets[0]);
	cexpect(fd >= 0, 1, "receiving the descriptor");
	cexpect(write_fd(fd, text), (long)strlen(text),
		"the parent writes the creator's descriptor");
	close(fd);
	send_byte(sockets[0]);
	cexpect(wait_status(pid), 0, "the creator");
	close(sockets[0]);
	return 0;
}


// #pragma mark - IDs


static int
child_ids(void* argument)
{
	char mine[64], other[64];
	snprintf(mine, sizeof(mine), "/tmp/rg-userns-mine-%d", (int)getpid());
	int fd = open(mine, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	if (fd < 0)
		return 2;
	close(fd);
	// a file whose owner no map names: on Renguin one chown()ed to another
	// user; a host user cannot do that, but "/" is root's there
	if (sHost)
		strcpy(other, "/");
	else {
		snprintf(other, sizeof(other), "/tmp/rg-userns-other-%d",
			(int)getpid());
		fd = open(other, O_CREAT | O_WRONLY | O_TRUNC, 0644);
		if (fd < 0)
			return 3;
		close(fd);
		cexpect(call(chown(other, OTHER_ID, OTHER_ID)), 0,
			"chown() to another user, outside");
	}
	struct stat st;
	cexpect(call(stat(mine, &st)), 0, "stat() outside");
	cexpect(st.st_uid, sUid, "the owner outside");

	if (become_root() != 0)
		return 4;
	cexpect(getuid(), 0, "getuid()");
	cexpect(geteuid(), 0, "geteuid()");
	cexpect(getgid(), 0, "getgid()");
	cexpect(getegid(), 0, "getegid()");
	uid_t r = 9, e = 9, s = 9;
	getresuid(&r, &e, &s);
	cexpect(r + e + s, 0, "getresuid()");
	gid_t rg = 9, eg = 9, sg = 9;
	getresgid(&rg, &eg, &sg);
	cexpect(rg + eg + sg, 0, "getresgid()");

	cexpect(call(stat(mine, &st)), 0, "stat() inside");
	cexpect(st.st_uid, 0, "the user's file: owner inside");
	cexpect(st.st_gid, 0, "the user's file: group inside");
	cexpect(call(stat(other, &st)), 0, "stat() of the other file");
	cexpect(st.st_uid, OVERFLOW_ID, "an unmapped owner");
	cexpect(st.st_gid, OVERFLOW_ID, "an unmapped group");

	char created[64];
	snprintf(created, sizeof(created), "/tmp/rg-userns-new-%d", (int)getpid());
	fd = open(created, O_CREAT | O_WRONLY | O_TRUNC, 0644);
	cexpect(fd >= 0, 1, "creating a file inside");
	if (fd >= 0) {
		struct stat created_st;
		cexpect(call(fstat(fd, &created_st)), 0, "fstat()");
		cexpect(created_st.st_uid, 0, "a new file's owner");
		close(fd);
	}
	unlink(created);

	cexpect(call(chown(mine, 0, 0)), 0, "chown() to 0 inside");
	cexpect(call(chown(mine, 5, -1)), -EINVAL, "chown() to an unmapped user");
	cexpect(call(chown(mine, -1, 5)), -EINVAL,
		"chown() to an unmapped group");

	char line[128];
	status_line(getpid(), "Uid:", line, sizeof(line));
	cexpect_text(line, "Uid: 0 0 0 0", "/proc/self/status Uid");
	status_line(getpid(), "Gid:", line, sizeof(line));
	cexpect_text(line, "Gid: 0 0 0 0", "/proc/self/status Gid");
	unlink(mine);
	if (!sHost)
		unlink(other);
	return 0;
}


static volatile int sSignalUid = -1;

static void
uid_handler(int signal, siginfo_t* info, void* context)
{
	sSignalUid = info->si_uid;
}


static int
child_ids_cross(void* argument)
{
	int sockets[2], toChild[2], toParent[2];
	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sockets) != 0 || pipe(toChild) != 0
		|| pipe(toParent) != 0) {
		return 2;
	}
	int on = 1;
	setsockopt(sockets[0], SOL_SOCKET, SO_PASSCRED, &on, sizeof(on));

	struct sigaction action;
	memset(&action, 0, sizeof(action));
	action.sa_sigaction = uid_handler;
	action.sa_flags = SA_SIGINFO;
	sigaction(SIGUSR1, &action, NULL);
	sigaction(SIGUSR2, &action, NULL);
	pid_t parent = getpid();

	pid_t child = fork();
	if (child == 0) {
		sChildFailures = 0;
		if (become_root() != 0)
			_exit(1);
		struct ucred peer;
		socklen_t length = sizeof(peer);
		cexpect(call(getsockopt(sockets[1], SOL_SOCKET, SO_PEERCRED, &peer,
			&length)), 0, "SO_PEERCRED");
		cexpect(peer.uid, 0, "SO_PEERCRED uid inside");
		cexpect(peer.gid, 0, "SO_PEERCRED gid inside");

		// SCM_CREDENTIALS: its own IDs as it sees them
		char byte = 'c';
		struct iovec vector = { &byte, 1 };
		char control[CMSG_SPACE(sizeof(struct ucred))];
		struct msghdr message;
		memset(&message, 0, sizeof(message));
		message.msg_iov = &vector;
		message.msg_iovlen = 1;
		message.msg_control = control;
		message.msg_controllen = sizeof(control);
		struct cmsghdr* header = CMSG_FIRSTHDR(&message);
		header->cmsg_level = SOL_SOCKET;
		header->cmsg_type = SCM_CREDENTIALS;
		header->cmsg_len = CMSG_LEN(sizeof(struct ucred));
		struct ucred credentials = { getpid(), sUid, sGid };
		memcpy(CMSG_DATA(header), &credentials, sizeof(credentials));
		cexpect(call(sendmsg(sockets[1], &message, 0)), -EINVAL,
			"SCM_CREDENTIALS with the outside IDs");
		credentials.uid = 0;
		credentials.gid = 0;
		memcpy(CMSG_DATA(header), &credentials, sizeof(credentials));
		cexpect(call(sendmsg(sockets[1], &message, 0)), 1,
			"SCM_CREDENTIALS with its own IDs");

		// a signal from inside, and one from outside
		sigset_t set;
		sigemptyset(&set);
		sigaddset(&set, SIGUSR2);
		sigprocmask(SIG_BLOCK, &set, NULL);
		send_byte(toParent[1]);
		siginfo_t info;
		memset(&info, 0, sizeof(info));
		struct timespec timeout = { 10, 0 };
		cexpect(sigtimedwait(&set, &info, &timeout), SIGUSR2,
			"the parent's signal");
		cexpect(info.si_uid, 0, "si_uid from outside");
		cexpect(call(kill(parent, SIGUSR1)), 0, "kill() of the parent");
		wait_byte(toChild[0]);
		_exit(sChildFailures > 0 ? 1 : 0);
	}

	char byte;
	char control[CMSG_SPACE(sizeof(struct ucred))];
	struct iovec vector = { &byte, 1 };
	struct msghdr message;
	memset(&message, 0, sizeof(message));
	message.msg_iov = &vector;
	message.msg_iovlen = 1;
	message.msg_control = control;
	message.msg_controllen = sizeof(control);
	cexpect(call(recvmsg(sockets[0], &message, 0)), 1, "recvmsg()");
	struct cmsghdr* header = CMSG_FIRSTHDR(&message);
	struct ucred credentials = { 0, 9, 9 };
	if (header != NULL && header->cmsg_type == SCM_CREDENTIALS)
		memcpy(&credentials, CMSG_DATA(header), sizeof(credentials));
	cexpect(credentials.uid, sUid, "SCM_CREDENTIALS uid outside");
	cexpect(credentials.gid, sGid, "SCM_CREDENTIALS gid outside");

	wait_byte(toParent[0]);
	char line[128], want[128];
	status_line(child, "Uid:", line, sizeof(line));
	snprintf(want, sizeof(want), "Uid: %u %u %u %u", (unsigned)sUid,
		(unsigned)sUid, (unsigned)sUid, (unsigned)sUid);
	cexpect_text(line, want, "/proc/<inside>/status Uid outside");

	sSignalUid = -1;
	cexpect(call(kill(child, SIGUSR2)), 0, "kill() of the child");
	for (int i = 0; i < 1000 && sSignalUid == -1; i++)
		usleep(10000);
	cexpect(sSignalUid, sUid, "si_uid from inside");
	send_byte(toChild[1]);
	cexpect(wait_status(child), 0, "the child");
	return 0;
}


// #pragma mark - capabilities


static int
child_caps(void* argument)
{
	cexpect_caps(0, 0, "outside");
	cexpect(call(prctl(LX_PR_CAPBSET_DROP, CAP_NET_RAW_BIT, 0, 0, 0)), -EPERM,
		"PR_CAPBSET_DROP outside");
	cexpect(call(prctl(LX_PR_CAPBSET_READ, CAP_NET_RAW_BIT, 0, 0, 0)), 1,
		"PR_CAPBSET_READ outside");
	if (become_root() != 0)
		return 1;
	cexpect_caps(ALL_CAPS, ALL_CAPS, "inside");
	cexpect(call(prctl(LX_PR_CAPBSET_READ, 40, 0, 0, 0)), 1,
		"PR_CAPBSET_READ(40)");
	cexpect(call(prctl(LX_PR_CAPBSET_READ, 41, 0, 0, 0)), -EINVAL,
		"PR_CAPBSET_READ(41)");
	cexpect(call(prctl(LX_PR_CAPBSET_DROP, CAP_NET_RAW_BIT, 0, 0, 0)), 0,
		"PR_CAPBSET_DROP inside");
	cexpect(call(prctl(LX_PR_CAPBSET_READ, CAP_NET_RAW_BIT, 0, 0, 0)), 0,
		"PR_CAPBSET_READ after the drop");
	cexpect_caps(ALL_CAPS, ALL_CAPS, "the bounding set is for exec");
	cexpect(call(prctl(LX_PR_GET_SECUREBITS, 0, 0, 0, 0)), 0,
		"PR_GET_SECUREBITS");
	cexpect(set_caps(ALL_CAPS & ~(1ULL << CAP_NET_RAW_BIT), 0, 0), 0,
		"capset() dropping");
	cexpect_caps(ALL_CAPS & ~(1ULL << CAP_NET_RAW_BIT), 0, "after capset()");
	cexpect(set_caps(ALL_CAPS, ALL_CAPS, 0), -EPERM, "capset() raising");
	return 0;
}


struct caps_exec {
	uid_t	inside;		// the ID the caller maps its own to
	int		mode;		// 0, 1 bounding set, 2 NOROOT, 3 nnp, 4 dropped
	uint64_t permitted;
	uint64_t effective;
};


static int
child_caps_exec(void* argument)
{
	const struct caps_exec* how = argument;
	if (do_unshare(CLONE_NEWUSER) != 0 || map_self(how->inside, sUid, sGid) != 0)
		return 2;
	cexpect_caps(ALL_CAPS, ALL_CAPS, "before the exec");
	if (how->mode == 1)
		cexpect(call(prctl(LX_PR_CAPBSET_DROP, CAP_NET_RAW_BIT, 0, 0, 0)), 0,
			"PR_CAPBSET_DROP");
	if (how->mode == 2)
		cexpect(call(prctl(LX_PR_SET_SECUREBITS, LX_SECBIT_NOROOT, 0, 0, 0)),
			0, "PR_SET_SECUREBITS");
	if (how->mode == 3 || how->mode == 4) {
		cexpect(set_caps(ALL_CAPS & ~(1ULL << CAP_NET_RAW_BIT), 0, 0), 0,
			"capset()");
	}
	if (how->mode == 3)
		cexpect(call(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)), 0, "nnp");
	if (sChildFailures > 0)
		return 1;
	char permitted[32], effective[32];
	snprintf(permitted, sizeof(permitted), "%llx",
		(unsigned long long)how->permitted);
	snprintf(effective, sizeof(effective), "%llx",
		(unsigned long long)how->effective);
	execl(sSelf, sSelf, "--caps-probe", permitted, effective, (char*)NULL);
	return 3;
}


static int
child_setid(void* argument)
{
	if (become_root() != 0)
		return 1;
	cexpect(call(setuid(0)), 0, "setuid(0)");
	cexpect(call(setuid(5)), -EINVAL, "setuid() to an unmapped ID");
	cexpect(call(setuid(OVERFLOW_ID)), -EINVAL, "setuid(65534)");
	cexpect(call(setresuid(-1, 5, -1)), -EINVAL, "setresuid() unmapped");
	cexpect(call(setreuid(5, -1)), -EINVAL, "setreuid() unmapped");
	cexpect(call(setgid(5)), -EINVAL, "setgid() to an unmapped ID");
	cexpect(call(setresgid(-1, -1, 5)), -EINVAL, "setresgid() unmapped");
	cexpect(call(setresuid(-1, -1, -1)), 0, "setresuid(-1, -1, -1)");
	cexpect(call(setgid(0)), 0, "setgid(0)");
	gid_t group = 0;
	cexpect(call(setgroups(1, &group)), -EPERM, "setgroups() after deny");
	cexpect(getuid(), 0, "getuid() after all that");
	// without CAP_SETUID: only the IDs it has
	cexpect(set_caps(ALL_CAPS & ~(1ULL << CAP_SETUID_BIT),
		ALL_CAPS & ~(1ULL << CAP_SETUID_BIT), 0), 0, "capset()");
	cexpect(call(setuid(0)), 0, "setuid(0) without CAP_SETUID");
	return 0;
}


// #pragma mark - ns links, setns


static int
parse_link(const char* link, unsigned long* inode)
{
	char tail;
	return sscanf(link, "user:[%lu]%c", inode, &tail) == 1 ? 0 : -1;
}


static int
child_nslink(void* argument)
{
	char outer[64], inner[64], other[64];
	unsigned long inode;
	ns_link(0, outer, sizeof(outer));
	cexpect(parse_link(outer, &inode), 0, "the link's form");
	struct stat st;
	cexpect(call(stat("/proc/self/ns/user", &st)), 0, "stat()");
	cexpect(st.st_ino == inode, 1, "stat()'s inode is the link's");
	cexpect(call(lstat("/proc/self/ns/user", &st)), 0, "lstat()");
	cexpect(S_ISLNK(st.st_mode), 1, "a link");

	int toParent[2], toChild[2];
	if (pipe(toParent) != 0 || pipe(toChild) != 0)
		return 2;
	pid_t child = fork();
	if (child == 0) {
		sChildFailures = 0;
		ns_link(0, other, sizeof(other));
		cexpect_text(other, outer, "a child before unshare()");
		cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare()");
		ns_link(0, inner, sizeof(inner));
		cexpect(strcmp(inner, outer) != 0, 1, "a new namespace's link");
		unsigned long innerInode;
		cexpect(parse_link(inner, &innerInode), 0, "the new link's form");
		cexpect(call(stat("/proc/self/ns/user", &st)), 0, "stat() inside");
		cexpect(st.st_ino == innerInode, 1, "stat()'s inode inside");
		pid_t grandchild = fork();
		if (grandchild == 0) {
			char mine[64];
			ns_link(0, mine, sizeof(mine));
			struct stat own;
			stat("/proc/self/ns/user", &own);
			_exit(strcmp(mine, inner) == 0 && own.st_ino == innerInode
				? 0 : 1);
		}
		cexpect(wait_status(grandchild), 0,
			"a second process of the namespace");
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	wait_byte(toParent[0]);
	ns_link(child, other, sizeof(other));
	unsigned long childInode;
	cexpect(parse_link(other, &childInode), 0, "the child's link outside");
	cexpect(strcmp(other, outer) != 0, 1, "the child's namespace outside");
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)child);
	cexpect(call(stat(path, &st)), 0, "stat() of the child's");
	cexpect(st.st_ino == childInode, 1, "the child's inode");
	send_byte(toChild[1]);
	cexpect(wait_status(child), 0, "the child");
	return 0;
}


static int
setns_join(void* argument)
{
	int fd = (int)(intptr_t)argument;
	char before[64], after[64], target[64];
	ns_link(0, before, sizeof(before));
	cexpect(do_setns(fd, CLONE_NEWNET), -EINVAL, "the wrong type");
	cexpect(do_setns(fd, CLONE_NEWUSER), 0, "setns()");
	ns_link(0, after, sizeof(after));
	cexpect(strcmp(before, after) != 0, 1, "a new link after setns()");
	cexpect_caps(ALL_CAPS, ALL_CAPS, "after setns()");
	cexpect(do_setns(fd, 0), -EINVAL, "the current namespace");
	(void)target;
	return 0;
}


static int
setns_threaded(void* argument)
{
	int fd = (int)(intptr_t)argument;
	int fds[2];
	if (pipe(fds) != 0)
		return 2;
	pthread_t thread;
	if (pthread_create(&thread, NULL, blocked_thread,
			(void*)(intptr_t)fds[0]) != 0) {
		return 3;
	}
	cexpect(do_setns(fd, CLONE_NEWUSER), -EINVAL, "with a second thread");
	send_byte(fds[1]);
	pthread_join(thread, NULL);
	return 0;
}


static int
child_setns(void* argument)
{
	int toParent[2], toChild[2];
	if (pipe(toParent) != 0 || pipe(toChild) != 0)
		return 2;
	pid_t parent = getpid();
	pid_t child = fork();
	if (child == 0) {
		sChildFailures = 0;
		char path[64];
		snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)parent);
		int outer = open(path, O_RDONLY);
		cexpect(outer >= 0, 1, "opening the parent's namespace");
		cexpect(do_unshare(CLONE_NEWUSER), 0, "unshare()");
		cexpect(do_setns(outer, CLONE_NEWUSER), -EPERM,
			"back into the parent's namespace");
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	wait_byte(toParent[0]);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)child);
	int fd = open(path, O_RDONLY);
	cexpect(fd >= 0, 1, "opening the child's namespace");
	int plain = open("/proc/self/status", O_RDONLY);
	cexpect(do_setns(plain, 0), -EINVAL, "a descriptor of another kind");
	close(plain);
	cexpect(do_setns(-1, 0), -EBADF, "no descriptor");
	expect_exit(in_child(setns_threaded, (void*)(intptr_t)fd), 0,
		"setns() with a second thread");
	expect_exit(in_child(setns_join, (void*)(intptr_t)fd), 0,
		"setns() single-threaded");
	char inner[64], joined[64];
	ns_link(child, inner, sizeof(inner));
	// a joined process reports the child's namespace
	int sync[2];
	if (pipe(sync) != 0)
		return 3;
	pid_t joiner = fork();
	if (joiner == 0) {
		if (do_setns(fd, CLONE_NEWUSER) != 0)
			_exit(1);
		char mine[64];
		ns_link(0, mine, sizeof(mine));
		_exit(strcmp(mine, inner) == 0 ? 0 : 2);
	}
	cexpect(wait_status(joiner), 0, "the joined process's link");
	(void)joined;
	close(fd);
	send_byte(toChild[1]);
	cexpect(wait_status(child), 0, "the child");
	return 0;
}


// #pragma mark - clone


static long
raw_clone(unsigned long flags)
{
	return call(syscall(SYS_clone, flags, 0, 0, 0, 0));
}


struct clone_args_v0 {
	uint64_t flags;
	uint64_t pidfd;
	uint64_t child_tid;
	uint64_t parent_tid;
	uint64_t exit_signal;
	uint64_t stack;
	uint64_t stack_size;
	uint64_t tls;
};


static int
clone_child(int fromParent, int toParent, const char* outer)
{
	char inner[64];
	ns_link(0, inner, sizeof(inner));
	int failures = strcmp(inner, outer) == 0;
	if (getuid() != OVERFLOW_ID)
		failures++;
	send_byte(toParent);
	wait_byte(fromParent);
	if (getuid() != 0)
		failures++;
	return failures;
}


static int
child_clone(void* argument)
{
	int use3 = (int)(intptr_t)argument;
	char outer[64];
	ns_link(0, outer, sizeof(outer));
	int toParent[2], toChild[2];
	if (pipe(toParent) != 0 || pipe(toChild) != 0)
		return 2;
	long pid;
	if (use3) {
		struct clone_args_v0 args;
		memset(&args, 0, sizeof(args));
		args.flags = CLONE_NEWUSER;
		args.exit_signal = SIGCHLD;
		pid = call(syscall(SYS_clone3, &args, sizeof(args)));
	} else
		pid = raw_clone(CLONE_NEWUSER | SIGCHLD);
	if (pid == 0)
		_exit(clone_child(toChild[0], toParent[1], outer));
	cexpect(pid > 0, 1, use3 ? "clone3(CLONE_NEWUSER)" : "clone(CLONE_NEWUSER)");
	if (pid <= 0)
		return 1;
	wait_byte(toParent[0]);
	char path[64], text[64];
	snprintf(path, sizeof(path), "/proc/%ld/uid_map", pid);
	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sUid);
	cexpect(write_file(path, text), (long)strlen(text),
		"the parent writes the child's map");
	send_byte(toChild[1]);
	cexpect(wait_status((pid_t)pid), 0, "the child's checks");
	return 0;
}


// #pragma mark - set-uid files


/*!	Execs \a path ("--block" for Renguin's copy of this program, nothing for
	the host's su) with its standard input a pipe, and reads the effective
	user ID from its /proc/<pid>/status (as the caller sees it) once it
	runs: once the copy says so on a pipe (Haiku names the team before the
	load decides the IDs), once su has its name on the host (Linux commits
	both at once).
*/
static long
setuid_exec_euid(const char* path, int mode)
{
	int input[2], sync[2], ready[2];
	if (pipe(input) != 0 || pipe(sync) != 0 || pipe(ready) != 0)
		return -1;
	uid_t uid = getuid();
	gid_t gid = getgid();
	pid_t pid = fork();
	if (pid == 0) {
		close(input[1]);
		dup2(input[0], 0);
		int null = open("/dev/null", O_WRONLY);
		if (null >= 0) {
			dup2(null, 1);
			dup2(null, 2);
		}
		if (mode == 1 && prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
			_exit(80);
		if (mode == 2) {
			if (do_unshare(CLONE_NEWUSER) != 0
				|| map_self(0, uid, gid) != 0) {
				_exit(81);
			}
		}
		send_byte(sync[1]);
		close(ready[0]);
		char readyFD[16];
		snprintf(readyFD, sizeof(readyFD), "%d", ready[1]);
		if (sHost)
			execl(path, path, "root", "-c", "true", (char*)NULL);
		else
			execl(path, path, "--block", readyFD, (char*)NULL);
		_exit(82);
	}
	close(input[0]);
	close(sync[1]);
	close(ready[1]);
	char c;
	if (read(sync[0], &c, 1) != 1)
		return -2;
	if (!sHost && read(ready[0], &c, 1) != 1) {
		waitpid(pid, NULL, 0);
		return -4;
	}
	close(ready[0]);
	long euid = -3;
	char wantName[32];
	snprintf(wantName, sizeof(wantName), "Name: %s",
		sHost ? "su" : strrchr(path, '/') + 1);
	for (int i = 0; i < 500; i++) {
		char line[128];
		status_line(pid, "Name:", line, sizeof(line));
		// the name is cut at 15 characters
		if (line[0] != '\0' && strncmp(line, wantName, 6 + 15) == 0) {
			status_line(pid, "Uid:", line, sizeof(line));
			unsigned real, effective;
			if (sscanf(line, "Uid: %u %u", &real, &effective) == 2)
				euid = effective;
			break;
		}
		usleep(10000);
	}
	kill(pid, SIGKILL);
	close(input[1]);
	waitpid(pid, NULL, 0);
	return euid;
}


static int
child_setuid_file(void* argument)
{
	char copy[64];
	const char* path;
	long owner;
	if (sHost) {
		path = "/usr/bin/su";
		owner = 0;
		struct stat st;
		if (stat(path, &st) != 0 || (st.st_mode & S_ISUID) == 0
			|| st.st_uid != 0) {
			fprintf(stderr, "FAIL %s: no set-uid root %s on this host\n",
				sPart, path);
			return 1;
		}
	} else {
		snprintf(copy, sizeof(copy), "/tmp/rg-userns-suid-%d", (int)getpid());
		path = copy;
		owner = OTHER_ID;
		int from = open("/proc/self/exe", O_RDONLY);
		int to = open(copy, O_CREAT | O_WRONLY | O_TRUNC, 0755);
		if (from < 0 || to < 0)
			return 2;
		char buffer[65536];
		ssize_t bytes;
		while ((bytes = read(from, buffer, sizeof(buffer))) > 0) {
			if (write(to, buffer, bytes) != bytes)
				return 3;
		}
		close(from);
		close(to);
		cexpect(call(chown(copy, OTHER_ID, OTHER_ID)), 0, "chown()");
		cexpect(call(chmod(copy, 06755)), 0, "chmod()");
	}
	cexpect(setuid_exec_euid(path, 0), owner, "set-uid honoured, plain");
	cexpect(setuid_exec_euid(path, 1), sUid, "ignored under no_new_privs");
	cexpect(setuid_exec_euid(path, 2), sUid,
		"ignored for an owner unmapped in the namespace");
	if (!sHost)
		unlink(copy);
	return 0;
}


// #pragma mark - review regressions (R2 review)


struct race_state {
	volatile int stop;
	int victim;
	int target;
};


static void*
dup2_racer(void* argument)
{
	struct race_state* state = (struct race_state*)argument;
	while (!state->stop) {
		// the number the next /proc descriptor gets: a duplicate of the
		// victim there, then gone again
		if (dup2(state->victim, state->target) == state->target)
			close(state->target);
		if (dup2(state->victim, state->target + 1) == state->target + 1)
			close(state->target + 1);
	}
	return NULL;
}


/*!	A handle must belong to the open /proc file, not to whatever a racing
	thread put at its descriptor number: before the review a dup2() of a
	victim file onto the new number made the victim a map or ns/user file
	for every team (its writes swallowed, its fstat() an nsfs one).
*/
static int
child_handle_race(void* argument)
{
	char path[64];
	snprintf(path, sizeof(path), "/tmp/rg-userns-victim-%d", (int)getpid());
	int victim = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
	if (victim < 0)
		return 2;
	struct stat want;
	if (fstat(victim, &want) != 0)
		return 3;
	int probe = open("/dev/null", O_RDONLY);
	if (probe < 0)
		return 4;
	close(probe);

	struct race_state state = { 0, victim, probe };
	pthread_t thread;
	if (pthread_create(&thread, NULL, dup2_racer, &state) != 0)
		return 5;
	int swallowed = 0, faked = 0;
	time_t end = time(NULL) + 3;
	for (int i = 0; i < 4000 && time(NULL) < end; i++) {
		int fd = open(i % 2 == 0 ? "/proc/self/uid_map"
			: "/proc/self/ns/user", i % 2 == 0 ? O_WRONLY : O_RDONLY);
		if (fd >= 0)
			close(fd);
		char c = 'a' + i % 26;
		if (pwrite(victim, &c, 1, i % 64) != 1 || write(victim, &c, 1) != 1)
			swallowed++;
		struct stat st;
		if (fstat(victim, &st) != 0 || st.st_dev != want.st_dev
			|| st.st_ino != want.st_ino || !S_ISREG(st.st_mode)) {
			faked++;
		}
	}
	state.stop = 1;
	pthread_join(thread, NULL);
	cexpect(swallowed, 0, "writes to the victim that failed");
	cexpect(faked, 0, "fstat() of the victim not its own");

	// and another team's view of it
	pid_t pid = fork();
	if (pid == 0) {
		int fd = open(path, O_WRONLY);
		_exit(fd >= 0 && write(fd, "x", 1) == 1 ? 0 : 1);
	}
	cexpect(wait_status(pid), 0, "another team's write to the victim");
	close(victim);
	unlink(path);
	return 0;
}


struct scan_result {
	int found;
	int opened;
};


//! Entries of \a dir whose name a /proc snapshot had, opened if possible.
static void
scan_snapshots(const char* dir, struct scan_result* result)
{
	int fd = open(dir, O_RDONLY | O_DIRECTORY);
	if (fd < 0)
		return;
	char buffer[4096];
	long bytes;
	while ((bytes = syscall(SYS_getdents64, fd, buffer, sizeof(buffer))) > 0) {
		for (long offset = 0; offset < bytes;) {
			struct {
				uint64_t ino;
				int64_t off;
				unsigned short reclen;
				unsigned char type;
				char name[];
			}* entry = (void*)(buffer + offset);
			if (strncmp(entry->name, ".renguin-proc-", 14) == 0
				&& strcmp(entry->name, ".renguin-proc-dir") != 0) {
				result->found++;
				char path[512];
				snprintf(path, sizeof(path), "%s/%s", dir, entry->name);
				int file = open(path, O_RDWR);
				if (file >= 0) {
					result->opened++;
					close(file);
				}
			}
			offset += entry->reclen;
		}
	}
	close(fd);
}


/*!	No other team reaches an open /proc file by name: before the review
	each was a temporary file, created by name and unlinked only after its
	content was written and opened again.
*/
static int
child_snapshot_names(void* argument)
{
	int toParent[2];
	if (pipe(toParent) != 0)
		return 2;
	pid_t opener = fork();
	if (opener == 0) {
		close(toParent[0]);
		send_byte(toParent[1]);
		time_t end = time(NULL) + 3;
		for (int i = 0; i < 4000 && time(NULL) < end; i++) {
			int fd = open(i % 2 == 0 ? "/proc/self/status"
				: "/proc/self/uid_map", i % 2 == 0 ? O_RDONLY : O_WRONLY);
			if (fd >= 0)
				close(fd);
		}
		_exit(0);
	}
	close(toParent[1]);
	wait_byte(toParent[0]);
	struct scan_result result = { 0, 0 };
	for (int i = 0; i < 400; i++) {
		scan_snapshots("/boot/system/cache/tmp", &result);
		scan_snapshots("/tmp", &result);
		int status;
		if (waitpid(opener, &status, WNOHANG) == opener) {
			opener = -1;
			break;
		}
	}
	if (opener > 0)
		cexpect(wait_status(opener), 0, "the opener");
	cexpect(result.found, 0, "snapshot files seen by name");
	cexpect(result.opened, 0, "snapshot files opened by another team");
	return 0;
}


/*!	A team holding many ns/user descriptors takes nothing from another:
	before the review the handles were a global table of 64, the oldest
	evicted, so the other team's map descriptor became read-only (EBADF)
	and its ns/user descriptor no namespace (EINVAL).
*/
static int
child_handles_many(void* argument)
{
	int toParent[2], toChild[2], toFlooder[2], fromFlooder[2];
	if (pipe(toParent) != 0 || pipe(toChild) != 0 || pipe(toFlooder) != 0
		|| pipe(fromFlooder) != 0) {
		return 2;
	}
	pid_t target = fork();
	if (target == 0) {
		sChildFailures = 0;
		cexpect(do_unshare(CLONE_NEWUSER), 0, "the target's unshare");
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		cexpect(getuid(), 0, "the target's getuid() after the write");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	wait_byte(toParent[0]);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/uid_map", (int)target);
	int map = open(path, O_WRONLY);
	cexpect(map >= 0, 1, "opening the target's uid_map");
	snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)target);
	int ns = open(path, O_RDONLY);
	cexpect(ns >= 0, 1, "opening the target's ns/user");

	pid_t flooder = fork();
	if (flooder == 0) {
		int count = 0;
		for (int i = 0; i < 100; i++) {
			if (open("/proc/self/ns/user", O_RDONLY) >= 0)
				count++;
		}
		send_byte(fromFlooder[1]);
		wait_byte(toFlooder[0]);
		_exit(count == 100 ? 0 : 1);
	}
	wait_byte(fromFlooder[0]);

	char text[64];
	snprintf(text, sizeof(text), "0 %u 1", (unsigned)sUid);
	cexpect(write_fd(map, text), (long)strlen(text),
		"the map write after another team's 100 descriptors");
	close(map);
	pid_t joiner = fork();
	if (joiner == 0) {
		if (do_setns(ns, CLONE_NEWUSER) != 0)
			_exit(1);
		_exit(getuid() == 0 ? 0 : 2);
	}
	cexpect(wait_status(joiner), 0, "setns() after them");
	close(ns);
	send_byte(toFlooder[1]);
	cexpect(wait_status(flooder), 0, "the flooder");
	send_byte(toChild[1]);
	cexpect(wait_status(target), 0, "the target");
	return 0;
}


/*!	--secure-probe: its exit status says what the exec made of it: 1 for
	AT_SECURE, 2 when LD_PRELOAD survived, 4 for effective ID 0.
*/
static int
secure_probe(void)
{
	int result = 0;
	if (getauxval(AT_SECURE) != 0)
		result |= 1;
	if (getenv("LD_PRELOAD") != NULL)
		result |= 2;
	if (geteuid() == 0)
		result |= 4;
	return result;
}


/*!	--secure-root (Renguin, RENGUIN_ROOT=1): a set-uid root copy of this
	program, run by a non-root user of a namespace with a multi-ID map,
	gets AT_SECURE (bprm->secureexec: the effective ID changed), and glibc
	then drops LD_PRELOAD; a plain exec gets neither.
*/
static int
secure_root(void)
{
	sPart = "at_secure";
	sChildFailures = 0;
	char copy[64];
	snprintf(copy, sizeof(copy), "/tmp/rg-userns-secure-%d", (int)getpid());
	int from = open("/proc/self/exe", O_RDONLY);
	int to = open(copy, O_CREAT | O_WRONLY | O_TRUNC, 0755);
	if (from < 0 || to < 0)
		return 2;
	char buffer[65536];
	ssize_t bytes;
	while ((bytes = read(from, buffer, sizeof(buffer))) > 0) {
		if (write(to, buffer, bytes) != bytes)
			return 3;
	}
	close(from);
	close(to);
	cexpect(call(chmod(copy, 04755)), 0, "chmod() of the root-owned copy");

	int toChild[2], toParent[2];
	if (pipe(toChild) != 0 || pipe(toParent) != 0)
		return 4;
	pid_t child = fork();
	if (child == 0) {
		if (do_unshare(CLONE_NEWUSER) != 0)
			_exit(10);
		send_byte(toParent[1]);
		wait_byte(toChild[0]);
		if (setgid(3) != 0 || setuid(5) != 0)
			_exit(11);
		char* environment[] = { (char*)"LD_PRELOAD=/rg-userns-none.so", NULL };
		pid_t plain = fork();
		if (plain == 0) {
			execle(sSelf, sSelf, "--secure-probe", (char*)NULL, environment);
			_exit(12);
		}
		int status = wait_status(plain);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 2)
			_exit(20 + (WIFEXITED(status) ? WEXITSTATUS(status) : 9));
		execle(copy, copy, "--secure-probe", (char*)NULL, environment);
		_exit(13);
	}
	wait_byte(toParent[0]);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/gid_map", (int)child);
	cexpect(write_file(path, "0 0 1\n1 5000 10\n"), 16, "the gid_map");
	snprintf(path, sizeof(path), "/proc/%d/uid_map", (int)child);
	cexpect(write_file(path, "0 0 1\n1 5000 10\n"), 16, "the uid_map");
	send_byte(toChild[1]);
	int status = wait_status(child);
	// AT_SECURE, LD_PRELOAD dropped, effective ID 0
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 5) {
		fprintf(stderr, "FAIL at_secure: status %#x: the plain exec gives "
			"exit 2 (no AT_SECURE, LD_PRELOAD kept), the set-uid one exit 5 "
			"(AT_SECURE, LD_PRELOAD dropped, euid 0); 20 + n is the plain "
			"one's n\n", status);
		sChildFailures++;
	}
	unlink(copy);
	return sChildFailures > 0 ? 1 : 0;
}


static int
child_at_secure(void* argument)
{
	char* environment[] = { (char*)"RENGUIN_ROOT=1", NULL };
	execle(sSelf, sSelf, "--secure-root", (char*)NULL, environment);
	return 3;
}


//! System V IPC and signalfd: IDs as the caller's namespace sees them.
static void
ipc_ids_check(uid_t uid, gid_t gid, const char* where)
{
	char what[128];
	int shm = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0600);
	cexpect(shm >= 0, 1, "shmget()");
	struct shmid_ds ds;
	memset(&ds, 0, sizeof(ds));
	cexpect(call(shmctl(shm, IPC_STAT, &ds)), 0, "IPC_STAT");
	snprintf(what, sizeof(what), "shm uid %s", where);
	cexpect(ds.shm_perm.uid, uid, what);
	snprintf(what, sizeof(what), "shm cuid %s", where);
	cexpect(ds.shm_perm.cuid, uid, what);
	snprintf(what, sizeof(what), "shm gid %s", where);
	cexpect(ds.shm_perm.gid, gid, what);
	cexpect(call(shmctl(shm, IPC_SET, &ds)), 0, "IPC_SET of its own IDs");
	shmctl(shm, IPC_RMID, NULL);

	int queue = msgget(IPC_PRIVATE, IPC_CREAT | 0600);
	cexpect(queue >= 0, 1, "msgget()");
	struct msqid_ds qs;
	memset(&qs, 0, sizeof(qs));
	cexpect(call(msgctl(queue, IPC_STAT, &qs)), 0, "msg IPC_STAT");
	snprintf(what, sizeof(what), "msg uid %s", where);
	cexpect(qs.msg_perm.uid, uid, what);
	msgctl(queue, IPC_RMID, NULL);

	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGUSR1);
	sigprocmask(SIG_BLOCK, &set, NULL);
	int sfd = signalfd(-1, &set, 0);
	cexpect(sfd >= 0, 1, "signalfd()");
	kill(getpid(), SIGUSR1);
	struct signalfd_siginfo info;
	memset(&info, 0, sizeof(info));
	cexpect(read(sfd, &info, sizeof(info)), (long)sizeof(info),
		"reading the signalfd");
	snprintf(what, sizeof(what), "ssi_uid %s", where);
	cexpect(info.ssi_uid, uid, what);
	close(sfd);
	sigprocmask(SIG_UNBLOCK, &set, NULL);
}


static int
child_ipc_ids(void* argument)
{
	ipc_ids_check(sUid, sGid, "outside");
	if (become_root() != 0)
		return 1;
	ipc_ids_check(0, 0, "inside");

	// an unmapped ID: EINVAL (ipc_update_perm())
	int shm = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0600);
	struct shmid_ds ds;
	memset(&ds, 0, sizeof(ds));
	shmctl(shm, IPC_STAT, &ds);
	ds.shm_perm.uid = 5;
	cexpect(call(shmctl(shm, IPC_SET, &ds)), -EINVAL,
		"IPC_SET of an unmapped uid");
	ds.shm_perm.uid = 0;
	ds.shm_perm.gid = 5;
	cexpect(call(shmctl(shm, IPC_SET, &ds)), -EINVAL,
		"IPC_SET of an unmapped gid");
	shmctl(shm, IPC_RMID, NULL);
	return 0;
}


/*!	Open /proc files hold their snapshots in kernel memory until their
	descriptors go (R2 review, second round): a team that opens a large
	/proc/self/maps again and again is refused with ENOMEM once its budget
	is spent, another team still opens /proc files, and after the close the
	opens work again. On Linux nothing is pinned: 256 opens all work.
*/
static int
child_proc_budget(void* argument)
{
	static char text[1024 * 1024];
	long size = 0;
	for (int i = 0; i < 20000 && size < 300 * 1024; i++) {
		void* page = mmap(NULL, 4096, i % 2 == 0 ? PROT_READ
			: PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (page == MAP_FAILED)
			return 2;
		if (i % 500 == 499)
			size = read_file("/proc/self/maps", text, sizeof(text));
	}
	if (size < 128 * 1024) {
		fprintf(stderr, "FAIL %s: /proc/self/maps has only %ld bytes\n",
			sPart, size);
		return 3;
	}

	static int fds[256];
	int count = 0;
	long error = 0;
	for (int i = 0; i < 256; i++) {
		int fd = open("/proc/self/maps", O_RDONLY);
		if (fd < 0) {
			error = -errno;
			break;
		}
		fds[count++] = fd;
	}
	if (sHost)
		cexpect(error, 0, "256 opens of a large /proc/self/maps");
	else {
		cexpect(error, -ENOMEM, "opens past the budget");
		if (count < 8 || count > 64) {
			fprintf(stderr, "FAIL %s: %d opens of %ld bytes before ENOMEM, "
				"want 8 to 64 (8 MiB)\n", sPart, count, size);
			sChildFailures++;
		}
	}

	pid_t pid = fork();
	if (pid == 0) {
		char status[4096];
		_exit(read_file("/proc/self/status", status, sizeof(status)) > 0
			? 0 : 1);
	}
	cexpect(wait_status(pid), 0, "another team's /proc open meanwhile");

	for (int i = 0; i < count; i++)
		close(fds[i]);
	for (int i = 0; i < 8; i++) {
		long again = read_file("/proc/self/maps", text, sizeof(text));
		if (again <= 0) {
			cexpect(again, 1, "an open after the close");
			break;
		}
	}
	return 0;
}


// #pragma mark -


static int
child_maxns(void* argument)
{
	cexpect(become_root(), 0, "a user namespace");
	cexpect(write_file("/proc/sys/user/max_user_namespaces", "1"), 1,
		"write 1 to max_user_namespaces");
	char text[32];
	read_file("/proc/sys/user/max_user_namespaces", text, sizeof(text));
	cexpect_text(text, "1\n", "max_user_namespaces read back");
	cexpect(do_unshare(CLONE_NEWUSER), 0, "one namespace below");
	// PR #108 review: root of the namespace below raises its own limit;
	// the one above still counts
	cexpect(map_self(0, 0, 0), 0, "root of the namespace below");
	cexpect(write_file("/proc/sys/user/max_user_namespaces", "100"), 3,
		"its own limit raised to 100");
	cexpect(do_unshare(CLONE_NEWUSER), -ENOSPC,
		"one more below that (the limit of 1 above)");
	return sChildFailures > 0 ? 1 : 0;
}


//! PR #108 review: without CAP_SYS_RESOURCE over its namespace, no write
static int
child_maxns_unprivileged(void* argument)
{
	uid_t uid = getuid();
	gid_t gid = getgid();
	cexpect(do_unshare(CLONE_NEWUSER), 0, "a user namespace");
	cexpect(map_self(uid != 0 ? uid : 1000, uid, gid), 0,
		"not root in it");
	// the namespace's creator keeps every capability in it until it drops
	// them (or execs as a non-root user)
	cexpect(set_caps(0, 0, 0), 0, "every capability dropped");
	cexpect(write_file("/proc/sys/user/max_user_namespaces", "5"), -EACCES,
		"a write without CAP_SYS_RESOURCE");
	return sChildFailures > 0 ? 1 : 0;
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	sSelf = argv[0];
	if (argc > 3 && strcmp(argv[1], "--caps-probe") == 0)
		return caps_probe(argv[2], argv[3]);
	if (argc > 2 && strcmp(argv[1], "--block") == 0)
		return block_probe(argv[2]);
	if (argc > 1 && strcmp(argv[1], "--root-probe") == 0)
		return root_probe();
	if (argc > 1 && strcmp(argv[1], "--secure-probe") == 0)
		return secure_probe();
	if (argc > 1 && strcmp(argv[1], "--secure-root") == 0)
		return secure_root();
	if (argc > 1 && strcmp(argv[1], "--host") == 0)
		sHost = 1;
	sUid = getuid();
	sGid = getgid();

	static char self[1024];
	if (sSelf[0] != '/') {
		if (getcwd(self, sizeof(self) - 64) == NULL)
			return 2;
		strncat(self, "/", sizeof(self) - strlen(self) - 1);
		strncat(self, sSelf, sizeof(self) - strlen(self) - 1);
		sSelf = self;
	}

	begin_part("unshare");
	expect_exit(in_child(child_unshare, NULL), 0, "the checks");
	end_part();

	begin_part("errors");
	expect_exit(in_child(child_errors, NULL), 0, "the checks");
	end_part();

	// prints its own line
	in_child(child_depth, NULL);

	begin_part("maps_unpriv");
	expect_exit(in_child(child_maps_unpriv, NULL), 0, "the checks");
	end_part();

	begin_part("maps_priv");
	expect_exit(in_child(child_maps_priv, NULL), 0, "the checks");
	end_part();

	begin_part("maps_root");
	if (!sHost) {
		expect_exit(in_child(child_maps_root, NULL), 0,
			"the RENGUIN_ROOT writer");
	}
	end_part();

	begin_part("maps_errors");
	expect_exit(in_child(child_maps_errors, NULL), 0, "the checks");
	end_part();

	begin_part("opener");
	expect_exit(in_child(child_opener, NULL), 0, "the checks");
	end_part();

	begin_part("ids");
	expect_exit(in_child(child_ids, NULL), 0, "the checks");
	end_part();

	begin_part("ids_cross");
	expect_exit(in_child(child_ids_cross, NULL), 0, "the checks");
	end_part();

	begin_part("caps");
	expect_exit(in_child(child_caps, NULL), 0, "the checks");
	end_part();

	begin_part("caps_exec");
	const uint64_t noRaw = ALL_CAPS & ~(1ULL << CAP_NET_RAW_BIT);
	struct caps_exec root = { 0, 0, ALL_CAPS, ALL_CAPS };
	expect_exit(in_child(child_caps_exec, &root), 0, "ID 0 keeps them");
	struct caps_exec user = { 1000, 0, 0, 0 };
	expect_exit(in_child(child_caps_exec, &user), 0, "ID 1000 loses them");
	struct caps_exec bounded = { 0, 1, noRaw, noRaw };
	expect_exit(in_child(child_caps_exec, &bounded), 0, "the bounding set");
	struct caps_exec noroot = { 0, 2, 0, 0 };
	expect_exit(in_child(child_caps_exec, &noroot), 0, "SECBIT_NOROOT");
	struct caps_exec nnp = { 0, 3, noRaw, noRaw };
	expect_exit(in_child(child_caps_exec, &nnp), 0,
		"no_new_privs: not regained");
	struct caps_exec dropped = { 0, 4, ALL_CAPS, ALL_CAPS };
	expect_exit(in_child(child_caps_exec, &dropped), 0,
		"without no_new_privs: regained");
	end_part();

	begin_part("setid");
	expect_exit(in_child(child_setid, NULL), 0, "the checks");
	end_part();

	begin_part("nslink");
	expect_exit(in_child(child_nslink, NULL), 0, "the checks");
	end_part();

	begin_part("setns");
	expect_exit(in_child(child_setns, NULL), 0, "the checks");
	end_part();

	begin_part("clone");
	expect_exit(in_child(child_clone, (void*)(intptr_t)0), 0, "clone()");
	expect_exit(in_child(child_clone, (void*)(intptr_t)1), 0, "clone3()");
	end_part();

	begin_part("setuid_file");
	expect_exit(in_child(child_setuid_file, NULL), 0, "the checks");
	end_part();

	begin_part("handle_race");
	expect_exit(in_child(child_handle_race, NULL), 0, "the checks");
	end_part();

	begin_part("snapshot_names");
	expect_exit(in_child(child_snapshot_names, NULL), 0, "the checks");
	end_part();

	begin_part("handles_many");
	expect_exit(in_child(child_handles_many, NULL), 0, "the checks");
	end_part();

	begin_part("at_secure");
	if (!sHost) {
		expect_exit(in_child(child_at_secure, NULL), 0,
			"the RENGUIN_ROOT writer");
	}
	end_part();

	begin_part("ipc_ids");
	expect_exit(in_child(child_ipc_ids, NULL), 0, "the checks");
	end_part();

	begin_part("proc_budget");
	expect_exit(in_child(child_proc_budget, NULL), 0, "the checks");
	end_part();

	begin_part("maxns");
	expect_exit(in_child(child_maxns, NULL), 0, "the checks");
	expect_exit(in_child(child_maxns_unprivileged, NULL), 0,
		"the unprivileged writer");
	end_part();

	if (sFailures == 0)
		printf("ok\n");
	return sFailures > 0 ? 1 : 0;
}
