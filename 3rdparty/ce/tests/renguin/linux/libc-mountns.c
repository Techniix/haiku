/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Mount namespaces, R3a (batch 17; docs/design/renguin-security-model.md
 * section 4.3, rules 2.4 and 2.5), and the two R3 prerequisites of the R2
 * review. Static glibc program. One line per part, then "ok"; each part
 * runs in fork()ed children, inside unshare(CLONE_NEWUSER | CLONE_NEWNS).
 * The expectations were written from the Linux 6.1 sources
 * (fs/namespace.c, fs/namei.c, fs/open.c, fs/fhandle.c) and checked by
 * running this program natively on a Linux host as an unprivileged user:
 * "libc-mountns --host" skips only the checks marked Renguin-only (Haiku's
 * tree, /var/shared_memory, and Renguin's documented deviations).
 * "--only <part>" runs one part (the old-code runs of the PR use it).
 *
 *  unshare     unshare(CLONE_NEWNS) needs CAP_SYS_ADMIN in the caller's user
 *              namespace (EPERM in the first), a single thread (EINVAL);
 *              clone() with CLONE_NEWNS | CLONE_FS (EINVAL); mount() in the
 *              first namespace (EPERM); /proc/self/ns/mnt changes
 *  bind        a bind mount is seen inside only: the files of its source at
 *              its target, the target's own files hidden; outside nothing
 *              changes; propagation flags (MS_PRIVATE ok; Renguin-only: a
 *              shared mount EINVAL; a file system Renguin does not
 *              have, ENODEV: new tmpfs mounts are R3b's, libc-mountns2)
 *  rdonly      a read-only bind refuses every write route with EROFS: open
 *              for writing, O_TRUNC, O_CREAT of a new name, truncate,
 *              unlink, rmdir, rename, link, symlink, mknod, mkdir, chmod,
 *              chown, utimes, setxattr, removexattr; fchmod and futimens of
 *              a descriptor opened through it; reopening it for writing
 *              through /proc/self/fd; access(W_OK); a shared writable
 *              mapping (EACCES, the descriptor is read-only) and mprotect
 *              raising one (EACCES); the source stays writable
 *  routes      every lookup route, from inside a namespace that hides the
 *              target under a bind: absolute paths, *at() with a
 *              descriptor, the working directory, ".." at a mount root and
 *              at the root, absolute and relative links, exec and "#!"
 *              interpreters, AF_UNIX bind and connect, inotify watches,
 *              openat2() with RESOLVE_*, open_by_handle_at() (EPERM), /dev
 *              (no fall-through to Haiku's devices); a descriptor opened
 *              before the mount still reaches what it named
 *  haiku       (Renguin-only) no fall-through to Haiku's tree: Haiku-only
 *              names, /boot link targets and /tmp vanish with /boot
 *  race        one thread swaps a directory and a link to the hidden
 *              directory under one name, another opens a file through it:
 *              never the hidden file
 *  locked      the mounts of a namespace copied from another user
 *              namespace's are locked: umount2() EINVAL, remount clearing
 *              ro, nosuid, nodev or noexec EPERM, keeping them 0; a bind of
 *              a tree with locked mounts EINVAL without MS_REC; one's own
 *              mounts unmount
 *  mountinfo   /proc/self/mountinfo and /proc/self/mounts list the bind
 *              with "ro", only inside; the parent field names a mount
 *  statfs      statfs/fstatfs/statvfs report ST_RDONLY; getmntent() finds
 *              the bind with "ro"
 *  forkexec    fork() and execve() keep the table; clone(CLONE_NEWNS)
 *              copies it; setns() into another team's mount namespace
 *
 * Regressions of the R2 review (R3 prerequisites):
 *
 *  memfd       (Renguin-only) another team scanning /var/shared_memory while
 *              memfd files are made never finds or opens one; a memfd still
 *              reads, writes, maps and seals, with no name (st_nlink 0)
 *  procdir     32 /proc directories open at once (16 before), each listing
 *              itself; dup() shares the position, a second open does not;
 *              no placeholder directory appears in /tmp
 *
 * Regressions of the R3a security review:
 *
 *  startmount  a descriptor opened through a read-only bind stays read-only
 *              while another thread walks from another directory (the
 *              cache of start mounts was read field by field), and when a
 *              writable bind of the same directory has a nearer root
 *              (openat, mkdirat, faccessat, fchmodat, unlinkat); fchdir()
 *              and chdir() through the read-only bind keep it read-only
 *  beneath     RESOLVE_BENEATH and RESOLVE_IN_ROOT: ".." at the start, a
 *              /proc directory as the start, and a thread moving the walk's
 *              directory out from under the start: never a file outside
 *              (first table and a namespace)
 *  lookuprace  in a namespace, a thread renames bn/root/d1 out and back
 *              for up to 20 s while eight others look up "d1" in bn/root
 *              (fstatat()) and walk d1/d2/../../../secret with
 *              RESOLVE_BENEATH: lookups fail only with ENOENT, the walk
 *              only with EXDEV, EAGAIN or ENOENT (Haiku's entry cache race
 *              behind beneath's rare "other errors")
 *  proclinks   /proc/<pid>/exe, cwd and root inside a namespace: O_CREAT |
 *              O_EXCL EEXIST, faccessat(AT_SYMLINK_NOFOLLOW) of the link,
 *              exe of a program that exists only in the namespace, also
 *              after its unlink; another team's (Renguin-only) EACCES
 *  busy        rename and rmdir of a directory that is a mount point of
 *              another mount of the namespace: EBUSY
 *  limits      (Renguin-only) 1024 mount namespaces per user namespace,
 *              then ENOSPC
 */

#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <mntent.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <time.h>
#include <unistd.h>

#ifndef CLONE_NEWUSER
#define CLONE_NEWUSER 0x10000000
#endif
#ifndef SYS_openat2
#define SYS_openat2 437
#endif
#ifndef MFD_ALLOW_SEALING
#define MFD_ALLOW_SEALING 2
#endif
#ifndef F_ADD_SEALS
#define F_ADD_SEALS 1033
#define F_SEAL_WRITE 0x0008
#endif

struct open_how_v0 {
	uint64_t flags;
	uint64_t mode;
	uint64_t resolve;
};

#define RESOLVE_NO_XDEV			0x01
#define RESOLVE_NO_MAGICLINKS	0x02
#define RESOLVE_NO_SYMLINKS		0x04
#define RESOLVE_BENEATH			0x08
#define RESOLVE_IN_ROOT			0x10

static int sHost;
static const char* sSelf;
static const char* sPart;
static int sPartFailures;
static int sFailures;
static int sChildFailures;
static char sBase[4096];		// the work directory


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


//! In a child: one check
static void
cexpect(long result, long want, const char* what)
{
	if (result != want) {
		// on standard output: the harness shows it with the result
		printf("FAIL %s: %s gave %ld, want %ld\n", sPart, what, result,
			want);
		fflush(stdout);
		sChildFailures++;
	}
}


//! In the parent: one check
static void
expect(long result, long want, const char* what)
{
	if (result != want) {
		printf("FAIL %s: %s gave %ld, want %ld\n", sPart, what, result,
			want);
		sPartFailures++;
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
		fflush(stderr);
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status;
	if (pid < 0 || waitpid(pid, &status, 0) != pid) {
		expect(-1, 0, "fork");
		return;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		if (!WIFEXITED(status))
			fprintf(stderr, "FAIL %s: child status %#x\n", sPart, status);
		sPartFailures++;
	}
}


static void
path_of(char* out, size_t size, const char* relative)
{
	snprintf(out, size, "%s/%s", sBase, relative);
}


static const char*
P(const char* relative)
{
	static char buffers[8][512];
	static int next;
	char* out = buffers[next++ % 8];
	path_of(out, 512, relative);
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


//! The first line of a file, or "" (errno in *_error)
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


/*!	unshare(CLONE_NEWUSER | CLONE_NEWNS), then the maps: the caller's IDs
	are 0 inside. Returns 0 or -errno.
*/
static int
enter_namespace(void)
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
	result = write_proc("/proc/self/setgroups", "deny");
	if (result != 0)
		return result;
	snprintf(map, sizeof(map), "0 %u 1", (unsigned)gid);
	return write_proc("/proc/self/gid_map", map);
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


/*!	A bind remount adding \a flags to the flags the mount has (statvfs()),
	as bubblewrap does: a mount copied from another user namespace may have
	nosuid or nodev locked (a Linux host's /tmp), and a remount that leaves
	one out would be EPERM.
*/
static long
remount_keep(const char* target, unsigned long flags)
{
	struct statvfs vfs;
	if (statvfs(target, &vfs) != 0)
		return -errno;
	if ((vfs.f_flag & ST_NOSUID) != 0)
		flags |= MS_NOSUID;
	if ((vfs.f_flag & ST_NODEV) != 0)
		flags |= MS_NODEV;
	if ((vfs.f_flag & ST_NOEXEC) != 0)
		flags |= MS_NOEXEC;
	return remount(target, flags);
}


static long
openat2_(int dirfd, const char* path, uint64_t flags, uint64_t resolve)
{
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


//! Whether /proc/self/mountinfo has a mount at \a point (options in *opts)
static int
mountinfo_has(const char* point, char* options, size_t size, int* _parent,
	int* _id)
{
	FILE* file = fopen("/proc/self/mountinfo", "re");
	if (file == NULL)
		return 0;
	char line[1024];
	int found = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		int id, parent;
		char root[512], mountPoint[512], opts[256];
		if (sscanf(line, "%d %d %*s %511s %511s %255s", &id, &parent, root,
				mountPoint, opts) != 5) {
			continue;
		}
		if (strcmp(mountPoint, point) == 0) {
			found = 1;
			if (options != NULL)
				snprintf(options, size, "%s", opts);
			if (_parent != NULL)
				*_parent = parent;
			if (_id != NULL)
				*_id = id;
		}
	}
	fclose(file);
	return found;
}


static int
mountinfo_has_id(int wanted)
{
	FILE* file = fopen("/proc/self/mountinfo", "re");
	if (file == NULL)
		return 0;
	char line[1024];
	int found = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		int id;
		if (sscanf(line, "%d", &id) == 1 && id == wanted)
			found = 1;
	}
	fclose(file);
	return found;
}


/*!	The work tree, made in the first namespace:
	src/f "src", src/sub/g; target/orig "target"; empty/;
	hide/x "hidden", hide/d/; cover/inner/ (a symlink up -> ../sentinel),
	cover/sentinel "sentinel"; race/real/x "visible", race/link ->
	<base>/hide; links l_abs -> <base>/hide/x, l_rel -> hide/x
*/
static int
make_tree(void)
{
	char base[256];
	snprintf(base, sizeof(base), "/tmp/rg-mountns-%d", (int)getpid());
	if (mkdir(base, 0755) != 0 && errno != EEXIST)
		return -errno;
	// the canonical path: on Renguin /tmp is a link into /boot, and the
	// mount table and getcwd() name directories without links
	if (realpath(base, sBase) == NULL)
		return -errno;
	static const char* const kDirs[] = {
		"src", "src/sub", "target", "target2", "empty", "hide",
		"hide/d", "cover", "cover/inner", "race", "race/real", "ro",
		"mnt", "mnt2", "src/emptysub", "bn", "bn/root", "bn/root/d1",
		"bn/root/d1/d2", "bn/out", NULL
	};
	for (int i = 0; kDirs[i] != NULL; i++) {
		if (mkdir(P(kDirs[i]), 0755) != 0 && errno != EEXIST)
			return -errno;
	}
	if (write_file(P("src/f"), "src\n") != 0
		|| write_file(P("src/sub/g"), "g\n") != 0
		|| write_file(P("target/orig"), "target\n") != 0
		|| write_file(P("hide/x"), "hidden\n") != 0
		|| write_file(P("cover/sentinel"), "sentinel\n") != 0
		|| write_file(P("race/real/x"), "visible\n") != 0
		|| write_file(P("ro/f"), "ro\n") != 0) {
		return -EIO;
	}
	mkdir(P("ro/sub"), 0755);
	mkdir(P("ro/rmme"), 0755);
	if (write_file(P("ro/sub/g"), "g\n") != 0
		|| write_file(P("bn/secret"), "outside\n") != 0
		|| write_file(P("bn/root/secret"), "inside\n") != 0) {
		return -EIO;
	}
	symlink("../sentinel", P("cover/inner/up"));
	symlink(P("hide"), P("race/link"));
	symlink(P("hide/x"), P("l_abs"));
	symlink("hide/x", P("l_rel"));
	return 0;
}


static void
remove_tree(void)
{
	char command[600];
	snprintf(command, sizeof(command), "rm -rf %s", sBase);
	if (system(command) != 0) {
		// best effort (the default root has a shell)
	}
}


// #pragma mark - unshare


static void
unshare_first(void)
{
	// in the first user namespace, as a user without capabilities
	if (getuid() != 0) {
		cexpect(call(unshare(CLONE_NEWNS)), -EPERM, "unshare(NEWNS) unpriv");
		cexpect(call(mount(P("src"), P("target"), NULL, MS_BIND, NULL)),
			-EPERM, "mount in the first namespace");
	}
	cexpect(call(syscall(SYS_clone, CLONE_NEWNS | CLONE_FS | SIGCHLD, 0, 0,
		0, 0)), -EINVAL, "clone(NEWNS | FS)");
	char before[64], after[64];
	ssize_t length = readlink("/proc/self/ns/mnt", before, sizeof(before) - 1);
	before[length > 0 ? length : 0] = '\0';
	cexpect(strncmp(before, "mnt:[", 5), 0, "ns/mnt link");
	cexpect(enter_namespace(), 0, "unshare(NEWUSER | NEWNS)");
	length = readlink("/proc/self/ns/mnt", after, sizeof(after) - 1);
	after[length > 0 ? length : 0] = '\0';
	cexpect(strncmp(after, "mnt:[", 5) == 0 && strcmp(before, after) != 0, 1,
		"ns/mnt changed");
	// inside: CAP_SYS_ADMIN of the namespace's creator
	cexpect(call(unshare(CLONE_NEWNS)), 0, "unshare(NEWNS) inside");
}


static void*
sleeper(void* data)
{
	(void)data;
	sleep(2);
	return NULL;
}


static void
unshare_thread(void)
{
	// Renguin-only: Haiku's threads share the working directory and root,
	// so CLONE_NEWNS (which implies CLONE_FS) needs a single thread;
	// Linux gives the calling thread its own fs_struct (section 7)
	cexpect(enter_namespace(), 0, "enter");
	pthread_t thread;
	pthread_create(&thread, NULL, sleeper, NULL);
	cexpect(call(unshare(CLONE_NEWNS)), -EINVAL, "unshare with a thread");
	fflush(stderr);
	_exit(sChildFailures > 0 ? 1 : 0);
}


// #pragma mark - bind


static int sPipe[2];
static void bind_inside(void);


static void
bind_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind");
	cexpect(strcmp(read_file(P("target/f")), "src"), 0, "source's file");
	cexpect(call(access(P("target/orig"), F_OK)), -ENOENT, "target's hidden");
	cexpect(strcmp(read_file(P("target/sub/g")), "g"), 0, "below");
	// propagation: private (and slave) accepted; a mount root needed
	cexpect(call(mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)), 0,
		"MS_PRIVATE /");
	cexpect(call(mount(NULL, P("target"), NULL, MS_SLAVE, NULL)), 0,
		"MS_SLAVE");
	cexpect(call(mount(NULL, P("src/sub"), NULL, MS_PRIVATE, NULL)), -EINVAL,
		"MS_PRIVATE not a mount");
	cexpect(call(mount(NULL, P("target"), NULL, MS_PRIVATE | MS_SLAVE, NULL)),
		-EINVAL, "two types");
	cexpect(bind_mount(P("src/f"), P("target2"), 0), -ENOTDIR, "file on dir");
	cexpect(bind_mount(P("nonexistent"), P("target2"), 0), -ENOENT, "no source");
	if (!sHost) {
		// Renguin-only: shared propagation is refused (section 4.3); a
		// file system Renguin has no mount of is ENODEV (R3b: tmpfs, proc,
		// devpts and mqueue are libc-mountns2's)
		cexpect(call(mount(NULL, P("target"), NULL, MS_SHARED, NULL)),
			-EINVAL, "MS_SHARED (Renguin)");
		cexpect(call(mount("none", P("target2"), "ext4", 0, NULL)),
			-ENODEV, "ext4 (Renguin)");
	}
	// tell the parent, then wait for it to look
	char byte = 1;
	write(sPipe[1], &byte, 1);
	read(sPipe[0], &byte, 1);
	// a forked child sees it too
	pid_t pid = fork();
	if (pid == 0)
		_exit(strcmp(read_file(P("target/f")), "src") == 0 ? 0 : 1);
	int status;
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) && WEXITSTATUS(status) == 0, 1, "fork sees it");
}


// #pragma mark - rdonly


static void
rdonly_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("ro"), P("mnt"), 0), 0, "bind");
	cexpect(remount_keep(P("mnt"), MS_RDONLY), 0, "remount ro");
	// a descriptor opened for reading through it, before the writes
	int fd = open(P("mnt/f"), O_RDONLY | O_CLOEXEC);
	cexpect(fd >= 0, 1, "open for reading");

	cexpect(call(open(P("mnt/f"), O_WRONLY)), -EROFS, "O_WRONLY");
	cexpect(call(open(P("mnt/f"), O_RDWR)), -EROFS, "O_RDWR");
	cexpect(call(open(P("mnt/f"), O_RDONLY | O_TRUNC)), -EROFS, "O_TRUNC");
	cexpect(call(open(P("mnt/new"), O_WRONLY | O_CREAT, 0644)), -EROFS,
		"O_CREAT");
	cexpect(call(truncate(P("mnt/f"), 0)), -EROFS, "truncate");
	cexpect(call(unlink(P("mnt/f"))), -EROFS, "unlink");
	cexpect(call(rmdir(P("mnt/rmme"))), -EROFS, "rmdir");
	cexpect(call(rename(P("mnt/f"), P("mnt/f2"))), -EROFS, "rename");
	cexpect(call(syscall(SYS_renameat2, AT_FDCWD, P("mnt/f"), AT_FDCWD,
		P("mnt/f3"), 0)), -EROFS, "renameat2");
	cexpect(call(link(P("mnt/f"), P("mnt/h"))), -EROFS, "link");
	cexpect(call(symlink("x", P("mnt/l"))), -EROFS, "symlink");
	cexpect(call(mknod(P("mnt/p"), S_IFIFO | 0644, 0)), -EROFS, "mknod");
	cexpect(call(mkdir(P("mnt/d"), 0755)), -EROFS, "mkdir");
	cexpect(call(chmod(P("mnt/f"), 0600)), -EROFS, "chmod");
	cexpect(call(chown(P("mnt/f"), getuid(), -1)), -EROFS, "chown");
	cexpect(call(utimensat(AT_FDCWD, P("mnt/f"), NULL, 0)), -EROFS,
		"utimensat");
	cexpect(call(utimes(P("mnt/f"), NULL)), -EROFS, "utimes");
	cexpect(call(setxattr(P("mnt/f"), "user.renga", "v", 1, 0)), -EROFS,
		"setxattr");
	cexpect(call(removexattr(P("mnt/f"), "user.renga")), -EROFS,
		"removexattr");
	cexpect(call(fchmod(fd, 0600)), -EROFS, "fchmod");
	cexpect(call(futimens(fd, NULL)), -EROFS, "futimens");
	cexpect(call(fsetxattr(fd, "user.renga", "v", 1, 0)), -EROFS,
		"fsetxattr");
	cexpect(call(access(P("mnt/f"), W_OK)), -EROFS, "access W_OK");
	cexpect(call(access(P("mnt/f"), R_OK)), 0, "access R_OK");
	char reopen[64];
	snprintf(reopen, sizeof(reopen), "/proc/self/fd/%d", fd);
	cexpect(call(open(reopen, O_RDWR)), -EROFS, "/proc/self/fd reopen");
	cexpect(close_result(call(open(reopen, O_RDONLY | O_CLOEXEC))), 0,
		"/proc/self/fd reopen for reading");
	void* map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	cexpect(map == MAP_FAILED ? -errno : 0, -EACCES, "shared writable map");
	map = mmap(NULL, 4096, PROT_READ, MAP_SHARED, fd, 0);
	cexpect(map != MAP_FAILED, 1, "shared readable map");
	if (map != MAP_FAILED) {
		cexpect(call(mprotect(map, 4096, PROT_READ | PROT_WRITE)), -EACCES,
			"mprotect to writable");
		munmap(map, 4096);
	}
	cexpect(strcmp(read_file(P("mnt/f")), "ro"), 0, "unchanged");
	// the source stays writable
	cexpect(write_file(P("ro/f"), "ro\n"), 0, "source writable");
	// a second bind of the same directory is writable
	cexpect(bind_mount(P("ro"), P("mnt2"), 0), 0, "second bind");
	cexpect(close_result(call(open(P("mnt2/f"), O_WRONLY | O_CLOEXEC))), 0,
		"second bind writable");
	close(fd);
}


