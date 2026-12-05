/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Mount namespaces, R3b (batch 17; docs/design/renguin-security-model.md
 * section 4.3): new file systems, pivot_root(), MS_MOVE, chroot() inside a
 * namespace, mount_too_revealing(), and a bubblewrap-like sandbox end to
 * end. Static glibc program, as libc-mountns (R3a). One line per part,
 * then "ok"; each part runs in fork()ed children inside
 * unshare(CLONE_NEWUSER | CLONE_NEWNS). The expectations were written from
 * the Linux 6.1 sources (fs/namespace.c: do_new_mount(), do_move_mount(),
 * pivot_root(), mount_too_revealing(), mnt_already_visible(); mm/shmem.c
 * shmem_parse_one(); fs/devpts/inode.c; ipc/mqueue.c; fs/open.c
 * ksys_chroot()) and checked by running this program natively on a Linux
 * host as an unprivileged user ("libc-mountns2 --host"): the checks marked
 * Renguin-only are Renguin's documented deviations. "--only <part>" runs
 * one part.
 *
 * Linux mounts proc only in a PID namespace its user namespace owns, and
 * mqueue only in an IPC namespace it owns; Renguin has neither until R4,
 * so those parts ask for CLONE_NEWPID | CLONE_NEWIPC and, when that is
 * EINVAL (Renguin before R4), go on without (security model section 4.3,
 * "New proc mounts": a proc mount shows the single PID view).
 *
 *  tmpfs       size= and mode= options, statfs (TMPFS_MAGIC, the size),
 *              ENOSPC past the size, unknown options EINVAL; the files are
 *              seen only inside; umount2() uncovers the directory; the
 *              memory comes back: 24 mounts of 48 MiB each, one after
 *              another, in a 1 GiB machine; a descriptor kept past
 *              umount2(MNT_DETACH) still reads and writes
 *  proc        a new proc mount: self, the team's own directory, cpuinfo,
 *              PROC_SUPER_MAGIC, mountinfo "proc"; a bind of /proc (what
 *              bubblewrap does without a PID namespace)
 *  devpts      two new instances: each one's ptmx gives pty 0, the slave
 *              opens through its own instance only, data flows, readdir
 *              lists ptmx and the pty; the entry goes with the pty
 *  mqueue      an mqueue mount: an empty directory, MQUEUE_MAGIC,
 *              mountinfo "mqueue"
 *  pivot       pivot_root() into a tmpfs, then umount2(old root,
 *              MNT_DETACH): no route reaches the old root (absolute paths,
 *              "..", *at() from "/", /proc/self/root, exec, AF_UNIX
 *              connect, mountinfo); the working directory at the old root
 *              moves to the new one; one outside the new root stays where
 *              it was (getcwd() ENOENT, relative opens work); the errors of
 *              pivot_root()
 *  pivotlocked locked mounts across pivot_root(): the copied root's lock
 *              moves to the new root, so the old root unmounts; mounts below
 *              it stay locked (umount2 EINVAL, remount rw EPERM, a bind of
 *              one keeps its locked flags)
 *  chroot      chroot() inside a namespace: needs CAP_SYS_CHROOT in the
 *              user namespace (EPERM without), not stopped by
 *              no_new_privs; ".." stays at the root, /proc/self/root is the
 *              root, exec inside works; a descriptor from before chroot()
 *              leads out of the root but never out of the namespace's
 *              table; unshare(CLONE_NEWUSER) chrooted EPERM
 *  revealing   mount_too_revealing(): a new proc mount in a user namespace
 *              whose /proc has a locked mount on a non-empty directory is
 *              EPERM; without it, allowed; a recursive bind of /proc is not
 *              a new proc mount and keeps the mask
 *  bwrap       bubblewrap's sequence: unshare user and mount, a tmpfs base,
 *              pivot_root(base, "oldroot"), read-only binds of /usr and of
 *              a program directory, /proc bound, /dev a tmpfs with binds of
 *              null, zero, full, random, urandom and tty, a devpts instance
 *              with ptmx, the old root detached, pivot_root(".", "."),
 *              umount2(".", MNT_DETACH), exec of a program inside, which
 *              checks its world
 *  bwrapreal   (R5) bubblewrap 0.12 as Flatpak and real sandboxes run it:
 *              --ro-bind / / (the whole old root, "/oldroot/" onto
 *              "/newroot/") and --ro-bind /bin /usr/bin over it, each bind
 *              found as bubblewrap finds it: readlink() of
 *              /oldroot/proc/self/fd/N for the destination, that path in
 *              /oldroot/proc/self/mountinfo, then a read-only remount; the
 *              old root detached, the second pivot; then /bin/sh and this
 *              test's directory must be there, and read-only
 *  bwrapsys    (R5) what Flatpak asks bubblewrap for /sys: a tmpfs new root
 *              with --ro-bind /sys/block, /sys/bus, /sys/class, /sys/dev and
 *              /sys/devices from the old root (each found through the fd
 *              link and mountinfo, as bwrapreal), then after the pivot each
 *              is a directory that can be read
 *  opath       (PR #108 review) an O_PATH descriptor of a device
 *              (/dev/null) and of a FIFO inside a namespace: fstat()
 *              works; fcntl(F_SETFL), read(), ioctl() and fsync() are
 *              EBADF (on PR #108, F_SETFL reached the driver with no
 *              cookie: a kernel crash)
 *  bindlock    (PR #108 review) a file of a read-only, locked bind, bound
 *              through /proc/self/fd/<n> of an O_RDONLY descriptor onto a
 *              file of a newer read-write mount of the same volume: the
 *              bind is refused (EINVAL: its mount unknown) or keeps the
 *              lock (a read-write remount is EPERM); the file is not
 *              writable either way
 *  predesc     descriptors opened before unshare(): after pivot_root() and
 *              the old root's detach they still read, write and walk down
 *              (Linux's semantics; "..": Renguin-only, stays); one opened
 *              through a read-only bind stays read-only
 *  noexec      a noexec mount: mmap(PROT_EXEC) EPERM, mprotect() adding
 *              PROT_EXEC EACCES
 *  move        MS_MOVE: the mount moves, its old place shows what it
 *              covered; not a mount root EINVAL, a locked one EINVAL, below
 *              itself ELOOP
 *
 * The security review of R3b (PR #92):
 *  tmpfsmeta   hard links, empty user.* attributes and symbolic link
 *              targets fill a size=1m tmpfs (ENOSPC, at most 6000 of
 *              them) and come back when removed (finding 1)
 *  pivotsibling a sibling forked before pivot_root() with its working
 *              directory at "/", and one chroot()ed to "/", move to the
 *              new root and cannot reach the detached old one (finding 2)
 *  proclinkscope openat2() through /proc's cwd, root and fd/<n> with
 *              RESOLVE_NO_XDEV, RESOLVE_BENEATH, RESOLVE_IN_ROOT: EXDEV
 *              (finding 4)
 *  noexecrace  mprotect(PROT_EXEC) by another thread while mmap() of a
 *              noexec file runs never succeeds (finding 3; best effort)
 *  fdrace      (PR #108 review, second round) an open's mount marks and
 *              record never land on another open file description: while
 *              one thread opens a file of a read-write mount again and
 *              again, another closes that descriptor number and dup2()s
 *              onto it a descriptor of a locked read-only file opened
 *              before unshare() (no record: a bind of it is EINVAL); after
 *              three seconds the bind of that descriptor is still EINVAL
 *              (a race: best effort, it may miss the window on old code)
 *  readrace    (PR #108 review, third round; the reviewer's reproducer)
 *              while one thread dup2()s a writable file and a file of a
 *              read-only bind onto the same number, another opens
 *              /proc/self/fd/<n> O_WRONLY for three seconds: the read-only
 *              file is never opened for writing (on old code the mount's
 *              flags and the file were looked up separately, from two
 *              descriptions; best effort)
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <pthread.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef CLONE_NEWUSER
#define CLONE_NEWUSER 0x10000000
#endif
#define TMPFS_MAGIC_			0x01021994
#define PROC_SUPER_MAGIC_		0x9fa0
#define DEVPTS_SUPER_MAGIC_		0x1cd1
#define MQUEUE_MAGIC_			0x19800202

static int sHost;
static const char* sPart;
static int sPartFailures;
static int sFailures;
static int sChildFailures;
static char sBase[256];		// the work directory
static char sSelfCopy[512];	// a copy of this program in the work directory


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
	fflush(stdout);
	sFailures += sPartFailures;
}


/*!	R5: a failure line also to the kernel's log (renguin_test keeps only
	the start of a program's output), as libc-ns does
*/
static int sLogFd = -1;
	// /dev/dprintf, opened at the start: after a pivot_root() there is no
	// /dev to open it from


static void
log_failure(const char* text)
{
	if (sHost || sLogFd < 0)
		return;
	if (write(sLogFd, text, strlen(text)) < 0)
		;
}


//! In a child: one check
static void
cexpect(long result, long want, const char* what)
{
	if (result != want) {
		char text[700];
		snprintf(text, sizeof(text), "libc-mountns2 FAIL %s: %s gave %ld, "
			"want %ld\n", sPart, what, result, want);
		log_failure(text);
		printf("FAIL %s: %s gave %ld, want %ld\n", sPart, what, result,
			want);
		fflush(stdout);
		sChildFailures++;
	}
}


//! Runs \a function in a fork()ed child; its failures count for the part
static void
in_child(void (*function)(void))
{
	fflush(stdout);
	fflush(stderr);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		function();
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status;
	if (pid < 0 || waitpid(pid, &status, 0) != pid) {
		printf("FAIL %s: fork\n", sPart);
		sPartFailures++;
		return;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (!WIFEXITED(status))
			printf("FAIL %s: child status %#x\n", sPart, status);
		sPartFailures++;
	}
}


static const char*
P(const char* relative)
{
	static char buffers[8][512];
	static int next;
	char* out = buffers[next++ % 8];
	snprintf(out, 512, "%s/%s", sBase, relative);
	return out;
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


//! The first line of a file, or "errno <n>"
static const char*
read_file(const char* path)
{
	static char buffer[256];
	buffer[0] = '\0';
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		snprintf(buffer, sizeof(buffer), "errno %d", errno);
		return buffer;
	}
	ssize_t bytes = read(fd, buffer, sizeof(buffer) - 1);
	close(fd);
	buffer[bytes > 0 ? bytes : 0] = '\0';
	char* newline = strchr(buffer, '\n');
	if (newline != NULL)
		*newline = '\0';
	return buffer;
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


/*!	unshare(CLONE_NEWUSER | CLONE_NEWNS | \a extra), then the maps: the
	caller's IDs are 0 inside. Returns 0 or -errno.
*/
static int
enter_namespace_with(int extra)
{
	uid_t uid = getuid();
	gid_t gid = getgid();
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS | extra) != 0)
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


static int
enter_namespace(void)
{
	return enter_namespace_with(0);
}


/*!	A user and mount namespace with a PID and an IPC namespace of its own
	where there are such (Linux mounts proc and mqueue only for those);
	Renguin before R4 refuses them (EINVAL) and goes on without. With a PID
	namespace, the rest runs in a child (pid 1 there); this process waits
	and exits with its status.
*/
static int
enter_proc_namespace(void)
{
	int result = enter_namespace_with(CLONE_NEWPID | CLONE_NEWIPC);
	if (result == -EINVAL && !sHost)
		return enter_namespace();
	if (result != 0)
		return result;
	fflush(stdout);
	pid_t pid = fork();
	if (pid < 0)
		return -errno;
	if (pid == 0)
		return 0;
	int status;
	if (waitpid(pid, &status, 0) != pid)
		_exit(1);
	_exit(WIFEXITED(status) ? WEXITSTATUS(status) : 1);
}


static long
bind_mount(const char* source, const char* target, unsigned long flags)
{
	return call(mount(source, target, NULL, MS_BIND | flags, NULL));
}


static long
remount(const char* target, unsigned long flags)
{
	return call(mount(NULL, target, NULL, MS_REMOUNT | MS_BIND | flags,
		NULL));
}


/*!	A bind remount keeping the flags the mount already has (statvfs()), as
	bubblewrap does: a copied mount may have nosuid or nodev locked
*/
static long
remount_keep(const char* target, unsigned long flags)
{
	struct statvfs fs;
	if (statvfs(target, &fs) != 0)
		return -errno;
	if ((fs.f_flag & ST_NOSUID) != 0)
		flags |= MS_NOSUID;
	if ((fs.f_flag & ST_NODEV) != 0)
		flags |= MS_NODEV;
	if ((fs.f_flag & ST_NOEXEC) != 0)
		flags |= MS_NOEXEC;
	return remount(target, flags);
}


static long
pivot_root_(const char* newRoot, const char* putOld)
{
	return call(syscall(SYS_pivot_root, newRoot, putOld));
}


//! Whether /proc/self/mountinfo has a mount at \a point (its type in *type)
static int
mountinfo_has(const char* point, char* type, size_t size)
{
	FILE* file = fopen("/proc/self/mountinfo", "re");
	if (file == NULL)
		return 0;
	char line[1024];
	int found = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		char mountPoint[512], fsType[64];
		char* dash = strstr(line, " - ");
		if (sscanf(line, "%*d %*d %*s %*s %511s", mountPoint) != 1
			|| dash == NULL || sscanf(dash + 3, "%63s", fsType) != 1) {
			continue;
		}
		if (strcmp(mountPoint, point) == 0) {
			found = 1;
			if (type != NULL)
				snprintf(type, size, "%s", fsType);
		}
	}
	fclose(file);
	return found;
}


//! The number of mountinfo lines whose mount point does not start with one
//! of \a prefixes (NULL-terminated; "/" alone is always allowed)
static int
mountinfo_outside(const char* const* prefixes)
{
	FILE* file = fopen("/proc/self/mountinfo", "re");
	if (file == NULL)
		return -1;
	char line[1024];
	int count = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		char mountPoint[512];
		if (sscanf(line, "%*d %*d %*s %*s %511s", mountPoint) != 1)
			continue;
		if (strcmp(mountPoint, "/") == 0)
			continue;
		bool allowed = false;
		for (int i = 0; prefixes[i] != NULL; i++) {
			size_t length = strlen(prefixes[i]);
			if (strncmp(mountPoint, prefixes[i], length) == 0
				&& (mountPoint[length] == '/' || mountPoint[length] == '\0')) {
				allowed = true;
			}
		}
		if (allowed)
			continue;
		printf("  (%s: mount point %s)\n", sPart, mountPoint);
		count++;
	}
	fclose(file);
	return count;
}


static int
dir_has(const char* path, const char* name)
{
	DIR* dir = opendir(path);
	if (dir == NULL)
		return -errno;
	int found = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, name) == 0)
			found = 1;
	}
	closedir(dir);
	return found;
}


