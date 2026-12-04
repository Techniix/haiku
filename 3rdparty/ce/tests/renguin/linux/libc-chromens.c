/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * Chromium's namespace sandbox, step by step (batch 17, R6;
 * docs/design/renguin-security-model.md section 9). Static glibc program.
 * The steps are those of Chromium 158's sandbox/linux/services
 * (namespace_sandbox.cc, namespace_utils.cc, credentials.cc) and
 * content/zygote; the expectations were checked by running this program
 * natively on a Linux host as an unprivileged user (identical output).
 * One line per part, then "ok"; a part that fails prints what failed
 * instead of its name.
 *
 *  share     clone(CLONE_FS) without CLONE_VM: the child's chdir() and
 *            umask() are its parent's too, once the child has made them;
 *            without CLONE_FS they are not
 *  fdinfo    /proc/self/fdinfo/<fd> of a file opened O_RDWR | O_APPEND and
 *            moved to offset 5: "pos:\t5", flags with O_RDWR and O_APPEND
 *            (and O_CLOEXEC from the descriptor), and the directory lists
 *            the descriptor
 *  zygote    the browser's clone(CLONE_NEWUSER | CLONE_NEWPID |
 *            CLONE_NEWNET): the child writes "deny" to /proc/self/setgroups
 *            and "0 <uid> 1" to its uid_map and gid_map (Chromium's
 *            pre-exec delegate), then execs this program, which is pid 1,
 *            uid 0 and holds CAP_SYS_ADMIN and CAP_SYS_CHROOT in the new
 *            namespace (they survive the exec as root's)
 *  empty     in it, ChrootToSafeEmptyDir(): a clone(CLONE_FS) child
 *            chroot()s to /proc/self/fdinfo/ and chdir("/")s, then ends;
 *            its parent is left in that root: no /proc (Chromium's
 *            HasFileSystemAccess()), no /etc, no /tmp; nothing can be made
 *            in it; nothing outside is reached through ".."; a /proc
 *            descriptor opened before still reaches /proc
 */

#define _GNU_SOURCE
#include <errno.h>
#include <stdbool.h>
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <linux/capability.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>


static char sStack[64 * 1024] __attribute__((aligned(16)));
static int sProcFd = -1;


static int
fs_child(void* argument)
{
	const char* what = (const char*)argument;
	if (strcmp(what, "share") == 0) {
		if (chdir("/tmp") != 0)
			_exit(10);
		umask(077);
		_exit(0);
	}
	// ChrootToSelfFdinfo()
	if (syscall(SYS_chroot, "/proc/self/fdinfo/") != 0)
		_exit(20 + (errno & 0x3f));
	if (chdir("/") != 0)
		_exit(100 + (errno & 0x3f));
	_exit(0);
}


//! clone(\a flags | SIGCHLD) running fs_child(\a what); its exit status.
static int
run_fs_child(int flags, const char* what)
{
	pid_t pid = clone(fs_child, sStack + sizeof(sStack), flags | SIGCHLD,
		(void*)what);
	if (pid < 0)
		return -1000 - errno;
	int status;
	if (waitpid(pid, &status, 0) != pid)
		return -2000 - errno;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -3000 - WTERMSIG(status);
}


//! Whether the working directory is \a path (by device and inode: Renguin's
//! getcwd() names Haiku's /tmp by its host path).
static bool
cwd_is(const char* path)
{
	struct stat cwd, want;
	return stat(".", &cwd) == 0 && stat(path, &want) == 0
		&& cwd.st_dev == want.st_dev && cwd.st_ino == want.st_ino;
}


static void
part_share()
{
	pid_t pid = fork();
	if (pid == 0) {
		if (chdir("/") != 0)
			_exit(1);
		umask(022);
		int status = run_fs_child(CLONE_FS, "share");
		bool inTmp = cwd_is("/tmp");
		mode_t mask = umask(022);
		if (status != 0 || !inTmp || mask != 077) {
			printf("share: CLONE_FS: child %d, cwd /tmp %d, umask %03o\n",
				status, inTmp, (unsigned)mask);
			_exit(1);
		}
		// without CLONE_FS: the parent keeps its own
		if (chdir("/") != 0)
			_exit(1);
		status = run_fs_child(0, "share");
		bool inRoot = cwd_is("/");
		mask = umask(022);
		if (status != 0 || !inRoot || mask != 022) {
			printf("share: without CLONE_FS: child %d, cwd / %d, umask %03o\n",
				status, inRoot, (unsigned)mask);
			_exit(1);
		}
		printf("share\n");
		_exit(0);
	}
	int status;
	waitpid(pid, &status, 0);
	fflush(stdout);
}


static void
part_fdinfo()
{
	char path[64];
	snprintf(path, sizeof(path), "/tmp/rg-fdinfo-%d", (int)getpid());
	int fd = open(path, O_RDWR | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	unlink(path);
	if (fd < 0 || write(fd, "0123456789", 10) != 10
		|| lseek(fd, 5, SEEK_SET) != 5) {
		printf("fdinfo: setup: %s\n", strerror(errno));
		return;
	}
	char infoPath[64];
	snprintf(infoPath, sizeof(infoPath), "/proc/self/fdinfo/%d", fd);
	char text[512] = "";
	int info = open(infoPath, O_RDONLY);
	ssize_t length = info >= 0 ? read(info, text, sizeof(text) - 1) : -1;
	if (length > 0)
		text[length] = '\0';
	if (info >= 0)
		close(info);
	unsigned flags = 0;
	char* flagsLine = strstr(text, "flags:\t");
	if (flagsLine != NULL)
		flags = strtoul(flagsLine + 7, NULL, 8);
	char name[16];
	snprintf(name, sizeof(name), "%d", fd);
	bool listed = false;
	DIR* directory = opendir("/proc/self/fdinfo");
	struct dirent* entry;
	while (directory != NULL && (entry = readdir(directory)) != NULL)
		listed |= strcmp(entry->d_name, name) == 0;
	if (directory != NULL)
		closedir(directory);
	close(fd);
	if (strncmp(text, "pos:\t5\n", 7) != 0
		|| (flags & O_ACCMODE) != O_RDWR || (flags & O_APPEND) == 0
		|| (flags & O_CLOEXEC) == 0 || !listed) {
		printf("fdinfo: [%s] flags %o, listed %d\n", text, flags, listed);
		return;
	}
	printf("fdinfo\n");
}


static bool
write_file(const char* path, const char* text)
{
	int fd = open(path, O_WRONLY);
	if (fd < 0)
		return false;
	ssize_t written = write(fd, text, strlen(text));
	close(fd);
	return written == (ssize_t)strlen(text);
}


//! The zygote: pid 1 in the new namespaces, after the exec.
static int
inner()
{
	struct __user_cap_header_struct header = { _LINUX_CAPABILITY_VERSION_3, 0 };
	struct __user_cap_data_struct data[2];
	memset(data, 0, sizeof(data));
	syscall(SYS_capget, &header, data);
	bool chrootCap = (data[0].effective & (1u << CAP_SYS_CHROOT)) != 0;
	bool adminCap = (data[0].effective & (1u << CAP_SYS_ADMIN)) != 0;
	if (getpid() != 1 || getuid() != 0 || geteuid() != 0 || !chrootCap
		|| !adminCap) {
		printf("zygote: pid %d, uid %d/%d, CAP_SYS_CHROOT %d, "
			"CAP_SYS_ADMIN %d\n", (int)getpid(), (int)getuid(),
			(int)geteuid(), chrootCap, adminCap);
		return 1;
	}
	printf("zygote\n");
	fflush(stdout);
	sProcFd = open("/proc", O_DIRECTORY | O_RDONLY | O_CLOEXEC);

	int status = run_fs_child(CLONE_FS, "empty");
	if (status != 0) {
		printf("empty: helper %d (20+: chroot errno, 100+: chdir errno)\n",
			status);
		return 1;
	}
	char cwd[256];
	// the zygote's /proc descriptor from before still reaches /proc
	// (Chromium's ProcUtil::HasOpenDirectory(proc_fd))
	bool procFd = sProcFd >= 0 && faccessat(sProcFd, "self/fd/", F_OK, 0) == 0;
	bool proc = access("/proc", F_OK) == 0;
	bool etc = access("/etc", F_OK) == 0;
	bool tmp = access("/tmp/.", F_OK) == 0;
	bool made = mkdir("/x", 0755) == 0 || open("/y", O_CREAT | O_WRONLY,
		0644) >= 0;
	// (Linux: chdir("..") of the dead directory may fail; either way
	// nothing outside is reached)
	if (chdir("..") != 0) {
		// the dead directory's ".." (Linux)
	}
	bool up = access("proc", F_OK) != 0 && access("etc", F_OK) != 0;
	bool dotdot = access("/../../proc", F_OK) == 0;
	if (proc || etc || tmp || made || !up || dotdot || !procFd) {
		printf("empty: /proc %d, /etc %d, /tmp %d, made %d, .. stays %d, "
			"/../../proc %d, old /proc descriptor %d, cwd %s\n", proc, etc,
			tmp, made, up, dotdot, procFd,
			getcwd(cwd, sizeof(cwd)) != NULL ? cwd : "?");
		return 1;
	}
	printf("empty\n");
	return 0;
}


static void
part_zygote(const char* self)
{
	// the browser's clone(); the child is the pre-exec delegate, then execs
	uid_t uid = getuid();
	gid_t gid = getgid();
	fflush(stdout);
	pid_t pid = syscall(SYS_clone, CLONE_NEWUSER | CLONE_NEWPID
		| CLONE_NEWNET | SIGCHLD, 0, 0, 0, 0);
	if (pid < 0) {
		printf("zygote: clone: %s\n", strerror(errno));
		return;
	}
	if (pid == 0) {
		char map[64];
		if (!write_file("/proc/self/setgroups", "deny"))
			_exit(71);
		snprintf(map, sizeof(map), "0 %d 1\n", (int)uid);
		if (!write_file("/proc/self/uid_map", map))
			_exit(72);
		snprintf(map, sizeof(map), "0 %d 1\n", (int)gid);
		if (!write_file("/proc/self/gid_map", map))
			_exit(73);
		execl(self, self, "--zygote", (char*)NULL);
		_exit(74);
	}
	int status;
	waitpid(pid, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) >= 70) {
		printf("zygote: status %#x\n", status);
		return;
	}
}


int
main(int argc, char** argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc > 1 && strcmp(argv[1], "--zygote") == 0)
		return inner();
	part_share();
	part_fdinfo();
	part_zygote("/proc/self/exe");
	printf("ok\n");
	return 0;
}