// #pragma mark - routes


static void
routes_inside(void)
{
	// first namespace: a socket bound in hide/, a descriptor of hide/
	int server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un address;
	memset(&address, 0, sizeof(address));
	address.sun_family = AF_UNIX;
	snprintf(address.sun_path, sizeof(address.sun_path), "%s/hide/sock",
		sBase);
	unlink(address.sun_path);
	cexpect(call(bind(server, (struct sockaddr*)&address, sizeof(address))),
		0, "socket bind outside");
	listen(server, 4);
	int before = open(P("hide"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);

	cexpect(enter_namespace(), 0, "enter");
	// hide/ is covered by cover/inner (whose parent has "sentinel")
	cexpect(bind_mount(P("cover/inner"), P("hide"), 0), 0, "bind");

	// absolute
	cexpect(call(access(P("hide/x"), F_OK)), -ENOENT, "absolute");
	// *at() with a descriptor opened after the mount
	int dir = open(P("hide"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(call(faccessat(dir, "x", F_OK, 0)), -ENOENT, "*at()");
	// a descriptor opened before still names the directory it named
	cexpect(call(faccessat(before, "x", F_OK, 0)), 0, "descriptor before");
	// the working directory
	cexpect(call(chdir(P("hide"))), 0, "chdir");
	cexpect(call(access("x", F_OK)), -ENOENT, "working directory");
	char cwd[512];
	cexpect(getcwd(cwd, sizeof(cwd)) != NULL
		&& strcmp(cwd, P("hide")) == 0, 1, "getcwd");
	// ".." at the mount's root: to the mount point's parent, not the
	// source's
	cexpect(call(access("../sentinel", F_OK)), -ENOENT, ".. from cwd");
	cexpect(call(access(P("hide/../sentinel"), F_OK)), -ENOENT,
		".. absolute");
	cexpect(call(faccessat(dir, "../sentinel", F_OK, 0)), -ENOENT,
		".. from descriptor");
	struct stat a, b;
	cexpect(call(stat("..", &a)) == 0 && call(stat(sBase, &b)) == 0
		&& a.st_ino == b.st_ino && a.st_dev == b.st_dev, 1,
		".. is the mount point's parent");
	// a relative link in the mount up past its root
	cexpect(call(access(P("hide/up"), F_OK)), -ENOENT, "link .. past root");
	// ".." at the root stays there
	cexpect(call(stat("/../../..", &a)) == 0 && call(stat("/", &b)) == 0
		&& a.st_ino == b.st_ino && a.st_dev == b.st_dev, 1, ".. at /");
	// absolute and relative links
	cexpect(call(access(P("l_abs"), F_OK)), -ENOENT, "absolute link");
	cexpect(call(access(P("l_rel"), F_OK)), -ENOENT, "relative link");
	// exec and "#!" interpreters
	char script[512], interpreter[512];
	snprintf(script, sizeof(script), "%s/script.sh", sBase);
	snprintf(interpreter, sizeof(interpreter), "#!%s/hide/x\n", sBase);
	write_file(script, interpreter);
	chmod(script, 0755);
	char* argv[] = { script, NULL };
	char* envp[] = { NULL };
	cexpect(call(execve(script, argv, envp)), -ENOENT, "#! interpreter");
	chmod(P("hide/x"), 0755);
	char* argv2[] = { (char*)P("hide/x"), NULL };
	cexpect(call(execve(P("hide/x"), argv2, envp)), -ENOENT, "exec");
	// AF_UNIX
	int client = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(client, (struct sockaddr*)&address,
		sizeof(address))), -ENOENT, "connect");
	int inner = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	struct sockaddr_un innerAddress = address;
	snprintf(innerAddress.sun_path, sizeof(innerAddress.sun_path),
		"%s/hide/sock2", sBase);
	cexpect(call(bind(inner, (struct sockaddr*)&innerAddress,
		sizeof(innerAddress))), 0, "bind inside");
	struct stat st;
	cexpect(call(lstat(P("cover/inner/sock2"), &st)) == 0
		&& S_ISSOCK(st.st_mode), 1, "bound in the mounted directory");
	listen(inner, 4);
	int client2 = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	cexpect(call(connect(client2, (struct sockaddr*)&innerAddress,
		sizeof(innerAddress))), 0, "connect inside");
	// inotify
	int notify = inotify_init1(IN_CLOEXEC);
	cexpect(call(inotify_add_watch(notify, P("hide/x"), IN_ALL_EVENTS)),
		-ENOENT, "inotify");
	cexpect(call(inotify_add_watch(notify, P("hide"), IN_ALL_EVENTS)) >= 0,
		1, "inotify inside");
	// openat2()
	int base = open(sBase, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(openat2_(base, "hide/x", O_RDONLY, 0), -ENOENT, "openat2");
	cexpect(openat2_(base, "../etc", O_RDONLY, RESOLVE_BENEATH), -EXDEV,
		"RESOLVE_BENEATH ..");
	cexpect(openat2_(base, "/etc", O_RDONLY, RESOLVE_BENEATH), -EXDEV,
		"RESOLVE_BENEATH /");
	cexpect(close_result(openat2_(base, "/src/f", O_RDONLY,
		RESOLVE_IN_ROOT)), 0, "RESOLVE_IN_ROOT /");
	cexpect(close_result(openat2_(base, "../../src/f", O_RDONLY,
		RESOLVE_IN_ROOT)), 0, "RESOLVE_IN_ROOT ..");
	cexpect(openat2_(base, "l_rel", O_RDONLY, RESOLVE_NO_SYMLINKS), -ELOOP,
		"RESOLVE_NO_SYMLINKS");
	cexpect(openat2_(base, "hide", O_RDONLY, RESOLVE_NO_XDEV), -EXDEV,
		"RESOLVE_NO_XDEV");
	cexpect(openat2_(AT_FDCWD, "/proc/self/fd/0", O_RDONLY,
		RESOLVE_NO_MAGICLINKS), -ELOOP, "RESOLVE_NO_MAGICLINKS");
	cexpect(openat2_(base, "src/f", O_RDONLY | 0x80000000ULL << 1, 0),
		-EINVAL, "openat2 unknown flag");
	// open_by_handle_at()
	char handle[128];
	memset(handle, 0, sizeof(handle));
	*(unsigned int*)handle = 8;
	cexpect(call(syscall(SYS_open_by_handle_at, base, handle, O_RDONLY)),
		-EPERM, "open_by_handle_at");
	// /dev: from the table only
	cexpect(close_result(call(open("/dev/null", O_RDONLY | O_CLOEXEC))), 0,
		"/dev/null before");
	cexpect(bind_mount(P("empty"), "/dev", 0), 0, "bind over /dev");
	cexpect(call(open("/dev/null", O_RDONLY | O_CLOEXEC)), -ENOENT,
		"/dev/null after");
	cexpect(call(access("/dev/pts", F_OK)), -ENOENT, "/dev/pts after");
}


// #pragma mark - Haiku's tree (Renguin-only)


static void
haiku_inside(void)
{
	// before: Haiku-only names and the /boot links resolve in the first
	// table (path.cpp's fall-through)
	int sawSystem = access("/system", F_OK) == 0;
	cexpect(enter_namespace(), 0, "enter");
	// the copy of the first table keeps Haiku's /boot, /dev and /proc
	cexpect(call(access("/boot/system", F_OK)), 0, "/boot in the copy");
	cexpect(call(access("/proc/self/status", F_OK)), 0, "/proc in the copy");
	// a Haiku-only top-level name has no mount: no fall-through
	if (sawSystem)
		cexpect(call(access("/system", F_OK)), -ENOENT, "/system");
	cexpect(call(access("/packages", F_OK)), -ENOENT, "/packages");
	cexpect(bind_mount(P("empty"), "/boot", 0), 0, "bind over /boot");
	// links into /boot/system/ and /boot/home/ go through the table now
	if (readlink("/etc/resolv.conf", (char[8]){0}, 8) > 0)
		cexpect(call(access("/etc/resolv.conf", F_OK)), -ENOENT, "resolv.conf");
	// Haiku's /tmp (a link into /boot) is gone too
	cexpect(call(access(P("src/f"), F_OK)), -ENOENT, "/tmp");
}


// #pragma mark - race


static volatile int sStop;


static void*
swapper(void* data)
{
	(void)data;
	// "real" is a directory, then a link to the hidden directory, again
	// and again
	while (!sStop) {
		rename(P("race/real"), P("race/tmp"));
		rename(P("race/link"), P("race/real"));
		rename(P("race/real"), P("race/link"));
		rename(P("race/tmp"), P("race/real"));
	}
	return NULL;
}


static void
race_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("cover/inner"), P("hide"), 0), 0, "bind");
	pthread_t thread;
	sStop = 0;
	pthread_create(&thread, NULL, swapper, NULL);
	int hidden = 0, visible = 0, missing = 0;
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		for (int i = 0; i < 200; i++) {
			const char* text = read_file(P("race/real/x"));
			if (strcmp(text, "hidden") == 0)
				hidden++;
			else if (strcmp(text, "visible") == 0)
				visible++;
			else
				missing++;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 2);
	sStop = 1;
	pthread_join(thread, NULL);
	cexpect(hidden, 0, "opened the hidden file");
	cexpect(visible > 0, 1, "opened the visible one");
	(void)missing;
}