static int
dir_count(const char* path)
{
	DIR* dir = opendir(path);
	if (dir == NULL)
		return -errno;
	int count = 0;
	struct dirent* entry;
	while ((entry = readdir(dir)) != NULL) {
		if (strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0)
			count++;
	}
	closedir(dir);
	return count;
}


static int
same_file(const char* a, const char* b)
{
	struct stat x, y;
	if (stat(a, &x) != 0 || stat(b, &y) != 0)
		return 0;
	return x.st_dev == y.st_dev && x.st_ino == y.st_ino;
}


static long
statfs_type(const char* path)
{
	struct statfs fs;
	if (statfs(path, &fs) != 0)
		return -errno;
	return (long)(unsigned long)fs.f_type;
}


static void
copy_file(const char* from, const char* to)
{
	int in = open(from, O_RDONLY | O_CLOEXEC);
	int out = open(to, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
	char buffer[65536];
	ssize_t bytes;
	while (in >= 0 && out >= 0 && (bytes = read(in, buffer, sizeof(buffer)))
			> 0) {
		if (write(out, buffer, bytes) != bytes)
			break;
	}
	if (in >= 0)
		close(in);
	if (out >= 0)
		close(out);
}


//! Runs \a program with \a arguments; its exit status (-1: not run)
static int
run(const char* program, char* const arguments[])
{
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		execv(program, arguments);
		_exit(127);
	}
	int status;
	if (pid < 0 || waitpid(pid, &status, 0) != pid)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


/*!	The work tree under /tmp: src/f "src", src/sub/g "g", ro/f "ro",
	ro/sub/, mnt/orig "mnt", mnt2/, base/, empty/, bn/secret "outside",
	bn/root/secret "inside", bn/root/proc/, hide/x "hidden", prog/ (a copy
	of this program as prog/prog)
*/
static int
make_tree(void)
{
	char base[256];
	snprintf(base, sizeof(base), "/tmp/rg-mountns2-%d", (int)getpid());
	if (mkdir(base, 0755) != 0 && errno != EEXIST)
		return -errno;
	char resolved[4096];
	if (realpath(base, resolved) == NULL)
		return -errno;
	if (strlen(resolved) >= sizeof(sBase))
		return -ENAMETOOLONG;
	strcpy(sBase, resolved);
	static const char* const kDirs[] = {
		"src", "src/sub", "ro", "ro/sub", "mnt", "mnt2", "mnt3", "base",
		"empty", "bn", "bn/root", "bn/root/proc", "hide", "prog", "pts1",
		"pts2", NULL
	};
	for (int i = 0; kDirs[i] != NULL; i++) {
		if (mkdir(P(kDirs[i]), 0755) != 0 && errno != EEXIST)
			return -errno;
	}
	if (write_file(P("src/f"), "src\n") != 0
		|| write_file(P("src/sub/g"), "g\n") != 0
		|| write_file(P("ro/f"), "ro\n") != 0
		|| write_file(P("mnt/orig"), "mnt\n") != 0
		|| write_file(P("bn/secret"), "outside\n") != 0
		|| write_file(P("bn/root/secret"), "inside\n") != 0
		|| write_file(P("hide/x"), "hidden\n") != 0
		|| write_file(P("prog/data"), "data\n") != 0) {
		return -EIO;
	}
	copy_file("/proc/self/exe", P("prog/prog"));
	copy_file("/proc/self/exe", P("bn/root/prog"));
	snprintf(sSelfCopy, sizeof(sSelfCopy), "%s", P("prog/prog"));
	return 0;
}


static void
remove_tree(void)
{
	char command[600];
	snprintf(command, sizeof(command), "rm -rf %s", sBase);
	if (system(command) != 0) {
		// best effort
	}
}


// #pragma mark - tmpfs


static int sToParent[2], sToChild[2];


static void
tmpfs_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(call(mount("tmpfs", P("mnt"), "tmpfs", MS_NOSUID | MS_NODEV,
		"size=1m,mode=0711")), 0, "mount tmpfs");
	struct stat st;
	cexpect(call(stat(P("mnt"), &st)) == 0 ? (long)(st.st_mode & 07777) : -1,
		0711, "mode=0711");
	cexpect(statfs_type(P("mnt")), TMPFS_MAGIC_, "TMPFS_MAGIC");
	struct statfs fs;
	cexpect(call(statfs(P("mnt"), &fs)) == 0
		? (long)(fs.f_blocks * fs.f_bsize) : -1, 1024 * 1024, "size=1m");
	cexpect(call(access(P("mnt/orig"), F_OK)), -ENOENT, "covered");
	cexpect(write_file(P("mnt/a"), "tmp\n"), 0, "write a file");
	cexpect(strcmp(read_file(P("mnt/a")), "tmp"), 0, "read it");
	char type[64] = "";
	cexpect(mountinfo_has(P("mnt"), type, sizeof(type)) && strcmp(type,
		"tmpfs") == 0, 1, "mountinfo tmpfs");

	// ENOSPC past the size
	int fd = open(P("mnt/big"), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
	static char chunk[65536];
	memset(chunk, 'x', sizeof(chunk));
	long written = 0;
	long result = 0;
	for (int i = 0; i < 32; i++) {
		result = call(write(fd, chunk, sizeof(chunk)));
		if (result < 0)
			break;
		written += result;
	}
	cexpect(result, -ENOSPC, "ENOSPC past size=1m");
	cexpect(written <= 1024 * 1024, 1, "no more than the size");
	close(fd);
	unlink(P("mnt/big"));

	// the options
	cexpect(call(mount("tmpfs", P("mnt2"), "tmpfs", 0, "size=abc")), -EINVAL,
		"size=abc");
	cexpect(call(mount("tmpfs", P("mnt2"), "tmpfs", 0, "frobnicate=1")),
		-EINVAL, "unknown option");
	cexpect(call(mount("tmpfs", P("mnt2"), "tmpfs", 0, "mode=0750,size=50%")),
		0, "mode and size in percent");
	cexpect(call(umount2(P("mnt2"), 0)), 0, "umount it");

	// the parent looks from outside
	char byte = 1;
	cexpect(write(sToParent[1], &byte, 1), 1, "tell the parent");
	cexpect(read(sToChild[0], &byte, 1), 1, "wait for the parent");

	// a descriptor kept past the detach still works
	fd = open(P("mnt/a"), O_RDWR | O_CLOEXEC);
	cexpect(call(umount2(P("mnt"), MNT_DETACH)), 0, "umount2 detach");
	cexpect(strcmp(read_file(P("mnt/orig")), "mnt"), 0, "uncovered");
	cexpect(call(access(P("mnt/a"), F_OK)), -ENOENT, "gone");
	char text[8] = "";
	cexpect(pread(fd, text, 3, 0) == 3 && memcmp(text, "tmp", 3) == 0, 1,
		"descriptor reads");
	cexpect(call(pwrite(fd, "TMP", 3, 0)), 3, "descriptor writes");
	close(fd);

	// the memory comes back: 24 x 48 MiB in a 1 GiB machine
	static char block[1024 * 1024];
	memset(block, 'y', sizeof(block));
	int failed = 0;
	for (int round = 0; round < 24 && failed == 0; round++) {
		if (mount("tmpfs", P("mnt"), "tmpfs", 0, "size=64m") != 0) {
			printf("  (tmpfs: mount round %d: errno %d)\n", round, errno);
			failed = 1;
			break;
		}
		fd = open(P("mnt/fill"), O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		for (int i = 0; i < 48 && fd >= 0; i++) {
			if (write(fd, block, sizeof(block)) != (ssize_t)sizeof(block)) {
				printf("  (tmpfs: round %d, MiB %d: errno %d)\n", round, i,
					errno);
				failed = 1;
				break;
			}
		}
		if (fd >= 0)
			close(fd);
		else
			failed = 1;
		if (umount2(P("mnt"), round % 2 == 0 ? 0 : MNT_DETACH) != 0) {
			printf("  (tmpfs: umount round %d: errno %d)\n", round, errno);
			failed = 1;
		}
	}
	cexpect(failed, 0, "24 mounts of 48 MiB");
}


static void
tmpfs_part(void)
{
	if (pipe(sToParent) != 0 || pipe(sToChild) != 0) {
		printf("FAIL tmpfs: pipe\n");
		sPartFailures++;
		return;
	}
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		tmpfs_inside();
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	char byte;
	if (read(sToParent[0], &byte, 1) == 1) {
		if (call(access(P("mnt/a"), F_OK)) != -ENOENT) {
			printf("FAIL tmpfs: the file is seen outside\n");
			sPartFailures++;
		}
		if (strcmp(read_file(P("mnt/orig")), "mnt") != 0) {
			printf("FAIL tmpfs: outside, the directory is covered\n");
			sPartFailures++;
		}
		char type[64] = "";
		if (mountinfo_has(P("mnt"), type, sizeof(type))) {
			printf("FAIL tmpfs: outside, mountinfo has it\n");
			sPartFailures++;
		}
		if (write(sToChild[1], &byte, 1) != 1)
			sPartFailures++;
	}
	int status;
	waitpid(pid, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
		sPartFailures++;
}


// #pragma mark - proc


static void
proc_inside(void)
{
	cexpect(enter_proc_namespace(), 0, "enter");
	cexpect(call(mount("proc", P("mnt"), "proc", MS_NOSUID | MS_NODEV
		| MS_NOEXEC, NULL)), 0, "mount proc");
	cexpect(statfs_type(P("mnt")), PROC_SUPER_MAGIC_, "PROC_SUPER_MAGIC");
	char link[64] = "";
	ssize_t length = readlink(P("mnt/self"), link, sizeof(link) - 1);
	link[length > 0 ? length : 0] = '\0';
	char own[32];
	snprintf(own, sizeof(own), "%d", (int)getpid());
	cexpect(strcmp(link, own), 0, "self is the team");
	cexpect(dir_has(P("mnt"), own), 1, "the team's directory listed");
	cexpect(dir_has(P("mnt"), "self"), 1, "self listed");
	cexpect(strncmp(read_file(P("mnt/self/status")), "Name:", 5), 0,
		"self/status");
	cexpect(call(access(P("mnt/cpuinfo"), R_OK)), 0, "cpuinfo");
	cexpect(call(access(P("mnt/self/mountinfo"), R_OK)), 0, "mountinfo");
	char type[64] = "";
	cexpect(mountinfo_has(P("mnt"), type, sizeof(type)) && strcmp(type,
		"proc") == 0, 1, "mountinfo proc");
	cexpect(same_file(P("mnt/self/root"), "/"), 1, "self/root");
	cexpect(call(umount2(P("mnt"), 0)), 0, "umount");
	cexpect(strcmp(read_file(P("mnt/orig")), "mnt"), 0, "uncovered");
	// a bind of /proc: bubblewrap's --proc without a PID namespace
	cexpect(bind_mount("/proc", P("mnt2"), MS_REC), 0, "bind /proc");
	cexpect(strncmp(read_file(P("mnt2/self/status")), "Name:", 5), 0,
		"bound self/status");
	cexpect(statfs_type(P("mnt2")), PROC_SUPER_MAGIC_, "bound magic");
	if (!sHost) {
		// Renguin-only: proc's options (hidepid=, subset=) are refused
		cexpect(call(mount("proc", P("mnt3"), "proc", 0, "hidepid=2")),
			-EINVAL, "hidepid (Renguin)");
	}
}


// #pragma mark - devpts


static long
pty_number(int fd)
{
	unsigned int number = 0;
	if (ioctl(fd, TIOCGPTN, &number) != 0)
		return -errno;
	return number;
}


static void
devpts_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	const char* options = "newinstance,ptmxmode=0666,mode=620";
	cexpect(call(mount("devpts", P("pts1"), "devpts", MS_NOSUID | MS_NOEXEC,
		options)), 0, "mount devpts 1");
	cexpect(call(mount("devpts", P("pts2"), "devpts", MS_NOSUID | MS_NOEXEC,
		options)), 0, "mount devpts 2");
	cexpect(statfs_type(P("pts1")), DEVPTS_SUPER_MAGIC_, "DEVPTS_SUPER_MAGIC");
	char type[64] = "";
	cexpect(mountinfo_has(P("pts1"), type, sizeof(type)) && strcmp(type,
		"devpts") == 0, 1, "mountinfo devpts");

	int master1 = open(P("pts1/ptmx"), O_RDWR | O_NOCTTY | O_CLOEXEC);
	int master2 = open(P("pts2/ptmx"), O_RDWR | O_NOCTTY | O_CLOEXEC);
	cexpect(master1 >= 0 && master2 >= 0, 1, "open both ptmx");
	cexpect(pty_number(master1), 0, "instance 1: pty 0");
	cexpect(pty_number(master2), 0, "instance 2: pty 0");
	int unlock = 0;
	ioctl(master1, TIOCSPTLCK, &unlock);
	ioctl(master2, TIOCSPTLCK, &unlock);
	int another = open(P("pts1/ptmx"), O_RDWR | O_NOCTTY | O_CLOEXEC);
	cexpect(pty_number(another), 1, "instance 1: pty 1");
	cexpect(call(access(P("pts2/1"), F_OK)), -ENOENT, "instance 2 has no 1");
	cexpect(dir_has(P("pts1"), "ptmx"), 1, "ptmx listed");
	cexpect(dir_has(P("pts1"), "0"), 1, "pty 0 listed");
	cexpect(dir_has(P("pts1"), "1"), 1, "pty 1 listed");
	cexpect(dir_has(P("pts2"), "1"), 0, "instance 2 lists no 1");

	int slave = open(P("pts1/0"), O_RDWR | O_NOCTTY | O_CLOEXEC);
	cexpect(slave >= 0, 1, "open slave 0");
	struct stat st;
	cexpect(slave >= 0 && fstat(slave, &st) == 0 && S_ISCHR(st.st_mode), 1,
		"a character device");
	if (slave >= 0) {
		struct termios raw;
		if (tcgetattr(slave, &raw) == 0) {
			cfmakeraw(&raw);
			tcsetattr(slave, TCSANOW, &raw);
		}
		cexpect(call(write(slave, "hi", 2)), 2, "write to the slave");
		char text[4] = "";
		cexpect(call(read(master1, text, 2)) == 2 && memcmp(text, "hi", 2) == 0,
			1, "the master reads it");
		close(slave);
	}
	// the entry goes with the pty
	close(another);
	cexpect(call(access(P("pts1/1"), F_OK)), -ENOENT, "pty 1 gone");
	close(master1);
	close(master2);
	cexpect(call(access(P("pts1/0"), F_OK)), -ENOENT, "pty 0 gone");
	cexpect(call(umount2(P("pts1"), 0)), 0, "umount 1");
	cexpect(call(umount2(P("pts2"), 0)), 0, "umount 2");
}


// #pragma mark - mqueue


static void
mqueue_inside(void)
{
	cexpect(enter_proc_namespace(), 0, "enter");
	cexpect(call(mount("mqueue", P("mnt"), "mqueue", MS_NOSUID | MS_NODEV
		| MS_NOEXEC, NULL)), 0, "mount mqueue");
	struct stat st;
	cexpect(call(stat(P("mnt"), &st)) == 0 && S_ISDIR(st.st_mode), 1,
		"a directory");
	cexpect(dir_count(P("mnt")), 0, "empty");
	cexpect(statfs_type(P("mnt")), MQUEUE_MAGIC_, "MQUEUE_MAGIC");
	char type[64] = "";
	cexpect(mountinfo_has(P("mnt"), type, sizeof(type)) && strcmp(type,
		"mqueue") == 0, 1, "mountinfo mqueue");
	cexpect(call(mkdir(P("mnt/d"), 0755)), -EPERM, "mkdir EPERM");
	if (!sHost) {
		// Renguin-only: no POSIX message queues yet (mq_open() ENOSYS), so
		// none can be made through the file system either
		cexpect(call(open(P("mnt/q"), O_RDWR | O_CREAT | O_CLOEXEC, 0600))
			< 0, 1, "no queue made (Renguin)");
	}
	cexpect(call(umount2(P("mnt"), 0)), 0, "umount");
}


// #pragma mark - pivot


/*!	A tmpfs at base/ with newroot/ and oldroot/ in it, pivot_root() into
	it with the old root at /oldroot. The caller's working directory is
	where it was.
*/
static int
pivot_into_tmpfs(void)
{
	if (mount("tmpfs", P("base"), "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755")
			!= 0) {
		return -errno;
	}
	mkdir(P("base/oldroot"), 0755);
	mkdir(P("base/proc"), 0755);
	mkdir(P("base/bin"), 0755);
	return pivot_root_(P("base"), P("base/oldroot"));
}


static void
pivot_inside(void)
{
	// first namespace: a socket in the work directory
	int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	if (strlen(sBase) + 6 > sizeof(address.sun_path)) {
		cexpect(0, 1, "socket path length");
		return;
	}
	memcpy(address.sun_path, sBase, strlen(sBase));
	memcpy(address.sun_path + strlen(sBase), "/sock", 6);
	unlink(address.sun_path);
	cexpect(call(bind(server, (struct sockaddr*)&address, sizeof(address))),
		0, "socket bind outside");
	listen(server, 4);

	cexpect(enter_namespace(), 0, "enter");
	// the errors, on mounts of the test's own (the root's mount is EBUSY)
	cexpect(call(mount("tmpfs", P("mnt3"), "tmpfs", 0, NULL)), 0, "tmpfs");
	mkdir(P("mnt3/a"), 0755);
	mkdir(P("mnt3/a/b"), 0755);
	cexpect(pivot_root_(P("mnt3/a"), P("mnt3/a/b")), -EINVAL,
		"new root not a mount's root");
	cexpect(bind_mount(P("src"), P("mnt2"), 0), 0, "bind src");
	cexpect(pivot_root_(P("mnt2"), P("mnt3/a")), -EINVAL,
		"put_old not under the new root");
	cexpect(pivot_root_(P("mnt2"), "/"), -EBUSY, "put_old on the root's mount");
	cexpect(pivot_root_(P("nonexistent"), P("empty")), -ENOENT, "ENOENT");
	cexpect(pivot_root_(P("src/f"), P("src/f")), -ENOTDIR, "ENOTDIR");
	cexpect(call(umount2(P("mnt2"), 0)), 0, "umount src");
	cexpect(call(umount2(P("mnt3"), MNT_DETACH)), 0, "umount tmpfs");

	// the working directory at the old root moves to the new root
	cexpect(call(chdir("/")), 0, "chdir /");
	cexpect(pivot_into_tmpfs(), 0, "pivot_root");
	cexpect(call(access("oldroot", F_OK)), 0, "cwd is the new root");
	char cwd[512] = "";
	cexpect(getcwd(cwd, sizeof(cwd)) != NULL && strcmp(cwd, "/") == 0, 1,
		"getcwd /");
	char old[600];
	snprintf(old, sizeof(old), "/oldroot%s/src/f", sBase);
	cexpect(strcmp(read_file(old), "src"), 0, "the old root under put_old");
	// bubblewrap binds /proc before it lets the old root go
	cexpect(bind_mount("/oldroot/proc", "/proc", MS_REC), 0, "bind /proc");
	cexpect(call(umount2("/oldroot", MNT_DETACH)), 0, "detach the old root");

	// no route reaches the old root
	cexpect(call(access(old, F_OK)), -ENOENT, "/oldroot/...");
	cexpect(call(access(P("src/f"), F_OK)), -ENOENT, "absolute");
	cexpect(dir_count("/oldroot"), 0, "/oldroot is empty");
	cexpect(same_file("/..", "/"), 1, "/.. is /");
	cexpect(same_file("/oldroot/../..", "/"), 1, "../.. is /");
	int rootFD = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	struct stat a, b;
	cexpect(rootFD >= 0 && fstatat(rootFD, "../..", &a, 0) == 0
		&& stat("/", &b) == 0 && a.st_ino == b.st_ino && a.st_dev == b.st_dev,
		1, "*at() .. from /");
	if (rootFD >= 0)
		close(rootFD);
	char link[64] = "";
	ssize_t length = readlink("/proc/self/root", link, sizeof(link) - 1);
	link[length > 0 ? length : 0] = '\0';
	cexpect(strcmp(link, "/"), 0, "/proc/self/root is /");
	cexpect(same_file("/proc/self/root/..", "/"), 1, "/proc/self/root/..");
	char viaProc[600];
	snprintf(viaProc, sizeof(viaProc), "/proc/self/root%s/src/f", sBase);
	cexpect(call(access(viaProc, F_OK)), -ENOENT, "/proc/self/root/...");
	char* arguments[] = { (char*)"prog", (char*)"--exit42", NULL };
	cexpect(run(sSelfCopy, arguments), 127, "exec of the old root's program");
	int client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(client, (struct sockaddr*)&address,
		sizeof(address))), -ENOENT, "AF_UNIX connect");
	close(client);
	static const char* const kAllowed[] = { "/proc", NULL };
	cexpect(mountinfo_outside(kAllowed), 0, "mountinfo: / and /proc");
}


static void
pivot_cwd_inside(void)
{
	// a working directory outside the new root stays where it was
	cexpect(enter_namespace(), 0, "enter");
	cexpect(call(chdir(P("src"))), 0, "chdir src");
	cexpect(pivot_into_tmpfs(), 0, "pivot_root");
	char cwd[600] = "", want[600];
	snprintf(want, sizeof(want), "/oldroot%s/src", sBase);
	cexpect(getcwd(cwd, sizeof(cwd)) != NULL && strcmp(cwd, want) == 0, 1,
		"getcwd under /oldroot");
	cexpect(call(umount2("/oldroot", MNT_DETACH)), 0, "detach the old root");
	// detached: unreachable, but usable
	// the kernel says "(unreachable)/..."; glibc's getcwd() then fails
	// (ENOENT on Linux; on Renguin its fallback walks "..", which stays,
	// and fails otherwise)
	errno = 0;
	long unreachable = getcwd(cwd, sizeof(cwd)) == NULL ? -errno : 0;
	if (sHost)
		cexpect(unreachable, -ENOENT, "getcwd unreachable");
	else
		cexpect(unreachable < 0, 1, "getcwd unreachable");
	char raw[600] = "";
	long rawLength = syscall(SYS_getcwd, raw, sizeof(raw));
	cexpect(rawLength > 0 && strncmp(raw, "(unreachable)", 13) == 0, 1,
		"the raw getcwd() says (unreachable)");
	cexpect(strcmp(read_file("f"), "src"), 0, "relative open");
	cexpect(strcmp(read_file("sub/g"), "g"), 0, "relative, below");
	if (!sHost) {
		// Renguin-only: ".." from under no mount stays (section 4.3)
		cexpect(same_file("..", "."), 1, ".. stays (Renguin)");
	}
	cexpect(call(chdir("/")), 0, "chdir /");
	cexpect(call(access("f", F_OK)), -ENOENT, "back in the new root");
}