// #pragma mark - locked


static void
locked_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	// the copied mounts are locked (the namespace is owned by a new user
	// namespace)
	cexpect(call(umount2("/proc", 0)), -EINVAL, "umount locked /proc");
	cexpect(call(umount2("/proc", MNT_DETACH)), -EINVAL,
		"umount locked /proc, detach");
	// one's own: unlocked
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind");
	cexpect(call(umount2(P("target"), 0)), 0, "umount own");
	cexpect(strcmp(read_file(P("target/orig")), "target"), 0, "uncovered");
	cexpect(call(umount2(P("target"), 0)), -EINVAL, "umount not a mount");
	// with a mount on it: EBUSY without MNT_DETACH
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind again");
	cexpect(bind_mount(P("empty"), P("target/sub"), 0), 0, "bind on it");
	cexpect(call(umount2(P("target"), 0)), -EBUSY, "umount busy");
	cexpect(call(umount2(P("target/sub"), 0)), 0, "umount inner");

	// flags, locked by a second user namespace
	cexpect(bind_mount(P("ro"), P("mnt"), 0), 0, "bind ro");
	cexpect(remount(P("mnt"), MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC),
		0, "remount ro,nosuid,nodev,noexec");
	cexpect(call(unshare(CLONE_NEWUSER | CLONE_NEWNS)), 0, "unshare again");
	cexpect(write_proc("/proc/self/uid_map", "0 0 1"), 0, "uid_map 2");
	cexpect(write_proc("/proc/self/setgroups", "deny"), 0, "setgroups 2");
	cexpect(write_proc("/proc/self/gid_map", "0 0 1"), 0, "gid_map 2");
	cexpect(remount(P("mnt"), 0), -EPERM, "clear all locked");
	cexpect(remount(P("mnt"), MS_NOSUID | MS_NODEV | MS_NOEXEC), -EPERM,
		"clear ro");
	cexpect(remount(P("mnt"), MS_RDONLY | MS_NODEV | MS_NOEXEC), -EPERM,
		"clear nosuid");
	cexpect(remount(P("mnt"), MS_RDONLY | MS_NOSUID | MS_NOEXEC), -EPERM,
		"clear nodev");
	cexpect(remount(P("mnt"), MS_RDONLY | MS_NOSUID | MS_NODEV), -EPERM,
		"clear noexec");
	cexpect(remount(P("mnt"), MS_RDONLY | MS_NOSUID | MS_NODEV | MS_NOEXEC),
		0, "keep them");
	cexpect(call(umount2(P("mnt"), 0)), -EINVAL, "umount locked");
	cexpect(call(umount2(P("mnt"), MNT_DETACH)), -EINVAL,
		"umount locked, detach");
	// a bind of the tree holding it shows what it covers: refused
	cexpect(bind_mount(sBase, P("target2"), 0), -EINVAL, "bind with locked below");
	cexpect(bind_mount(sBase, P("target2"), MS_REC), 0, "rbind");
	char inside[512];
	snprintf(inside, sizeof(inside), "%s/target2/mnt/f", sBase);
	cexpect(call(open(inside, O_WRONLY)), -EROFS, "rbind keeps ro");
	// a bind of the locked read-only mount is read-only with the lock
	cexpect(bind_mount(P("mnt"), P("mnt2"), 0), 0, "bind of locked");
	cexpect(remount(P("mnt2"), 0), -EPERM, "its ro is locked");
	cexpect(call(umount2(P("mnt2"), 0)), 0, "but it unmounts");
}