// #pragma mark - pivotlocked


static void
pivotlocked_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("ro"), P("mnt"), 0), 0, "bind ro");
	cexpect(remount_keep(P("mnt"), MS_RDONLY), 0, "remount ro");
	// a second user namespace: everything copied is locked
	cexpect(call(unshare(CLONE_NEWUSER | CLONE_NEWNS)), 0, "unshare again");
	cexpect(write_proc("/proc/self/uid_map", "0 0 1"), 0, "uid_map 2");
	cexpect(write_proc("/proc/self/gid_map", "0 0 1"), 0, "gid_map 2");
	cexpect(call(umount2("/", MNT_DETACH)), -EINVAL, "the root is locked");
	cexpect(pivot_into_tmpfs(), 0, "pivot_root");
	char locked[600], bound[600];
	snprintf(locked, sizeof(locked), "/oldroot%s/mnt", sBase);
	cexpect(remount(locked, MS_NOSUID | MS_NODEV), -EPERM,
		"remount locked rw");
	cexpect(call(umount2(locked, MNT_DETACH)), -EINVAL, "umount locked");
	cexpect(call(umount2("/oldroot/proc", MNT_DETACH)), -EINVAL,
		"umount locked /proc");
	mkdir("/x", 0755);
	cexpect(bind_mount(locked, "/x", MS_REC), 0, "bind of the locked mount");
	cexpect(remount("/x", MS_NOSUID | MS_NODEV), -EPERM, "its ro is locked");
	// the old root itself was unlocked by pivot_root(), the new root locked
	cexpect(call(umount2("/oldroot", MNT_DETACH)), 0, "the old root goes");
	cexpect(call(umount2("/", MNT_DETACH)), -EINVAL, "the new root stays");
	cexpect(call(open("/x/f", O_WRONLY | O_CLOEXEC)), -EROFS, "/x still ro");
	cexpect(strcmp(read_file("/x/f"), "ro"), 0, "/x reads");
	snprintf(bound, sizeof(bound), "/oldroot%s", sBase);
	cexpect(call(access(bound, F_OK)), -ENOENT, "nothing of the old root");
}


// #pragma mark - chroot


static void
chroot_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	// hide/ is covered in this namespace
	cexpect(bind_mount(P("src"), P("hide"), 0), 0, "bind over hide");
	// a descriptor of this namespace from before chroot() (one from before
	// unshare() walks the old namespace's tree on Linux; Renguin's walks
	// stay in the current table: predesc)
	int before = open(P("bn"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(bind_mount("/proc", P("bn/root/proc"), MS_REC), 0,
		"bind /proc in");
	// no_new_privs does not stop it
	cexpect(call(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)), 0, "no_new_privs");
	cexpect(call(chroot(P("bn/root"))), 0, "chroot");
	cexpect(strcmp(read_file("/secret"), "inside"), 0, "/secret");
	cexpect(strcmp(read_file("/../../secret"), "inside"), 0, ".. stays");
	cexpect(call(chdir("/")), 0, "chdir /");
	cexpect(strcmp(read_file("../secret"), "inside"), 0, "relative ..");
	char link[64] = "";
	ssize_t length = readlink("/proc/self/root", link, sizeof(link) - 1);
	link[length > 0 ? length : 0] = '\0';
	cexpect(strcmp(link, "/"), 0, "/proc/self/root is /");
	cexpect(strcmp(read_file("/proc/self/root/secret"), "inside"), 0,
		"/proc/self/root/secret");
	cexpect(strcmp(read_file("/proc/self/root/../secret"), "inside"), 0,
		"/proc/self/root/..");
	char* arguments[] = { (char*)"prog", (char*)"--exit42", NULL };
	cexpect(run("/prog", arguments), 42, "exec inside");
	cexpect(call(unshare(CLONE_NEWUSER)), -EPERM, "NEWUSER chrooted");
	// a descriptor from before leads out of the root (as on Linux), never
	// out of the namespace's table
	cexpect(call(fchdir(before)), 0, "fchdir out");
	cexpect(strcmp(read_file("secret"), "outside"), 0, "outside the root");
	cexpect(strcmp(read_file("../hide/f"), "src"), 0, "the table's bind");
	cexpect(call(access("../hide/x", F_OK)), -ENOENT, "what it hides");
	close(before);
}


static void
chroot_unprivileged(void)
{
	cexpect(enter_namespace(), 0, "enter");
	// without CAP_SYS_CHROOT in the user namespace: EPERM
	struct {
		uint32_t version;
		int pid;
	} header = { 0x20080522, 0 };
	uint32_t data[6] = { 0 };
	cexpect(call(syscall(SYS_capset, &header, data)), 0, "drop capabilities");
	cexpect(call(chroot(P("bn/root"))), -EPERM, "chroot EPERM");
}


// #pragma mark - revealing


static void
revealing_mount(void)
{
	// a new user, mount (and PID) namespace below the masked one
	cexpect(enter_proc_namespace(), 0, "enter inner");
	long result = call(mount("proc", P("mnt"), "proc", MS_NOSUID | MS_NODEV
		| MS_NOEXEC, NULL));
	if (!sHost)
		cexpect(result, -EPERM, "proc mount too revealing");
	else if (result == 0) {
		// The development host (WSL2, Linux 6.18) allows this mount even
		// though umount2() shows the mask locked; why was not found (its
		// mnt_already_visible() reads as 6.1's). Renguin's expectation is
		// Linux 6.1's fs/namespace.c; the control and the bind checks hold
		// on the host.
		printf("  (revealing: the host allowed the masked mount)\n");
	} else
		cexpect(result, -EPERM, "proc mount too revealing");
	// a recursive bind is not a new proc mount, and keeps the mask
	cexpect(bind_mount("/proc", P("mnt2"), 0), -EINVAL,
		"bind without MS_REC");
	cexpect(bind_mount("/proc", P("mnt2"), MS_REC), 0, "rbind /proc");
	cexpect(dir_count(P("mnt2/sys")), 0, "the mask is kept");
}


static void
revealing_control(void)
{
	cexpect(enter_proc_namespace(), 0, "enter inner");
	cexpect(call(mount("proc", P("mnt"), "proc", MS_NOSUID | MS_NODEV
		| MS_NOEXEC, NULL)), 0, "proc mount allowed");
}


static void
revealing_inside(void)
{
	cexpect(enter_proc_namespace(), 0, "enter");
	// the control: /proc fully visible
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		revealing_control();
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status;
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0, "control");

	// mask /proc/sys, as container runtimes do
	cexpect(call(mount("tmpfs", "/proc/sys", "tmpfs", MS_RDONLY, NULL)), 0,
		"tmpfs over /proc/sys");
	cexpect(dir_count("/proc/sys"), 0, "masked");
	pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		revealing_mount();
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0, "masked case");
}


// #pragma mark - bwrap


/*!	"--bwrap-probe": run as the sandbox's program. Its world is what the
	bwrap part built.
*/
static int
bwrap_probe(void)
{
	sPart = "bwrap";
	sChildFailures = 0;
	cexpect(call(access("/usr/bin", F_OK)), 0, "/usr/bin");
	cexpect(call(mkdir("/usr/rg-mountns2", 0755)), -EROFS, "/usr read-only");
	cexpect(call(open("/bin/data", O_WRONLY | O_CLOEXEC)), -EROFS,
		"/bin read-only");
	cexpect(strncmp(read_file("/proc/self/status"), "Name:", 5), 0, "/proc");
	int null = open("/dev/null", O_RDWR | O_CLOEXEC);
	cexpect(null >= 0 && write(null, "x", 1) == 1, 1, "/dev/null");
	if (null >= 0)
		close(null);
	int zero = open("/dev/zero", O_RDONLY | O_CLOEXEC);
	char byte = 1;
	cexpect(zero >= 0 && read(zero, &byte, 1) == 1 && byte == 0, 1,
		"/dev/zero");
	if (zero >= 0)
		close(zero);
	int urandom = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	cexpect(urandom >= 0, 1, "/dev/urandom");
	if (urandom >= 0)
		close(urandom);
	int master = open("/dev/ptmx", O_RDWR | O_NOCTTY | O_CLOEXEC);
	cexpect(master >= 0 && pty_number(master) == 0, 1, "/dev/ptmx: pty 0");
	cexpect(call(access("/dev/pts/0", F_OK)), 0, "/dev/pts/0");
	if (master >= 0)
		close(master);
	cexpect(dir_count("/dev"), 13, "/dev has what was put there");
	cexpect(call(access("/oldroot", F_OK)), -ENOENT, "no /oldroot");
	cexpect(call(access("/newroot", F_OK)), -ENOENT, "no /newroot");
	cexpect(call(access(sBase, F_OK)), -ENOENT, "nothing of the host tree");
	cexpect(call(access("/boot", F_OK)), -ENOENT, "no /boot");
	cexpect(call(access("/dev/disk", F_OK)), -ENOENT, "no /dev/disk");
	cexpect(same_file("/..", "/"), 1, "/.. is /");
	static const char* const kAllowed[] = { "/usr", "/bin", "/proc", "/dev",
		"/tmp", NULL };
	cexpect(mountinfo_outside(kAllowed), 0, "mountinfo: the sandbox's only");
	cexpect(call(access("/tmp", F_OK)), 0, "/tmp");
	cexpect(write_file("/tmp/w", "w\n"), 0, "/tmp writable");
	char cwd[64] = "";
	cexpect(getcwd(cwd, sizeof(cwd)) != NULL && strcmp(cwd, "/") == 0, 1,
		"cwd /");
	return sChildFailures > 0 ? 1 : 0;
}


static void
bwrap_inside(void)
{
	// what bubblewrap does, in its order (bubblewrap 0.11 bubblewrap.c:
	// main() and setup_newroot()), without the PID namespace
	cexpect(enter_namespace(), 0, "unshare user and mount");
	cexpect(call(mount(NULL, "/", NULL, MS_SILENT | MS_SLAVE | MS_REC, NULL)),
		0, "MS_SLAVE /");
	cexpect(call(mount("tmpfs", P("base"), "tmpfs", MS_NODEV | MS_NOSUID,
		NULL)), 0, "tmpfs base");
	cexpect(call(chdir(P("base"))), 0, "chdir base");
	cexpect(call(mkdir("newroot", 0755)), 0, "mkdir newroot");
	cexpect(call(mkdir("oldroot", 0755)), 0, "mkdir oldroot");
	cexpect(pivot_root_(P("base"), "oldroot"), 0, "pivot_root(base, oldroot)");
	cexpect(call(chdir("/")), 0, "chdir /");
	cexpect(bind_mount("newroot", "newroot", MS_MGC_VAL | MS_REC), 0,
		"newroot a mount point");

	// --ro-bind /usr /usr
	cexpect(call(mkdir("/newroot/usr", 0755)), 0, "mkdir usr");
	cexpect(bind_mount("/oldroot/usr", "/newroot/usr", MS_REC), 0, "bind usr");
	cexpect(remount_keep("/newroot/usr", MS_RDONLY), 0, "usr ro");
	// --ro-bind <prog> /bin
	char prog[600];
	snprintf(prog, sizeof(prog), "/oldroot%s/prog", sBase);
	cexpect(call(mkdir("/newroot/bin", 0755)), 0, "mkdir bin");
	cexpect(bind_mount(prog, "/newroot/bin", MS_REC), 0, "bind prog");
	cexpect(remount_keep("/newroot/bin", MS_RDONLY), 0, "bin ro");
	// --proc /proc (no PID namespace: a bind of the old /proc)
	cexpect(call(mkdir("/newroot/proc", 0755)), 0, "mkdir proc");
	cexpect(bind_mount("oldroot/proc", "/newroot/proc", MS_REC), 0,
		"bind proc");
	static const char* const kCovered[] = { "sys", "sysrq-trigger", "irq",
		"bus", NULL };
	for (int i = 0; kCovered[i] != NULL; i++) {
		char subdir[64];
		snprintf(subdir, sizeof(subdir), "/newroot/proc/%s", kCovered[i]);
		if (access(subdir, W_OK) < 0) {
			if (errno == EACCES || errno == ENOENT || errno == EROFS)
				continue;
			cexpect(-errno, 0, "access proc subdir");
			continue;
		}
		cexpect(bind_mount(subdir, subdir, MS_REC), 0, "cover proc subdir");
		cexpect(remount_keep(subdir, MS_RDONLY), 0, "proc subdir ro");
	}
	// --dev /dev
	cexpect(call(mkdir("/newroot/dev", 0755)), 0, "mkdir dev");
	cexpect(call(mount("tmpfs", "/newroot/dev", "tmpfs", MS_NOSUID | MS_NODEV,
		"mode=0755")), 0, "tmpfs dev");
	static const char* const kDevices[] = { "null", "zero", "full", "random",
		"urandom", "tty", NULL };
	for (int i = 0; kDevices[i] != NULL; i++) {
		char node[64], source[64];
		snprintf(node, sizeof(node), "/newroot/dev/%s", kDevices[i]);
		snprintf(source, sizeof(source), "/oldroot/dev/%s", kDevices[i]);
		cexpect(write_file(node, ""), 0, "create device file");
		chmod(node, 0444);
		cexpect(bind_mount(source, node, MS_REC), 0, "bind device");
	}
	static const char* const kLinks[][2] = { { "/proc/self/fd", "fd" },
		{ "/proc/self/fd/0", "stdin" }, { "/proc/self/fd/1", "stdout" },
		{ "/proc/self/fd/2", "stderr" }, { "pts/ptmx", "ptmx" }, { NULL, NULL }
	};
	for (int i = 0; kLinks[i][0] != NULL; i++) {
		char name[64];
		snprintf(name, sizeof(name), "/newroot/dev/%s", kLinks[i][1]);
		cexpect(call(symlink(kLinks[i][0], name)), 0, "device link");
	}
	cexpect(call(mkdir("/newroot/dev/shm", 0755)), 0, "mkdir shm");
	cexpect(call(mkdir("/newroot/dev/pts", 0755)), 0, "mkdir pts");
	cexpect(call(mount("devpts", "/newroot/dev/pts", "devpts",
		MS_NOSUID | MS_NOEXEC, "newinstance,ptmxmode=0666,mode=620")), 0,
		"devpts");
	// --tmpfs /tmp
	cexpect(call(mkdir("/newroot/tmp", 0755)), 0, "mkdir tmp");
	cexpect(call(mount("tmpfs", "/newroot/tmp", "tmpfs", MS_NOSUID | MS_NODEV,
		"mode=0755")), 0, "tmpfs tmp");

	// the old root goes
	cexpect(call(mount("oldroot", "oldroot", NULL, MS_SILENT | MS_REC
		| MS_PRIVATE, NULL)), 0, "oldroot private");
	cexpect(call(umount2("oldroot", MNT_DETACH)), 0, "detach oldroot");
	// the second pivot
	int oldRoot = open("/", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
	cexpect(oldRoot >= 0, 1, "open /");
	cexpect(call(chdir("/newroot")), 0, "chdir newroot");
	cexpect(pivot_root_(".", "."), 0, "pivot_root(., .)");
	cexpect(call(fchdir(oldRoot)), 0, "fchdir old root");
	cexpect(call(umount2(".", MNT_DETACH)), 0, "umount2(., MNT_DETACH)");
	cexpect(call(chdir("/")), 0, "chdir /");
	close(oldRoot);

	char* arguments[] = { (char*)"prog", (char*)"--bwrap-probe", sBase, NULL };
	cexpect(run("/bin/prog", arguments), 0, "the program inside");
}


// #pragma mark - bwrapreal


/*!	bubblewrap 0.12's readlink of /proc/self/fd/<n> (\a fd): the path as the
	kernel names it, into \a out
*/
static int
bwrap_fd_path(int fd, char* out, size_t size)
{
	char link[64];
	snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
	ssize_t length = readlink(link, out, size - 1);
	if (length < 0)
		return -errno;
	out[length] = '\0';
	return 0;
}


/*!	Whether /proc/self/mountinfo has a mount at \a point; the paths of the
	mounts below it (bubblewrap's parse_mountinfo()) go to \a below (at most
	\a maxBelow), their count to *_belowCount
*/
static int
bwrap_mountinfo(const char* point, char below[][512], int maxBelow,
	int* _belowCount)
{
	*_belowCount = 0;
	FILE* file = fopen("/proc/self/mountinfo", "re");
	if (file == NULL)
		return -errno;
	char line[1024];
	int found = 0;
	size_t length = strlen(point);
	while (fgets(line, sizeof(line), file) != NULL) {
		char mountPoint[512];
		if (sscanf(line, "%*d %*d %*s %*s %511s", mountPoint) != 1)
			continue;
		if (strcmp(mountPoint, point) == 0)
			found = 1;
		else if (strncmp(mountPoint, point, length) == 0
			&& (mountPoint[length] == '/' || strcmp(point, "/") == 0)
			&& *_belowCount < maxBelow) {
			snprintf(below[(*_belowCount)++], 512, "%s", mountPoint);
		}
	}
	fclose(file);
	return found;
}


/*!	One bind as bubblewrap 0.12's bind_mount() makes it: the destination's
	path read from its descriptor first, the bind through the two
	descriptors' /proc/self/fd links, the destination found in mountinfo
	by that path, a read-only remount of it and of every mount below it (an
	error but EACCES fails, as bubblewrap's)
*/
static void
bwrap_bind(const char* source, const char* destination, const char* want)
{
	char what[600];
	int destinationFd = open(destination, O_PATH | O_CLOEXEC);
	int sourceFd = open(source, O_PATH | O_CLOEXEC);
	snprintf(what, sizeof(what), "open(O_PATH) of %s and %s", source,
		destination);
	cexpect(sourceFd >= 0 && destinationFd >= 0, 1, what);
	if (sourceFd < 0 || destinationFd < 0)
		return;
	char resolved[1024];
	resolved[0] = '\0';
	snprintf(what, sizeof(what), "readlink of the fd of %s", destination);
	cexpect(bwrap_fd_path(destinationFd, resolved, sizeof(resolved)), 0,
		what);
	if (strcmp(resolved, want) != 0) {
		char text[1200];
		snprintf(text, sizeof(text), "libc-mountns2 FAIL %s: %s resolved to "
			"\"%s\", want \"%s\"\n", sPart, destination, resolved, want);
		log_failure(text);
		printf("%s", text + strlen("libc-mountns2 "));
		fflush(stdout);
		sChildFailures++;
	}
	char sourceLink[64], destinationLink[64];
	snprintf(sourceLink, sizeof(sourceLink), "/proc/self/fd/%d", sourceFd);
	snprintf(destinationLink, sizeof(destinationLink), "/proc/self/fd/%d",
		destinationFd);
	snprintf(what, sizeof(what), "bind %s on %s by their descriptors",
		source, destination);
	cexpect(bind_mount(sourceLink, destinationLink, MS_REC), 0, what);
	close(sourceFd);
	close(destinationFd);

	static char below[256][512];
	int belowCount = 0;
	snprintf(what, sizeof(what), "%.500s in mountinfo", resolved);
	cexpect(bwrap_mountinfo(resolved, below, 256, &belowCount), 1, what);
	snprintf(what, sizeof(what), "%.500s read-only", resolved);
	cexpect(remount_keep(resolved, MS_RDONLY | MS_NOSUID), 0, what);
	for (int i = 0; i < belowCount; i++) {
		long result = remount_keep(below[i], MS_RDONLY | MS_NOSUID);
		if (result != 0 && result != -EACCES) {
			snprintf(what, sizeof(what), "%.500s (below) read-only", below[i]);
			cexpect(result, 0, what);
		}
	}
}


static const char* sBwrapBase;	// bwrapreal: the base directory


static void
bwrapreal_inside(void)
{
	// bubblewrap 0.12's main() and setup_newroot(), in its order, without
	// the PID and network namespaces (those have their own tests)
	cexpect(enter_namespace(), 0, "unshare user and mount");
	cexpect(call(mount(NULL, "/", NULL, MS_SILENT | MS_SLAVE | MS_REC, NULL)),
		0, "MS_SLAVE /");
	cexpect(call(mount("tmpfs", sBwrapBase, "tmpfs", MS_NODEV | MS_NOSUID,
		NULL)), 0, "tmpfs base");
	cexpect(call(chdir(sBwrapBase)), 0, "chdir base");
	cexpect(call(mkdir("newroot", 0755)), 0, "mkdir newroot");
	cexpect(bind_mount("newroot", "newroot", MS_MGC_VAL | MS_REC), 0,
		"newroot a mount point");
	cexpect(call(mkdir("oldroot", 0755)), 0, "mkdir oldroot");
	cexpect(pivot_root_(sBwrapBase, "oldroot"), 0,
		"pivot_root(base, oldroot)");
	cexpect(call(chdir("/")), 0, "chdir /");
	cexpect(call(mkdir("proc", 0755)), 0, "mkdir proc");
	cexpect(bind_mount("oldroot/proc", "proc", MS_REC), 0, "bind proc");

	// --ro-bind / /, then --ro-bind /bin /usr/bin over it
	bwrap_bind("/oldroot/", "/newroot/", "/newroot");
	bwrap_bind("/oldroot/bin", "/newroot/usr/bin", "/newroot/usr/bin");
	// --dev /dev: a tmpfs, and the device files bound one by one (files
	// through their descriptors' links)
	cexpect(call(mount("tmpfs", "/newroot/dev", "tmpfs", MS_NOSUID | MS_NODEV,
		"mode=0755")), 0, "tmpfs dev");
	cexpect(write_file("/newroot/dev/null", ""), 0, "create dev/null");
	bwrap_bind("/oldroot/dev/null", "/newroot/dev/null", "/newroot/dev/null");
	// /dev/tty: no controlling terminal here, so an open of it fails; an
	// O_PATH descriptor does not open it (Linux's, and R5's Renguin)
	cexpect(write_file("/newroot/dev/tty", ""), 0, "create dev/tty");
	bwrap_bind("/oldroot/dev/tty", "/newroot/dev/tty", "/newroot/dev/tty");
	// Flatpak's --ro-bind /etc/hosts /etc/hosts, onto a file of a tmpfs
	if (access("/oldroot/etc/hosts", F_OK) == 0) {
		cexpect(call(mount("tmpfs", "/newroot/etc", "tmpfs", MS_NOSUID
			| MS_NODEV, "mode=0755")), 0, "tmpfs etc");
		cexpect(write_file("/newroot/etc/hosts", ""), 0, "create etc/hosts");
		bwrap_bind("/oldroot/etc/hosts", "/newroot/etc/hosts",
			"/newroot/etc/hosts");
	}

	// the old root goes, the second pivot
	cexpect(call(mount("oldroot", "oldroot", NULL, MS_SILENT | MS_REC
		| MS_PRIVATE, NULL)), 0, "oldroot private");
	cexpect(call(umount2("oldroot", MNT_DETACH)), 0, "detach oldroot");
	int oldRoot = open("/", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
	cexpect(oldRoot >= 0, 1, "open /");
	cexpect(call(chdir("/newroot")), 0, "chdir newroot");
	cexpect(pivot_root_(".", "."), 0, "pivot_root(., .)");
	cexpect(call(fchdir(oldRoot)), 0, "fchdir old root");
	cexpect(call(umount2(".", MNT_DETACH)), 0, "umount2(., MNT_DETACH)");
	cexpect(call(chdir("/")), 0, "chdir /");
	close(oldRoot);

	// the whole old root, read-only, with /bin also at /usr/bin
	cexpect(access("/bin/sh", X_OK) == 0 ? 0 : -errno, 0, "/bin/sh inside");
	cexpect(access("/usr/bin/sh", X_OK) == 0 ? 0 : -errno, 0,
		"/usr/bin/sh (the /bin bind) inside");
	cexpect(access(sBase, F_OK) == 0 ? 0 : -errno, 0,
		"this test's directory inside");
	cexpect(write_file(P("bwrapreal-ro"), "x"), -EROFS,
		"a write below the read-only root");
	cexpect(access("/sys/block", F_OK) == 0 ? 0 : -errno, 0,
		"/sys/block inside (R5: /sys in the namespace)");
	struct stat nullStat;
	cexpect(stat("/dev/null", &nullStat) == 0 && S_ISCHR(nullStat.st_mode), 1,
		"/dev/null a device (the file bind)");
	cexpect(write_file("/dev/null", "x"), 0, "a write to /dev/null");
}


static void
bwrapsys_inside(void)
{
	cexpect(enter_namespace(), 0, "unshare user and mount");
	cexpect(call(mount(NULL, "/", NULL, MS_SILENT | MS_SLAVE | MS_REC, NULL)),
		0, "MS_SLAVE /");
	cexpect(access("/sys/block", F_OK) == 0 ? 0 : -errno, 0,
		"/sys/block in the namespace");
	cexpect(call(mount("tmpfs", P("base"), "tmpfs", MS_NODEV | MS_NOSUID,
		NULL)), 0, "tmpfs base");
	cexpect(call(chdir(P("base"))), 0, "chdir base");
	cexpect(call(mkdir("newroot", 0755)), 0, "mkdir newroot");
	cexpect(call(mkdir("oldroot", 0755)), 0, "mkdir oldroot");
	cexpect(pivot_root_(P("base"), "oldroot"), 0, "pivot_root(base, oldroot)");
	cexpect(call(chdir("/")), 0, "chdir /");
	cexpect(bind_mount("newroot", "newroot", MS_MGC_VAL | MS_REC), 0,
		"newroot a mount point");
	cexpect(call(mkdir("proc", 0755)), 0, "mkdir proc");
	cexpect(bind_mount("oldroot/proc", "proc", MS_REC), 0, "bind proc");
	cexpect(call(mkdir("/newroot/sys", 0755)), 0, "mkdir sys");
	static const char* const kSysDirs[] = { "block", "bus", "class", "dev",
		"devices", NULL };
	for (int i = 0; kSysDirs[i] != NULL; i++) {
		char source[64], destination[64];
		snprintf(source, sizeof(source), "/oldroot/sys/%s", kSysDirs[i]);
		snprintf(destination, sizeof(destination), "/newroot/sys/%s",
			kSysDirs[i]);
		cexpect(call(mkdir(destination, 0755)), 0, "mkdir a sys directory");
		bwrap_bind(source, destination, destination);
	}
	cexpect(call(mount("oldroot", "oldroot", NULL, MS_SILENT | MS_REC
		| MS_PRIVATE, NULL)), 0, "oldroot private");
	cexpect(call(umount2("oldroot", MNT_DETACH)), 0, "detach oldroot");
	int oldRoot = open("/", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
	cexpect(call(chdir("/newroot")), 0, "chdir newroot");
	cexpect(pivot_root_(".", "."), 0, "pivot_root(., .)");
	cexpect(call(fchdir(oldRoot)), 0, "fchdir old root");
	cexpect(call(umount2(".", MNT_DETACH)), 0, "umount2(., MNT_DETACH)");
	cexpect(call(chdir("/")), 0, "chdir /");
	close(oldRoot);
	for (int i = 0; kSysDirs[i] != NULL; i++) {
		char path[64];
		snprintf(path, sizeof(path), "/sys/%s", kSysDirs[i]);
		DIR* dir = opendir(path);
		char what[96];
		snprintf(what, sizeof(what), "%s readable after the pivot", path);
		cexpect(dir != NULL ? 0 : -errno, 0, what);
		if (dir != NULL)
			closedir(dir);
	}
}


// #pragma mark - opath


static void
opath_checks(const char* path, const char* what)
{
	char text[160];
	int fd = open(path, O_PATH | O_CLOEXEC);
	snprintf(text, sizeof(text), "open(O_PATH) of %s", what);
	cexpect(fd >= 0 ? 0 : -errno, 0, text);
	if (fd < 0)
		return;
	struct stat st;
	snprintf(text, sizeof(text), "fstat() of the O_PATH %s", what);
	cexpect(call(fstat(fd, &st)), 0, text);
	snprintf(text, sizeof(text), "fcntl(F_SETFL) of the O_PATH %s", what);
	cexpect(call(fcntl(fd, F_SETFL, O_NONBLOCK)), -EBADF, text);
	char byte;
	snprintf(text, sizeof(text), "read() of the O_PATH %s", what);
	cexpect(call(read(fd, &byte, 1)), -EBADF, text);
	int count = 0;
	snprintf(text, sizeof(text), "ioctl(FIONREAD) of the O_PATH %s", what);
	cexpect(call(ioctl(fd, FIONREAD, &count)), -EBADF, text);
	snprintf(text, sizeof(text), "fsync() of the O_PATH %s", what);
	cexpect(call(fsync(fd)), -EBADF, text);
	close(fd);
}


static void
opath_inside(void)
{
	cexpect(enter_namespace(), 0, "unshare user and mount");
	opath_checks("/dev/null", "/dev/null");
	unlink(P("fifo"));
	cexpect(call(mkfifo(P("fifo"), 0600)), 0, "mkfifo");
	opath_checks(P("fifo"), "FIFO");
	unlink(P("fifo"));
}


// #pragma mark - bindlock


static void
bindlock_inside(void)
{
	cexpect(enter_namespace(), 0, "unshare user and mount (outer)");
	cexpect(call(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)), 0,
		"private /");
	cexpect(bind_mount(P("ro"), P("ro"), 0), 0, "bind ro");
	cexpect(remount_keep(P("ro"), MS_RDONLY), 0, "ro read-only");
	cexpect(bind_mount(P("mnt3"), P("mnt3"), 0), 0, "bind mnt3 (rw)");
	// a less privileged namespace: every mount copied is locked
	cexpect(enter_namespace(), 0, "unshare user and mount (inner)");
	cexpect(write_file(P("mnt3/target"), ""), 0, "a target file");
	int fd = open(P("ro/f"), O_RDONLY | O_CLOEXEC);
	cexpect(fd >= 0 ? 0 : -errno, 0, "open the read-only file");
	char link[64];
	snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
	long bound = bind_mount(link, P("mnt3/target"), 0);
	if (bound == 0) {
		cexpect(remount_keep(P("mnt3/target"), 0), -EPERM,
			"a read-write remount of the bind (the lock kept)");
	} else {
		cexpect(bound, -EINVAL, "the bind (refused only as EINVAL)");
	}
	int writable = open(P("mnt3/target"), O_WRONLY | O_CLOEXEC);
	cexpect(writable >= 0 ? 0 : -1, -1, "the target opened for writing");
	if (writable >= 0)
		close(writable);
	if (bound == 0)
		umount2(P("mnt3/target"), MNT_DETACH);
	unlink(P("mnt3/target"));
	close(fd);
}


// #pragma mark - predesc


static void
predesc_inside(void)
{
	int dir = open(P("src"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	int file = open(P("src/f"), O_RDWR | O_CLOEXEC);
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("ro"), P("mnt"), 0), 0, "bind ro");
	cexpect(remount_keep(P("mnt"), MS_RDONLY), 0, "remount ro");
	int roDir = open(P("mnt"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(pivot_into_tmpfs(), 0, "pivot_root");
	cexpect(call(umount2("/oldroot", MNT_DETACH)), 0, "detach the old root");
	cexpect(call(access(P("src/f"), F_OK)), -ENOENT, "unreachable by name");

	char text[8] = "";
	cexpect(pread(file, text, 3, 0) == 3 && memcmp(text, "src", 3) == 0, 1,
		"file reads");
	cexpect(call(pwrite(file, "src", 3, 0)), 3, "file writes");
	cexpect(call(fchmod(file, 0640)), 0, "fchmod");
	int fd = openat(dir, "f", O_RDWR | O_CLOEXEC);
	cexpect(fd >= 0, 1, "openat O_RDWR from the directory");
	if (fd >= 0)
		close(fd);
	cexpect(call(mkdirat(dir, "newdir", 0755)), 0, "mkdirat");
	cexpect(call(unlinkat(dir, "newdir", AT_REMOVEDIR)), 0, "rmdir");
	fd = openat(dir, "sub/g", O_RDONLY | O_CLOEXEC);
	cexpect(fd >= 0, 1, "down");
	if (fd >= 0)
		close(fd);
	if (!sHost) {
		// Renguin-only: ".." from under no mount of the table stays
		struct stat a, b;
		cexpect(fstatat(dir, "..", &a, 0) == 0 && fstat(dir, &b) == 0
			&& a.st_ino == b.st_ino, 1, ".. stays (Renguin)");
	}
	// opened through the read-only bind: stays read-only
	cexpect(call(openat(roDir, "f", O_RDWR | O_CLOEXEC)), -EROFS,
		"ro descriptor stays ro");
	cexpect(call(mkdirat(roDir, "d", 0755)), -EROFS, "ro mkdirat");
	close(dir);
	close(file);
	close(roDir);
}


// #pragma mark - noexec


static void
noexec_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(call(mount("tmpfs", P("mnt"), "tmpfs", MS_NOEXEC, NULL)), 0,
		"tmpfs noexec");
	cexpect(write_file(P("mnt/code"), "\xc3\xc3\xc3\xc3"), 0, "write");
	int fd = open(P("mnt/code"), O_RDONLY | O_CLOEXEC);
	cexpect(fd >= 0, 1, "open");
	void* map = mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0);
	cexpect(map == MAP_FAILED ? -errno : 0, -EPERM, "mmap PROT_EXEC");
	map = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	cexpect(map != MAP_FAILED, 1, "mmap PROT_READ");
	if (map != MAP_FAILED) {
		cexpect(call(mprotect(map, 4096, PROT_READ | PROT_EXEC)), -EACCES,
			"mprotect +PROT_EXEC");
		cexpect(call(mprotect(map, 4096, PROT_READ | PROT_WRITE)), 0,
			"mprotect +PROT_WRITE (private)");
		munmap(map, 4096);
	}
	close(fd);
}


// #pragma mark - move


static void
move_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(call(mount(P("src"), P("mnt2"), NULL, MS_MOVE, NULL)), -EINVAL,
		"move: not a mount");
	cexpect(call(mount("/proc", P("mnt2"), NULL, MS_MOVE, NULL)), -EINVAL,
		"move: locked");
	cexpect(bind_mount(P("src"), P("mnt"), 0), 0, "bind");
	cexpect(call(mount(P("mnt"), P("mnt2"), NULL, MS_MOVE, NULL)), 0, "move");
	cexpect(strcmp(read_file(P("mnt2/f")), "src"), 0, "at the new place");
	cexpect(strcmp(read_file(P("mnt/orig")), "mnt"), 0,
		"the old place uncovered");
	cexpect(mountinfo_has(P("mnt2"), NULL, 0), 1, "mountinfo: new place");
	cexpect(mountinfo_has(P("mnt"), NULL, 0), 0, "mountinfo: not the old");
	cexpect(call(mount(P("mnt2"), P("mnt2/sub"), NULL, MS_MOVE, NULL)),
		-ELOOP, "move below itself");
	cexpect(call(mount(P("mnt2"), P("ro/f"), NULL, MS_MOVE, NULL)), -EINVAL,
		"move a directory onto a file");
	// with a mount below it: the tree moves
	cexpect(bind_mount(P("ro"), P("mnt2/sub"), 0), 0, "bind below");
	cexpect(call(mount(P("mnt2"), P("mnt3"), NULL, MS_MOVE, NULL)), 0,
		"move the tree");
	cexpect(strcmp(read_file(P("mnt3/sub/f")), "ro"), 0, "below moved too");
	cexpect(mountinfo_has(P("mnt3/sub"), NULL, 0), 1, "mountinfo below");
	cexpect(call(umount2(P("mnt3/sub"), 0)), 0, "umount below");
	cexpect(call(umount2(P("mnt3"), 0)), 0, "umount");
}


// #pragma mark - security review of R3b


static char sLong[201];	// 200 x "n", for long names


/*!	One kind of metadata, made until it fails: 0 hard links of mnt/f, 1
	user.* attributes of mnt/f with an empty value, 2 symbolic links with a
	1000-byte target; names of 200 bytes and more (the number first, so
	that comparing them is cheap). Returns the count made, the error in
	*_error (0: \a cap was reached first).
*/
static int
fill_meta(int kind, int cap, long* _error)
{
	static char target[1001];
	memset(target, 't', 1000);
	target[1000] = '\0';
	char name[600];
	*_error = 0;
	for (int i = 0; i < cap; i++) {
		long result;
		if (kind == 0) {
			snprintf(name, sizeof(name), "%s/%d%s", P("mnt"), i, sLong);
			result = call(link(P("mnt/f"), name));
		} else if (kind == 1) {
			snprintf(name, sizeof(name), "user.%d%.180s", i, sLong);
			result = call(setxattr(P("mnt/f"), name, "", 0, 0));
		} else {
			snprintf(name, sizeof(name), "%s/%d%s", P("mnt"), i, sLong);
			result = call(symlink(target, name));
		}
		if (result != 0) {
			*_error = result;
			return i;
		}
	}
	return cap;
}


//! Removes what fill_meta() made; the number of failures
static int
unfill_meta(int kind, int count)
{
	char name[600];
	int failures = 0;
	for (int i = 0; i < count; i++) {
		long result;
		if (kind == 1) {
			snprintf(name, sizeof(name), "user.%d%.180s", i, sLong);
			result = call(removexattr(P("mnt/f"), name));
		} else {
			snprintf(name, sizeof(name), "%s/%d%s", P("mnt"), i, sLong);
			result = call(unlink(name));
		}
		if (result != 0)
			failures++;
	}
	return failures;
}


/*!	Finding 1: names (link()), attributes with an empty value and symbolic
	link targets are kernel memory; a size-limited tmpfs fills up with them
	(ENOSPC) instead of letting the kernel heap grow without bound, and
	gives the memory back when they go. Linux bounds them by nr_inodes (and
	attributes by the inode space that gives); Renguin, which keeps no inode
	limit, by size= (section 7), so the host run passes nr_inodes=1024.
*/
static void
tmpfsmeta_inside(void)
{
	memset(sLong, 'n', 200);
	sLong[200] = '\0';
	cexpect(enter_namespace(), 0, "enter");
	static const char* const kWhat[] = { "link", "empty xattr", "symlink" };
	const char* options = sHost ? "size=1m,nr_inodes=1024" : "size=1m";
	// 12000 of any of them is far more than 1 MiB (each costs at least
	// 200 bytes of name): a volume that never says ENOSPC is unbounded
	const int kCap = 12000;
	for (int kind = 0; kind < 3; kind++) {
		char what[96];
		snprintf(what, sizeof(what), "%s: mount", kWhat[kind]);
		if (call(mount("tmpfs", P("mnt"), "tmpfs", 0, options)) != 0) {
			cexpect(-errno, 0, what);
			continue;
		}
		cexpect(write_file(P("mnt/f"), "f\n"), 0, "the file");
		long error;
		int first = fill_meta(kind, kCap, &error);
		snprintf(what, sizeof(what), "%s: ENOSPC (%d made)", kWhat[kind],
			first);
		cexpect(error, -ENOSPC, what);
		snprintf(what, sizeof(what), "%s: bounded by the volume (%d made)",
			kWhat[kind], first);
		cexpect(first > 0 && first < 6000, 1, what);
		snprintf(what, sizeof(what), "%s: removed", kWhat[kind]);
		cexpect(unfill_meta(kind, first), 0, what);
		// Haiku frees a removed node in its vnode undertaker thread, a
		// little later (a symbolic link's target is charged to its node):
		// up to two seconds for the memory to come back
		int second = 0;
		for (int attempt = 0; attempt < 20; attempt++) {
			second = fill_meta(kind, kCap, &error);
			if (second >= first - first / 10 || error != -ENOSPC)
				break;
			unfill_meta(kind, second);
			usleep(100000);
		}
		snprintf(what, sizeof(what), "%s: ENOSPC again", kWhat[kind]);
		cexpect(error, -ENOSPC, what);
		snprintf(what, sizeof(what), "%s: the removal gave it back (%d, "
			"then %d)", kWhat[kind], first, second);
		cexpect(second >= first - first / 10 && second <= first + first / 10
			+ 2, 1, what);
		unfill_meta(kind, second);
		snprintf(what, sizeof(what), "%s: umount", kWhat[kind]);
		cexpect(call(umount2(P("mnt"), MNT_DETACH)), 0, what);
	}
}


/*!	Finding 2: pivot_root() moves the root and the working directory of
	every process of the namespace that were the old root (Linux's
	chroot_fs_refs()), not only the caller's: a sibling forked before the
	pivot with its working directory at "/", and one chroot()ed to "/",
	land in the new root and cannot reach the detached old root.
*/
static void
pivotsibling_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	int ready[2], go[2];
	if (pipe(ready) != 0 || pipe(go) != 0) {
		cexpect(0, 1, "pipes");
		return;
	}
	char relative[600];
	snprintf(relative, sizeof(relative), "%s/src/f", sBase + 1);
	pid_t siblings[2];
	for (int which = 0; which < 2; which++) {
		fflush(stdout);
		siblings[which] = fork();
		if (siblings[which] != 0)
			continue;
		sChildFailures = 0;
		const char* who = which == 0 ? "sibling" : "chrooted sibling";
		char what[96];
		if (which == 1)
			cexpect(call(chroot("/")), 0, "chroot /");
		cexpect(call(chdir("/")), 0, "chdir /");
		char byte = 1;
		if (write(ready[1], &byte, 1) != 1 || read(go[0], &byte, 1) != 1)
			_exit(1);
		snprintf(what, sizeof(what), "%s: its working directory moved",
			who);
		cexpect(call(access("oldroot", F_OK)), 0, what);
		snprintf(what, sizeof(what), "%s: nothing of the old root, "
			"relative", who);
		cexpect(call(access(relative, F_OK)), -ENOENT, what);
		snprintf(what, sizeof(what), "%s: its root moved", who);
		cexpect(call(access("/oldroot", F_OK)), 0, what);
		snprintf(what, sizeof(what), "%s: nothing of the old root, "
			"absolute", who);
		cexpect(call(access(P("src/f"), F_OK)), -ENOENT, what);
		fflush(stdout);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	char byte;
	for (int which = 0; which < 2; which++) {
		if (siblings[which] < 0 || read(ready[0], &byte, 1) != 1)
			cexpect(0, 1, "a sibling is ready");
	}
	cexpect(pivot_into_tmpfs(), 0, "pivot_root");
	cexpect(call(umount2("/oldroot", MNT_DETACH)), 0, "detach the old root");
	byte = 1;
	for (int which = 0; which < 2; which++)
		cexpect(write(go[1], &byte, 1), 1, "let a sibling look");
	for (int which = 0; which < 2; which++) {
		int status;
		cexpect(siblings[which] > 0 && waitpid(siblings[which], &status, 0)
			== siblings[which] && WIFEXITED(status)
			&& WEXITSTATUS(status) == 0, 1,
			which == 0 ? "the sibling" : "the chrooted sibling");
	}
}


struct open_how_v0 {
	uint64_t flags;
	uint64_t mode;
	uint64_t resolve;
};
#define RESOLVE_NO_XDEV_	0x01
#define RESOLVE_BENEATH_	0x08
#define RESOLVE_IN_ROOT_	0x10


static long
openat2_(int dirfd, const char* path, uint64_t flags, uint64_t resolve)
{
#ifndef SYS_openat2
#define SYS_openat2 437
#endif
	struct open_how_v0 how = { flags, 0, resolve };
	return call(syscall(SYS_openat2, dirfd, path, &how, sizeof(how)));
}


static long
close_result(long fd)
{
	if (fd >= 0) {
		close((int)fd);
		return 0;
	}
	return fd;
}


/*!	Finding 4: /proc's magic links (cwd, root, exe, fd/<n>) are not
	followed by a scoped walk (RESOLVE_BENEATH, RESOLVE_IN_ROOT) nor out of
	the /proc mount with RESOLVE_NO_XDEV: EXDEV, as Linux's nd_jump_link().
*/
static void
proclinkscope_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(call(chdir(P("src"))), 0, "chdir src");
	int proc = open("/proc", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(proc >= 0, 1, "open /proc");
	int file = open(P("src/f"), O_RDONLY | O_CLOEXEC);
	char fdPath[32];
	snprintf(fdPath, sizeof(fdPath), "self/fd/%d", file);
	static const struct {
		const char*	path;
		uint64_t	resolve;
		const char*	what;
	} kCases[] = {
		{ "self/cwd/f", RESOLVE_NO_XDEV_, "NO_XDEV through self/cwd" },
		{ "self/cwd/f", RESOLVE_BENEATH_, "BENEATH through self/cwd" },
		{ "self/cwd/f", RESOLVE_IN_ROOT_, "IN_ROOT through self/cwd" },
		{ "self/root/proc", RESOLVE_NO_XDEV_, "NO_XDEV through self/root" },
		{ "self/cwd", RESOLVE_NO_XDEV_, "NO_XDEV at self/cwd" },
		{ NULL, RESOLVE_NO_XDEV_, "NO_XDEV at self/fd/N" },
		{ NULL, RESOLVE_BENEATH_, "BENEATH at self/fd/N" },
	};
	for (size_t i = 0; i < sizeof(kCases) / sizeof(kCases[0]); i++) {
		cexpect(openat2_(proc, kCases[i].path != NULL ? kCases[i].path
			: fdPath, O_RDONLY, kCases[i].resolve), -EXDEV, kCases[i].what);
	}
	// without those flags they are followed
	cexpect(close_result(openat2_(proc, "self/cwd/f", O_RDONLY, 0)), 0,
		"self/cwd/f");
	cexpect(close_result(openat2_(proc, fdPath, O_RDONLY, 0)), 0,
		"self/fd/N");
	close(file);
	close(proc);
}


static volatile int sRaceStop;
static void* volatile sRaceAddress;
static volatile long sRaceExecutable;


static void*
mprotect_racer(void* /*unused*/)
{
	while (!sRaceStop) {
		if (mprotect(sRaceAddress, 4096, PROT_READ | PROT_EXEC) == 0)
			sRaceExecutable++;
	}
	return NULL;
}


/*!	Finding 3: a mapping of a noexec file can never be made executable,
	not even by another thread's mprotect() while mmap() is still running
	(the area is created without B_EXECUTE_AREA in its maximum protection).
	A race: best effort, it may miss the window on old code.
*/
static void
noexecrace_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(call(mount("tmpfs", P("mnt"), "tmpfs", MS_NOEXEC, NULL)), 0,
		"tmpfs noexec");
	cexpect(write_file(P("mnt/code"), "\xc3\xc3\xc3\xc3"), 0, "write");
	int fd = open(P("mnt/code"), O_RDONLY | O_CLOEXEC);
	void* map = mmap(NULL, 4096, PROT_READ, MAP_PRIVATE, fd, 0);
	cexpect(map != MAP_FAILED, 1, "mmap PROT_READ");
	if (map == MAP_FAILED)
		return;
	sRaceAddress = map;
	pthread_t thread;
	cexpect(pthread_create(&thread, NULL, mprotect_racer, NULL), 0,
		"thread");
	int bad = 0;
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		for (int i = 0; i < 100; i++) {
			void* again = mmap(map, 4096, PROT_READ, MAP_PRIVATE | MAP_FIXED,
				fd, 0);
			if (again != map)
				bad++;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 2);
	sRaceStop = 1;
	pthread_join(thread, NULL);
	cexpect(bad, 0, "MAP_FIXED again");
	cexpect(sRaceExecutable, 0, "mprotect +PROT_EXEC during mmap()");
	cexpect(call(mprotect(map, 4096, PROT_READ | PROT_EXEC)), -EACCES,
		"mprotect +PROT_EXEC after");
	munmap(map, 4096);
	close(fd);
}