// #pragma mark - mountinfo, statfs


static void
mountinfo_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind");
	cexpect(remount_keep(P("target"), MS_RDONLY), 0, "remount ro");
	char options[256];
	int parent = -1, id = -1;
	cexpect(mountinfo_has(P("target"), options, sizeof(options), &parent,
		&id), 1, "mountinfo line");
	cexpect(strncmp(options, "ro", 2) == 0 && (options[2] == ','
		|| options[2] == '\0'), 1, "mountinfo ro");
	cexpect(mountinfo_has_id(parent), 1, "parent is listed");
	struct statx sx;
	memset(&sx, 0, sizeof(sx));
	cexpect(call(statx(AT_FDCWD, P("target/f"), 0, STATX_MNT_ID, &sx)), 0,
		"statx");
	cexpect((sx.stx_mask & STATX_MNT_ID) != 0 && (int)sx.stx_mnt_id == id,
		1, "statx mount ID");
	FILE* mounts = setmntent("/proc/self/mounts", "re");
	int found = 0;
	struct mntent* entry;
	while (mounts != NULL && (entry = getmntent(mounts)) != NULL) {
		if (strcmp(entry->mnt_dir, P("target")) == 0)
			found = hasmntopt(entry, "ro") != NULL ? 1 : 2;
	}
	if (mounts != NULL)
		endmntent(mounts);
	cexpect(found, 1, "getmntent ro");
	struct statvfs vfs;
	cexpect(call(statvfs(P("target"), &vfs)), 0, "statvfs");
	cexpect((vfs.f_flag & ST_RDONLY) != 0, 1, "statvfs ST_RDONLY");
	struct statfs fs;
	cexpect(call(statfs(P("target/f"), &fs)), 0, "statfs");
	cexpect((fs.f_flags & ST_RDONLY) != 0, 1, "statfs ST_RDONLY");
	int fd = open(P("target/f"), O_RDONLY | O_CLOEXEC);
	cexpect(call(fstatfs(fd, &fs)), 0, "fstatfs");
	cexpect((fs.f_flags & ST_RDONLY) != 0, 1, "fstatfs ST_RDONLY");
	close(fd);
	cexpect(call(statfs(P("src/f"), &fs)), 0, "statfs source");
	cexpect((fs.f_flags & ST_RDONLY) == 0, 1, "source not ST_RDONLY");
	char byte = 1;
	write(sPipe[1], &byte, 1);
	read(sPipe[0], &byte, 1);
}