// #pragma mark - fdrace


static volatile int sFdRaceStop;
static int sFdRaceNumber;		// the number both threads fight over
static int sFdRaceVictim;
static char sFdRacePath[512];
static volatile long sFdRaceAtNumber;	// opens given the number


static void*
fdrace_opener(void* /*unused*/)
{
	while (!sFdRaceStop) {
		int fd = open(sFdRacePath, O_RDWR | O_CLOEXEC);
		if (fd == sFdRaceNumber)
			sFdRaceAtNumber++;
				// left to the other thread, which closes or replaces it
		else if (fd >= 0)
			close(fd);
	}
	return NULL;
}


static void*
fdrace_replacer(void* /*unused*/)
{
	while (!sFdRaceStop) {
		close(sFdRaceNumber);
		// the opener may get the number now: replaced before its open
		// returns, on old code the open's marks went to the victim
		sched_yield();
		dup2(sFdRaceVictim, sFdRaceNumber);
	}
	return NULL;
}


static void
fdrace_inside(void)
{
	// opened before unshare(): no namespace's record of its mount
	sFdRaceVictim = open(P("ro/f"), O_RDONLY);
	cexpect(sFdRaceVictim >= 0 ? 0 : -errno, 0, "open the victim");
	cexpect(enter_namespace(), 0, "unshare user and mount (outer)");
	cexpect(call(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)), 0,
		"private /");
	cexpect(bind_mount(P("ro"), P("ro"), 0), 0, "bind ro");
	cexpect(remount_keep(P("ro"), MS_RDONLY), 0, "ro read-only");
	cexpect(bind_mount(P("mnt3"), P("mnt3"), 0), 0, "bind mnt3 (rw)");
	cexpect(enter_namespace(), 0, "unshare user and mount (inner)");
	cexpect(write_file(P("mnt3/w"), "w"), 0, "the read-write file");
	cexpect(write_file(P("mnt3/target"), ""), 0, "a target file");
	snprintf(sFdRacePath, sizeof(sFdRacePath), "%s", P("mnt3/w"));
	char link[64];
	snprintf(link, sizeof(link), "/proc/self/fd/%d", sFdRaceVictim);
	cexpect(bind_mount(link, P("mnt3/target"), 0), -EINVAL,
		"the victim's bind before the race");

	sFdRaceNumber = open(sFdRacePath, O_RDWR | O_CLOEXEC);
	close(sFdRaceNumber);
	pthread_t opener, replacer;
	cexpect(pthread_create(&opener, NULL, fdrace_opener, NULL), 0,
		"opener thread");
	cexpect(pthread_create(&replacer, NULL, fdrace_replacer, NULL), 0,
		"replacer thread");
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		usleep(100000);
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 3);
	sFdRaceStop = 1;
	pthread_join(opener, NULL);
	pthread_join(replacer, NULL);
	if (sLogFd >= 0 && !sHost) {
		char text[128];
		snprintf(text, sizeof(text), "libc-mountns2 fdrace: %ld opens given "
			"the contested number\n", sFdRaceAtNumber);
		if (write(sLogFd, text, strlen(text)) < 0)
			;
	}

	long bound = bind_mount(link, P("mnt3/target"), 0);
	cexpect(bound, -EINVAL, "the victim's bind after the race");
	if (bound == 0) {
		int writable = open(P("mnt3/target"), O_WRONLY | O_CLOEXEC);
		cexpect(writable >= 0 ? 0 : -1, -1,
			"the locked file writable through the bind");
		if (writable >= 0)
			close(writable);
		umount2(P("mnt3/target"), MNT_DETACH);
	}
	unlink(P("mnt3/target"));
	unlink(P("mnt3/w"));
	close(sFdRaceNumber);
	close(sFdRaceVictim);
}