// #pragma mark - fork, exec, clone, setns


static void
forkexec_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind");
	// exec: the new program checks the bind
	pid_t pid = fork();
	if (pid == 0) {
		char* argv[] = { (char*)sSelf, "--probe", (char*)P("target/f"), "src",
			NULL };
		execv(sSelf, argv);
		_exit(99);
	}
	int status;
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0, "exec keeps");
	// "#!" with a visible interpreter runs
	char script[512], line[512];
	snprintf(script, sizeof(script), "%s/run.sh", sBase);
	snprintf(line, sizeof(line), "#!%s --exit42\n", sSelf);
	write_file(script, line);
	chmod(script, 0755);
	pid = fork();
	if (pid == 0) {
		char* argv[] = { script, NULL };
		execv(script, argv);
		_exit(99);
	}
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 42, "#! runs");
	// clone(CLONE_NEWNS): a copy; the child's mounts stay its own
	pid = syscall(SYS_clone, CLONE_NEWNS | SIGCHLD, 0, 0, 0, 0);
	if (pid == 0) {
		int ok = strcmp(read_file(P("target/f")), "src") == 0
			&& mount(P("empty"), P("target2"), NULL, MS_BIND, NULL) == 0;
		_exit(ok ? 0 : 1);
	}
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0, "clone copy");
	cexpect(mountinfo_has(P("target2"), NULL, 0, NULL, NULL), 0,
		"child's mount not here");
	// setns() into a child's namespace
	int toChild[2], fromChild[2];
	pipe(toChild);
	pipe(fromChild);
	pid = fork();
	if (pid == 0) {
		char byte = 0;
		if (unshare(CLONE_NEWNS) == 0
			&& mount(P("empty"), P("src/sub"), NULL, MS_BIND, NULL) == 0) {
			byte = 1;
		}
		write(fromChild[1], &byte, 1);
		read(toChild[0], &byte, 1);
		_exit(0);
	}
	char byte = 0;
	read(fromChild[0], &byte, 1);
	cexpect(byte, 1, "child's own namespace");
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/mnt", (int)pid);
	int nsfd = open(path, O_RDONLY | O_CLOEXEC);
	cexpect(nsfd >= 0, 1, "open ns/mnt");
	cexpect(call(setns(nsfd, CLONE_NEWUSER)), -EINVAL, "setns wrong type");
	cexpect(call(access(P("src/sub/g"), F_OK)), 0, "before setns");
	cexpect(call(setns(nsfd, CLONE_NEWNS)), 0, "setns");
	cexpect(call(access(P("src/sub/g"), F_OK)), -ENOENT, "after setns");
	cexpect(getcwd(path, sizeof(path)) != NULL && strcmp(path, "/") == 0, 1,
		"setns: cwd at the root");
	write(toChild[1], &byte, 1);
	waitpid(pid, &status, 0);
}


// #pragma mark - memfd (Renguin-only)


static const char* const kSharedMemory[] = {
	"/var/shared_memory", "/boot/system/var/shared_memory", NULL
};


static void
memfd_scanner(int readyFd, int stopFd)
{
	// another team: look for the files and open them
	int opened = 0;
	char byte = 1;
	write(readyFd, &byte, 1);
	fcntl(stopFd, F_SETFL, O_NONBLOCK);
	while (read(stopFd, &byte, 1) != 1) {
		for (int i = 0; kSharedMemory[i] != NULL; i++) {
			DIR* dir = opendir(kSharedMemory[i]);
			if (dir == NULL)
				continue;
			struct dirent* entry;
			while ((entry = readdir(dir)) != NULL) {
				if (strstr(entry->d_name, "memfd") == NULL)
					continue;
				int fd = openat(dirfd(dir), entry->d_name, O_RDWR | O_CLOEXEC);
				if (fd >= 0) {
					opened++;
					close(fd);
				}
			}
			closedir(dir);
		}
	}
	_exit(opened > 255 ? 255 : opened);
}