// #pragma mark - readrace


static volatile int sReadRaceStop;
static int sReadRaceRo, sReadRaceRw;
static const int kReadRaceSlot = 100;


static void*
readrace_swapper(void* /*unused*/)
{
	while (!sReadRaceStop) {
		dup2(sReadRaceRw, kReadRaceSlot);
		dup2(sReadRaceRo, kReadRaceSlot);
	}
	return NULL;
}


static void
readrace_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("ro"), P("ro"), 0), 0, "bind ro");
	cexpect(remount_keep(P("ro"), MS_RDONLY), 0, "ro read-only");
	cexpect(write_file(P("mnt3/w"), "w"), 0, "the writable file");
	sReadRaceRo = open(P("ro/f"), O_RDONLY | O_CLOEXEC);
	sReadRaceRw = open(P("mnt3/w"), O_RDONLY | O_CLOEXEC);
	struct stat victim;
	cexpect(sReadRaceRo >= 0 && sReadRaceRw >= 0
		&& fstat(sReadRaceRo, &victim) == 0, 1, "open both");
	if (sReadRaceRo < 0 || sReadRaceRw < 0)
		return;
	// without the race: EROFS
	char link[64];
	snprintf(link, sizeof(link), "/proc/self/fd/%d", sReadRaceRo);
	cexpect(call(open(link, O_WRONLY | O_CLOEXEC)), -EROFS,
		"the read-only file's link for writing");

	snprintf(link, sizeof(link), "/proc/self/fd/%d", kReadRaceSlot);
	pthread_t thread;
	cexpect(pthread_create(&thread, NULL, readrace_swapper, NULL), 0,
		"swapper thread");
	long won = 0, opened = 0;
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		for (int i = 0; i < 200; i++) {
			int fd = open(link, O_WRONLY | O_CLOEXEC);
			if (fd < 0)
				continue;
			opened++;
			struct stat got;
			if (fstat(fd, &got) == 0 && got.st_ino == victim.st_ino
				&& got.st_dev == victim.st_dev) {
				won++;
			}
			close(fd);
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 3 && won == 0);
	sReadRaceStop = 1;
	pthread_join(thread, NULL);
	if (sLogFd >= 0 && !sHost) {
		char text[128];
		snprintf(text, sizeof(text), "libc-mountns2 readrace: %ld opens for "
			"writing, %ld of the read-only file\n", opened, won);
		if (write(sLogFd, text, strlen(text)) < 0)
			;
	}
	cexpect(won, 0, "the read-only file opened for writing (WRITABLE)");
	unlink(P("mnt3/w"));
	close(sReadRaceRo);
	close(sReadRaceRw);
}