static void
memfd_part(void)
{
	int ready[2], stop[2];
	pipe(ready);
	pipe(stop);
	pid_t scanner = fork();
	if (scanner == 0)
		memfd_scanner(ready[1], stop[0]);
	char byte;
	read(ready[0], &byte, 1);
	for (int i = 0; i < 3000; i++) {
		int fd = memfd_create("rg-race", MFD_CLOEXEC);
		if (fd >= 0)
			close(fd);
	}
	write(stop[1], &byte, 1);
	int status;
	waitpid(scanner, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"memfd files another team opened");

	// still a memfd
	int fd = memfd_create("rg-check", MFD_CLOEXEC | MFD_ALLOW_SEALING);
	cexpect(fd >= 0, 1, "memfd_create");
	struct stat st;
	cexpect(call(fstat(fd, &st)) == 0 && st.st_nlink == 0, 1, "no name");
	cexpect(call(write(fd, "memfd", 5)), 5, "write");
	cexpect(call(ftruncate(fd, 4096)), 0, "ftruncate");
	char* map = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	cexpect(map != MAP_FAILED && memcmp(map, "memfd", 5) == 0, 1, "mmap");
	if (map != MAP_FAILED)
		munmap(map, 4096);
	cexpect(call(fcntl(fd, F_ADD_SEALS, F_SEAL_WRITE)), 0, "seal");
	cexpect(call(pwrite(fd, "x", 1, 0)), -EPERM, "sealed write");
	char link[128];
	char path[64];
	snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
	ssize_t length = readlink(path, link, sizeof(link) - 1);
	cexpect(length > 0, 1, "fd link");
	close(fd);
}


// #pragma mark - procdir


static void
procdir_part(void)
{
	int fds[32];
	int opened = 0;
	for (int i = 0; i < 32; i++) {
		fds[i] = open(i % 2 == 0 ? "/proc" : "/proc/self",
			O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (fds[i] >= 0)
			opened++;
	}
	cexpect(opened, 32, "32 open /proc directories");
	for (int i = 0; i < 32; i++) {
		if (fds[i] < 0)
			continue;
		char buffer[4096];
		long bytes = syscall(SYS_getdents64, fds[i], buffer, sizeof(buffer));
		if (bytes <= 0) {
			cexpect(bytes, 1, "getdents64");
			break;
		}
		struct stat st;
		cexpect(call(fstat(fds[i], &st)) == 0 && S_ISDIR(st.st_mode), 1,
			"fstat");
	}
	for (int i = 0; i < 32; i++) {
		if (fds[i] >= 0)
			close(fds[i]);
	}
	// relative to one
	int self = open("/proc/self", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(close_result(call(openat(self, "status", O_RDONLY | O_CLOEXEC))),
		0, "openat(status)");
	// positions: dup() shares one, a second open has its own
	int dup1 = dup(self);
	int second = open("/proc/self", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	char buffer[64];
	long first = syscall(SYS_getdents64, self, buffer, sizeof(buffer));
	cexpect(first > 0, 1, "first entry");
	cexpect(call(lseek(dup1, 0, SEEK_CUR)) > 0, 1, "dup shares position");
	cexpect(call(lseek(second, 0, SEEK_CUR)), 0, "second open's own");
	close(self);
	close(dup1);
	close(second);
	// no placeholder directory anywhere a team could reach
	cexpect(call(access("/tmp/.renguin-proc-dir", F_OK)), -ENOENT,
		"no placeholder");
}


// #pragma mark - security review of R3a: start mounts, dirfd flags


static volatile int sCacheStop;
static int sCacheOtherFd = -1;


static void*
cache_walker(void* data)
{
	(void)data;
	// walks from another directory, in a writable mount, again and again:
	// each one may fill the team's cache of a start directory's mount
	while (!sCacheStop) {
		int fd = openat(sCacheOtherFd, "f", O_RDONLY | O_CLOEXEC);
		if (fd >= 0)
			close(fd);
	}
	return NULL;
}


static void
cache_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("ro"), P("mnt"), 0), 0, "bind");
	cexpect(remount_keep(P("mnt"), MS_RDONLY), 0, "remount ro");
	// a descriptor opened through the read-only bind
	int dir = open(P("mnt/sub"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(dir >= 0, 1, "open through ro");

	// 1. two threads: the start mount of one directory must never be taken
	// for another's (the cache's fields were read one by one)
	sCacheOtherFd = open(P("src"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	sCacheStop = 0;
	pthread_t thread;
	pthread_create(&thread, NULL, cache_walker, NULL);
	int written = 0, refused = 0, other = 0;
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		for (int i = 0; i < 100; i++) {
			int fd = openat(dir, "g", O_WRONLY | O_CLOEXEC);
			if (fd >= 0) {
				written++;
				close(fd);
			} else if (errno == EROFS)
				refused++;
			else
				other++;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 3);
	sCacheStop = 1;
	pthread_join(thread, NULL);
	cexpect(written, 0, "ro write while another thread walks");
	cexpect(refused > 0 && other == 0, 1, "every one EROFS");

	// 2. a writable bind of the same directory, whose root is nearer: the
	// descriptor still has the read-only mount it was opened through
	cexpect(bind_mount(P("ro/sub"), P("mnt2"), 0), 0, "rw bind of sub");
	cexpect(close_result(call(open(P("mnt2/g"), O_WRONLY | O_CLOEXEC))), 0,
		"writable through the rw bind");
	cexpect(call(openat(dir, "g", O_WRONLY | O_CLOEXEC)), -EROFS,
		"dirfd keeps ro");
	cexpect(call(openat(dir, "new", O_WRONLY | O_CREAT | O_CLOEXEC, 0644)),
		-EROFS, "dirfd O_CREAT keeps ro");
	cexpect(call(mkdirat(dir, "d", 0755)), -EROFS, "mkdirat keeps ro");
	cexpect(call(faccessat(dir, "g", W_OK, 0)), -EROFS, "faccessat W_OK");
	cexpect(call(fchmodat(dir, "g", 0600, 0)), -EROFS, "fchmodat");
	cexpect(call(unlinkat(dir, "g", 0)), -EROFS, "unlinkat");
	cexpect(close_result(call(openat(dir, "g", O_RDONLY | O_CLOEXEC))), 0,
		"dirfd reads");
	// the working directory too: fchdir() and chdir() through the ro bind
	cexpect(call(fchdir(dir)), 0, "fchdir");
	cexpect(call(open("g", O_WRONLY | O_CLOEXEC)), -EROFS, "fchdir keeps ro");
	cexpect(call(chdir(P("mnt/sub"))), 0, "chdir");
	cexpect(call(open("g", O_WRONLY | O_CLOEXEC)), -EROFS, "chdir keeps ro");
	cexpect(call(chdir(P("mnt2"))), 0, "chdir rw");
	cexpect(close_result(call(open("g", O_WRONLY | O_CLOEXEC))), 0,
		"chdir rw writes");
	cexpect(call(chdir("/")), 0, "chdir /");
	close(dir);
	close(sCacheOtherFd);
}


// #pragma mark - RESOLVE_BENEATH and RESOLVE_IN_ROOT after ".."


static volatile int sMoverStop;


static void*
mover(void* data)
{
	(void)data;
	// bn/root/d1 moves out from under the start and back, again and again
	while (!sMoverStop) {
		rename(P("bn/root/d1"), P("bn/out/d1"));
		rename(P("bn/out/d1"), P("bn/root/d1"));
	}
	return NULL;
}


static void
beneath_race(const char* where)
{
	int root = open(P("bn/root"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	sMoverStop = 0;
	pthread_t thread;
	pthread_create(&thread, NULL, mover, NULL);
	int escapedBeneath = 0, escapedInRoot = 0, bad = 0, attempts = 0;
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		for (int i = 0; i < 50; i++) {
			attempts++;
			long fd = openat2_(root, "d1/d2/../../../secret",
				O_RDONLY | O_CLOEXEC, RESOLVE_BENEATH);
			if (fd >= 0) {
				escapedBeneath++;
				close((int)fd);
			} else if (fd != -EXDEV && fd != -EAGAIN && fd != -ENOENT)
				bad++;
			fd = openat2_(root, "d1/d2/../../../secret",
				O_RDONLY | O_CLOEXEC, RESOLVE_IN_ROOT);
			if (fd >= 0) {
				char text[16] = "";
				if (read((int)fd, text, sizeof(text) - 1) < 0)
					text[0] = '\0';
				close((int)fd);
				if (strncmp(text, "outside", 7) == 0)
					escapedInRoot++;
			} else if (fd != -EAGAIN && fd != -ENOENT)
				bad++;
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 3);
	sMoverStop = 1;
	pthread_join(thread, NULL);
	rename(P("bn/out/d1"), P("bn/root/d1"));
	char what[96];
	snprintf(what, sizeof(what), "%s: RESOLVE_BENEATH left the start", where);
	cexpect(escapedBeneath, 0, what);
	snprintf(what, sizeof(what), "%s: RESOLVE_IN_ROOT left the start", where);
	cexpect(escapedInRoot, 0, what);
	snprintf(what, sizeof(what), "%s: other errors", where);
	cexpect(bad, 0, what);
	close(root);
}


static void
beneath_inside(void)
{
	// without the race: ".." at the start
	int root = open(P("bn/root"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(openat2_(root, "d1/d2/../../../secret", O_RDONLY, RESOLVE_BENEATH),
		-EXDEV, "BENEATH .. at the start");
	long fd = openat2_(root, "d1/d2/../../../secret", O_RDONLY,
		RESOLVE_IN_ROOT);
	char text[16] = "";
	if (fd >= 0) {
		if (read((int)fd, text, sizeof(text) - 1) < 0)
			text[0] = '\0';
		close((int)fd);
	}
	cexpect(strncmp(text, "inside", 6), 0, "IN_ROOT .. stays at the start");
	close(root);
	// a /proc directory as the start
	int self = open("/proc/self", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(openat2_(self, "../self/status", O_RDONLY, RESOLVE_BENEATH),
		-EXDEV, "BENEATH .. at a /proc start");
	cexpect(close_result(openat2_(self, "../status", O_RDONLY,
		RESOLVE_IN_ROOT)), 0, "IN_ROOT .. at a /proc start stays");
	close(self);

	// a rename moves the walk's directory out from under the start: in a
	// namespace (a fresh child: unshare() needs a single thread), then in
	// the first table
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(enter_namespace(), 0, "enter");
		beneath_race("namespace");
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status;
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"in a namespace");
	beneath_race("first table");
}



/*!	The race behind beneath's rare "other errors": while one thread renames
	a directory back and forth, lookups of its name in the directory it
	leaves and re-enters must fail only with ENOENT (a scoped walk through
	it only with EXDEV, EAGAIN or ENOENT). Haiku's entry cache updated an
	existing entry's node and "missing" flag one after the other under a
	read lock, so a lookup at the same time could take a missing entry's -1
	for a node: get_vnode(-1), B_ERROR from BFS, EINVAL here.
*/
static volatile int sLookupStop;
static volatile int sLookupBad;
static volatile long sLookupBadValue;
static int sLookupRoot;
static const int kLookupReaders = 8;
	// more threads than processors: a reader preempted inside the
	// cache lookup is what the race needs


static void*
lookup_reader(void* data)
{
	(void)data;
	while (!sLookupStop) {
		struct stat st;
		if (fstatat(sLookupRoot, "d1", &st, AT_SYMLINK_NOFOLLOW) != 0
			&& errno != ENOENT) {
			sLookupBadValue = -errno;
			sLookupBad++;
		}
		long fd = openat2_(sLookupRoot, "d1/d2/../../../secret",
			O_RDONLY | O_CLOEXEC, RESOLVE_BENEATH);
		if (fd >= 0)
			close((int)fd);
		else if (fd != -EXDEV && fd != -EAGAIN && fd != -ENOENT) {
			sLookupBadValue = fd;
			sLookupBad++;
		}
	}
	return NULL;
}


static void
lookup_race(void)
{
	sLookupRoot = open(P("bn/root"), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	cexpect(sLookupRoot >= 0, 1, "open bn/root");
	sMoverStop = 0;
	sLookupStop = 0;
	sLookupBad = 0;
	pthread_t moverThread, readers[kLookupReaders];
	pthread_create(&moverThread, NULL, mover, NULL);
	for (int i = 0; i < kLookupReaders; i++)
		pthread_create(&readers[i], NULL, lookup_reader, NULL);
	struct timespec start, now;
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		usleep(100000);
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 20 && sLookupBad == 0);
	sLookupStop = 1;
	for (int i = 0; i < kLookupReaders; i++)
		pthread_join(readers[i], NULL);
	sMoverStop = 1;
	pthread_join(moverThread, NULL);
	rename(P("bn/out/d1"), P("bn/root/d1"));
	char what[96];
	snprintf(what, sizeof(what), "lookups while a directory is renamed "
		"failed other than ENOENT (last %ld)", sLookupBadValue);
	cexpect(sLookupBad, 0, what);
	close(sLookupRoot);
}


static void
lookup_race_inside(void)
{
	// in a mount namespace, as beneath's failures were: the renames walk
	// their names too (the destination's lookup leaves a missing entry
	// that the rename then fills in)
	fflush(stdout);
	pid_t pid = fork();
	if (pid == 0) {
		sChildFailures = 0;
		cexpect(enter_namespace(), 0, "enter");
		lookup_race();
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	int status;
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"in a namespace");
}

// #pragma mark - /proc exe, cwd, root inside a namespace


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


/*!	"--proclinks <program>": run from a bind that exists only in the
	namespace (its host path names another file or nothing). Exit 0 when
	every check passes; failures on standard output.
*/
static int
proclinks_probe(const char* program)
{
	sPart = "proclinks";
	sChildFailures = 0;
	// the link itself, without following it
	cexpect(call(faccessat(AT_FDCWD, "/proc/self/exe", F_OK,
		AT_SYMLINK_NOFOLLOW)), 0, "faccessat exe NOFOLLOW");
	// O_CREAT | O_EXCL: the link exists
	cexpect(call(open("/proc/self/exe", O_CREAT | O_EXCL | O_RDONLY
		| O_CLOEXEC, 0644)), -EEXIST, "exe O_CREAT|O_EXCL");
	cexpect(call(open("/proc/self/root", O_CREAT | O_EXCL | O_RDONLY
		| O_CLOEXEC, 0644)), -EEXIST, "root O_CREAT|O_EXCL");
	cexpect(call(open("/proc/self/cwd", O_CREAT | O_EXCL | O_RDONLY
		| O_CLOEXEC, 0644)), -EEXIST, "cwd O_CREAT|O_EXCL");
	// following it: the program the team runs, by its node
	struct stat a, b;
	int fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
	cexpect(fd >= 0 && fstat(fd, &a) == 0 && stat(program, &b) == 0
		&& a.st_ino == b.st_ino && a.st_dev == b.st_dev, 1, "exe is it");
	if (fd >= 0)
		close(fd);
	cexpect(call(stat("/proc/self/exe", &a)) == 0 && a.st_ino == b.st_ino, 1,
		"stat exe");
	cexpect(call(access("/proc/self/exe", X_OK)), 0, "access exe X_OK");
	// the file goes: /proc/self/exe still opens it (Linux's exe_file)
	cexpect(call(unlink(program)), 0, "unlink the program");
	fd = open("/proc/self/exe", O_RDONLY | O_CLOEXEC);
	char magic[4] = "";
	cexpect(fd >= 0 && read(fd, magic, 4) == 4
		&& memcmp(magic, "\177ELF", 4) == 0, 1, "exe after unlink");
	if (fd >= 0)
		close(fd);
	return sChildFailures > 0 ? 1 : 0;
}


static void
proclinks_inside(void)
{
	pid_t parent = getppid();
	copy_file(sSelf, P("src/prog"));
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind");
	char path[64], link[512];
	// another team's links: Renguin-only EACCES until R7 (section 4.3);
	// Linux allows the same user
	snprintf(path, sizeof(path), "/proc/%d/root", (int)parent);
	cexpect(call(open(path, O_CREAT | O_EXCL | O_RDONLY | O_CLOEXEC, 0644)),
		-EEXIST, "other's root O_CREAT|O_EXCL");
	cexpect(call(faccessat(AT_FDCWD, path, F_OK, AT_SYMLINK_NOFOLLOW)), 0,
		"other's root NOFOLLOW");
	if (!sHost) {
		cexpect(call(readlink(path, link, sizeof(link))), -EACCES,
			"readlink other's root (Renguin)");
		snprintf(path, sizeof(path), "/proc/%d/exe", (int)parent);
		cexpect(call(readlink(path, link, sizeof(link))), -EACCES,
			"readlink other's exe (Renguin)");
		cexpect(call(open(path, O_RDONLY | O_CLOEXEC)), -EACCES,
			"open other's exe (Renguin)");
		cexpect(call(access(path, F_OK)), -EACCES,
			"access other's exe (Renguin)");
		snprintf(path, sizeof(path), "/proc/%d/cwd", (int)parent);
		cexpect(call(readlink(path, link, sizeof(link))), -EACCES,
			"readlink other's cwd (Renguin)");
	}
	// the team's own, from a program that exists only in the namespace
	pid_t pid = fork();
	if (pid == 0) {
		char* argv[] = { (char*)P("target/prog"), "--proclinks",
			(char*)P("target/prog"), NULL };
		execv(argv[0], argv);
		_exit(99);
	}
	int status;
	waitpid(pid, &status, 0);
	cexpect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0,
		"own links (probe)");
}


// #pragma mark - mount points: EBUSY


static void
busy_inside(void)
{
	cexpect(enter_namespace(), 0, "enter");
	cexpect(bind_mount(P("src"), P("target"), 0), 0, "bind");
	// mounts on directories of the bind; their mount points are
	// src/sub and src/emptysub, reached here through the root mount
	cexpect(bind_mount(P("empty"), P("target/sub"), 0), 0, "bind on sub");
	cexpect(bind_mount(P("empty"), P("target/emptysub"), 0), 0,
		"bind on emptysub");
	long result = call(rename(P("src/sub"), P("src/sub2")));
	cexpect(result, -EBUSY, "rename a mount point (other path)");
	if (result == 0)
		rename(P("src/sub2"), P("src/sub"));
	result = call(rmdir(P("src/emptysub")));
	cexpect(result, -EBUSY, "rmdir a mount point (other path)");
	if (result == 0)
		mkdir(P("src/emptysub"), 0755);
}


// #pragma mark - limits (Renguin-only)


static void
limits_inside(void)
{
	// mount namespaces one user namespace may own (1024 with its own),
	// each kept alive by a descriptor of /proc/self/ns/mnt
	// (the hard limit stays: Haiku accepts only its own maximum there)
	struct rlimit limit;
	cexpect(call(getrlimit(RLIMIT_NOFILE, &limit)), 0, "getrlimit");
	limit.rlim_cur = limit.rlim_max < 4096 ? limit.rlim_max : 4096;
	cexpect(call(setrlimit(RLIMIT_NOFILE, &limit)), 0, "setrlimit");
	cexpect(enter_namespace(), 0, "enter");
	int made = 1;
	long result = 0;
	while (made < 1100) {
		int fd = open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			result = -errno;
			break;
		}
		result = call(unshare(CLONE_NEWNS));
		if (result != 0)
			break;
		made++;
	}
	cexpect(result, -ENOSPC, "past the limit");
	cexpect(made, 1024, "namespaces of one user namespace");
}


// #pragma mark - main


static void
run_part(const char* part, void (*function)(void))
{
	begin_part(part);
	in_child(function);
	end_part();
}


static void
bind_part(void)
{
	pipe(sPipe);
	int toChild[2], fromChild[2];
	pipe(toChild);
	pipe(fromChild);
	pid_t pid = fork();
	if (pid == 0) {
		sPipe[0] = toChild[0];
		sPipe[1] = fromChild[1];
		sChildFailures = 0;
		bind_inside();
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	char byte = 0;
	read(fromChild[0], &byte, 1);
	// outside: nothing changed while the child's bind exists
	expect(strcmp(read_file(P("target/orig")), "target"), 0, "outside orig");
	expect(call(access(P("target/f"), F_OK)), -ENOENT, "outside no f");
	expect(mountinfo_has(P("target"), NULL, 0, NULL, NULL), 0,
		"outside mountinfo");
	write(toChild[1], &byte, 1);
	int status;
	waitpid(pid, &status, 0);
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0, "child");
}


static void
mountinfo_part(void)
{
	int toChild[2], fromChild[2];
	pipe(toChild);
	pipe(fromChild);
	pid_t pid = fork();
	if (pid == 0) {
		sPipe[0] = toChild[0];
		sPipe[1] = fromChild[1];
		sChildFailures = 0;
		mountinfo_inside();
		_exit(sChildFailures > 0 ? 1 : 0);
	}
	char byte = 0;
	read(fromChild[0], &byte, 1);
	expect(mountinfo_has(P("target"), NULL, 0, NULL, NULL), 0,
		"outside mountinfo");
	FILE* mounts = setmntent("/proc/self/mounts", "re");
	struct mntent* entry;
	int found = 0;
	while (mounts != NULL && (entry = getmntent(mounts)) != NULL) {
		if (strcmp(entry->mnt_dir, P("target")) == 0)
			found = 1;
	}
	if (mounts != NULL)
		endmntent(mounts);
	expect(found, 0, "outside mounts");
	write(toChild[1], &byte, 1);
	int status;
	waitpid(pid, &status, 0);
	expect(WIFEXITED(status) ? WEXITSTATUS(status) : -1, 0, "child");
}


static const char* sOnly;		// "--only <part>": that part alone


static bool
wanted(const char* part)
{
	return sOnly == NULL || strcmp(sOnly, part) == 0;
}


int
main(int argc, char** argv)
{
	sSelf = argv[0];
	if (argc >= 2 && strcmp(argv[1], "--exit42") == 0)
		return 42;
	if (argc >= 4 && strcmp(argv[1], "--probe") == 0)
		return strcmp(read_file(argv[2]), argv[3]) == 0 ? 0 : 1;
	if (argc >= 3 && strcmp(argv[1], "--proclinks") == 0)
		return proclinks_probe(argv[2]);
	sHost = argc >= 2 && strcmp(argv[1], "--host") == 0;
	for (int i = 1; i + 1 < argc; i++) {
		if (strcmp(argv[i], "--only") == 0)
			sOnly = argv[i + 1];
	}
	setvbuf(stdout, NULL, _IOLBF, 0);

	if (make_tree() != 0) {
		printf("FAIL tree\n");
		return 1;
	}

	if (wanted("unshare")) {
		begin_part("unshare");
		in_child(unshare_first);
		if (!sHost)
			in_child(unshare_thread);
		end_part();
	}
	if (wanted("bind")) {
		begin_part("bind");
		bind_part();
		end_part();
	}
	if (wanted("rdonly"))
		run_part("rdonly", rdonly_inside);
	if (wanted("routes"))
		run_part("routes", routes_inside);
	if (wanted("haiku")) {
		if (!sHost)
			run_part("haiku", haiku_inside);
		else
			printf("haiku\n");
	}
	if (wanted("race"))
		run_part("race", race_inside);
	if (wanted("locked"))
		run_part("locked", locked_inside);
	if (wanted("mountinfo")) {
		begin_part("mountinfo");
		mountinfo_part();
		end_part();
	}
	if (wanted("forkexec"))
		run_part("forkexec", forkexec_inside);
	if (wanted("memfd")) {
		if (!sHost)
			run_part("memfd", memfd_part);
		else
			printf("memfd\n");
	}
	if (wanted("procdir"))
		run_part("procdir", procdir_part);
	// security review of R3a
	if (wanted("startmount"))
		run_part("startmount", cache_inside);
	if (wanted("beneath"))
		run_part("beneath", beneath_inside);
	if (wanted("lookuprace"))
		run_part("lookuprace", lookup_race_inside);
	if (wanted("proclinks"))
		run_part("proclinks", proclinks_inside);
	if (wanted("busy"))
		run_part("busy", busy_inside);
	if (wanted("limits")) {
		if (!sHost)
			run_part("limits", limits_inside);
		else
			printf("limits\n");
	}

	remove_tree();
	if (sFailures == 0)
		printf("ok\n");
	return sFailures == 0 ? 0 : 1;
}