// #pragma mark - main


static void
run_part(const char* part, void (*function)(void))
{
	begin_part(part);
	in_child(function);
	end_part();
}


static const char* sOnly;


static bool
wanted(const char* part)
{
	return sOnly == NULL || strcmp(sOnly, part) == 0;
}


int
main(int argc, char** argv)
{
	if (argc >= 2 && strcmp(argv[1], "--exit42") == 0)
		return 42;
	if (argc >= 3 && strcmp(argv[1], "--bwrap-probe") == 0) {
		snprintf(sBase, sizeof(sBase), "%.255s", argv[2]);
		return bwrap_probe();
	}
	sHost = argc >= 2 && strcmp(argv[1], "--host") == 0;
	if (!sHost)
		sLogFd = open("/dev/dprintf", O_WRONLY | O_CLOEXEC);
	for (int i = 1; i + 1 < argc; i++) {
		if (strcmp(argv[i], "--only") == 0)
			sOnly = argv[i + 1];
	}
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (make_tree() != 0) {
		printf("FAIL tree\n");
		return 1;
	}

	if (wanted("tmpfs")) {
		begin_part("tmpfs");
		tmpfs_part();
		end_part();
	}
	if (wanted("proc"))
		run_part("proc", proc_inside);
	if (wanted("devpts"))
		run_part("devpts", devpts_inside);
	if (wanted("mqueue"))
		run_part("mqueue", mqueue_inside);
	if (wanted("pivot")) {
		begin_part("pivot");
		in_child(pivot_inside);
		in_child(pivot_cwd_inside);
		end_part();
	}
	if (wanted("pivotlocked"))
		run_part("pivotlocked", pivotlocked_inside);
	if (wanted("chroot")) {
		begin_part("chroot");
		in_child(chroot_inside);
		in_child(chroot_unprivileged);
		end_part();
	}
	if (wanted("revealing"))
		run_part("revealing", revealing_inside);
	if (wanted("bwrap"))
		run_part("bwrap", bwrap_inside);
	if (wanted("bwrapreal")) {
		sBwrapBase = P("base");
		run_part("bwrapreal", bwrapreal_inside);
	}

	if (wanted("bwrapsys"))
		run_part("bwrapsys", bwrapsys_inside);
	if (wanted("opath"))
		run_part("opath", opath_inside);
	if (wanted("bindlock"))
		run_part("bindlock", bindlock_inside);
	if (wanted("predesc"))
		run_part("predesc", predesc_inside);
	if (wanted("noexec"))
		run_part("noexec", noexec_inside);
	if (wanted("move"))
		run_part("move", move_inside);
	if (wanted("tmpfsmeta"))
		run_part("tmpfsmeta", tmpfsmeta_inside);
	if (wanted("pivotsibling"))
		run_part("pivotsibling", pivotsibling_inside);
	if (wanted("proclinkscope"))
		run_part("proclinkscope", proclinkscope_inside);
	if (wanted("noexecrace"))
		run_part("noexecrace", noexecrace_inside);
	if (wanted("fdrace"))
		run_part("fdrace", fdrace_inside);
	if (wanted("readrace"))
		run_part("readrace", readrace_inside);

	remove_tree();
	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}
