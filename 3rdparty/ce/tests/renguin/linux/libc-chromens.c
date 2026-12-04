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
 *  shm       Chromium's shared memory (base::PlatformSharedMemoryRegion::
 *            Create()): a sealed memfd (CreateAnonymousRegion()); /dev/shm
 *            a directory of mode 1777; a temporary file in /dev/shm and
 *            /tmp sized by AllocateFileRegion() (ftruncate(), then
 *            fallocate() over it)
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
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <linux/capability.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>


static char sStack[64 * 1024] __attribute__((aligned(16)));
static int sProcFd = -1;
static int sUserNsFd = -1;			// xsetns: a user namespace to join
static char sDir[96];				// cwd0111, pivot: the directory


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
	// review of PR #109, finding 2: a child that leaves the share on
	// Linux (unshare() of CLONE_NEWUSER or CLONE_FS) and then moves
	if (strcmp(what, "xuserns") == 0 || strcmp(what, "xunsharefs") == 0) {
		if (unshare(strcmp(what, "xuserns") == 0 ? CLONE_NEWUSER : CLONE_FS)
				!= 0) {
			_exit(12);
		}
		if (chdir("/tmp") != 0)
			_exit(13);
		umask(077);
		_exit(0);
	}
	// ... and setns() into a user namespace, which Linux refuses (EINVAL)
	// while the file system information is shared (userns_install())
	if (strcmp(what, "xsetns") == 0) {
		if (setns(sUserNsFd, CLONE_NEWUSER) == 0)
			_exit(14);
		_exit(errno == EINVAL ? 0 : 15);
	}
	// finding 3: into a directory one may search but not read
	if (strcmp(what, "cwd0111") == 0)
		_exit(chdir(sDir) == 0 ? 0 : 16);
	// finding 4: pivot_root() with the parent's change still to come
	if (strcmp(what, "pivot") == 0) {
		if (chdir(sDir) != 0)
			_exit(17);
		if (syscall(SYS_pivot_root, ".", "old") != 0)
			_exit(18);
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


//! AllocateFileRegion(file, 0, size) as Chromium's base does it: the
//! length set first, then fallocate() over it. "" or what failed.
static void
allocate_region(int fd, const char* what, char* problem, size_t size)
{
	struct stat st;
	if (ftruncate(fd, 65536) != 0)
		snprintf(problem, size, "%s ftruncate: %s", what, strerror(errno));
	else if (fallocate(fd, 0, 0, 65536) != 0)
		snprintf(problem, size, "%s fallocate: %s", what, strerror(errno));
	else if (fstat(fd, &st) != 0 || st.st_size != 65536)
		snprintf(problem, size, "%s size %lld", what, (long long)st.st_size);
}


static void
part_shm()
{
	char problem[256] = "";
	// CreateAnonymousRegion(): MFD_NOEXEC_SEAL first (EINVAL on kernels
	// before 6.3, then without it), ftruncate(), the seals
	int fd = syscall(SYS_memfd_create, "chromium-shmem",
		1 /* MFD_CLOEXEC */ | 2 /* MFD_ALLOW_SEALING */
		| 8 /* MFD_NOEXEC_SEAL */);
	if (fd < 0 && errno == EINVAL) {
		fd = syscall(SYS_memfd_create, "chromium-shmem",
			1 /* MFD_CLOEXEC */ | 2 /* MFD_ALLOW_SEALING */);
	}
	struct stat st;
	if (fd < 0)
		snprintf(problem, sizeof(problem), "memfd_create: %s", strerror(errno));
	else if (ftruncate(fd, 65536) != 0)
		snprintf(problem, sizeof(problem), "memfd ftruncate: %s",
			strerror(errno));
	else if (fcntl(fd, 1033 /* F_ADD_SEALS */, 0x2 | 0x4 | 0x1
			/* F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL */) != 0) {
		snprintf(problem, sizeof(problem), "memfd seals: %s", strerror(errno));
	} else if (fstat(fd, &st) != 0 || st.st_size != 65536)
		snprintf(problem, sizeof(problem), "memfd size %lld",
			(long long)st.st_size);
	if (fd >= 0)
		close(fd);
	// /dev/shm as on Linux: a directory, mode 1777 (Chromium's GPU process
	// may make its files only there)
	struct stat shm;
	if (problem[0] == '\0' && (stat("/dev/shm", &shm) != 0
			|| !S_ISDIR(shm.st_mode) || (shm.st_mode & 07777) != 01777)) {
		snprintf(problem, sizeof(problem), "/dev/shm: %s, mode %o",
			strerror(errno), (unsigned)shm.st_mode);
	}
	// the temporary file in /dev/shm (and /tmp), then AllocateFileRegion()
	const char* dirs[] = { "/dev/shm", "/tmp" };
	for (int i = 0; i < 2 && problem[0] == '\0'; i++) {
		char path[64];
		snprintf(path, sizeof(path), "%s/rg-chromens-%d", dirs[i],
			(int)getpid());
		fd = open(path, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd < 0) {
			snprintf(problem, sizeof(problem), "%s open: %s", dirs[i],
				strerror(errno));
			break;
		}
		unlink(path);
		allocate_region(fd, dirs[i], problem, sizeof(problem));
		close(fd);
	}
	if (problem[0] != '\0')
		printf("shm: %s\n", problem);
	else
		printf("shm\n");
}


/*!	fix/devshm-hardening: /dev/shm stays one volume while it is used
	hard (four threads, 2000 rounds each of stat(), and a file made,
	written and removed): Renguin's kernel must never replace the mount
	under its users (it force-unmounted it when one check of the mount
	point failed for any reason, ENOMEM included). And where Renguin
	mounts it (/boot/system/var/renguin/shm, Renguin only), the directory
	above the mount point must be root's and not group- or world-writable.
*/
static dev_t sShmDevice;
static volatile int sShmChanged;


static void*
shm_user(void* argument)
{
	int index = (int)(intptr_t)argument;
	char path[64];
	snprintf(path, sizeof(path), "/dev/shm/rg-stable-%d-%d", (int)getpid(),
		index);
	for (int i = 0; i < 2000 && !sShmChanged; i++) {
		struct stat st;
		if (stat("/dev/shm", &st) != 0 || st.st_dev != sShmDevice) {
			sShmChanged = 1;
			break;
		}
		if ((i % 50) == 0) {
			int fd = open(path, O_CREAT | O_RDWR | O_CLOEXEC, 0600);
			if (fd < 0 || write(fd, "x", 1) != 1)
				sShmChanged = 2;
			if (fd >= 0)
				close(fd);
			unlink(path);
		}
	}
	return NULL;
}


static void
part_shmstable()
{
	struct stat st;
	if (stat("/dev/shm", &st) != 0) {
		printf("shmstable: /dev/shm: %s\n", strerror(errno));
		return;
	}
	sShmDevice = st.st_dev;
	pthread_t threads[4];
	for (int i = 0; i < 4; i++)
		pthread_create(&threads[i], NULL, shm_user, (void*)(intptr_t)i);
	for (int i = 0; i < 4; i++)
		pthread_join(threads[i], NULL);
	// (the mount point itself shows the tmpfs's root, mode 1777; the
	// directory above it is the one that must keep others out)
	// (root as this program sees it: the owner of /boot/system/var; a
	// normal Linux user sees Haiku's root as uid 1000, "linux_user")
	const char* parent = "/boot/system/var/renguin";
	int writable = 0;
	struct stat var;
	if (stat("/boot/system/var", &var) == 0
		&& (lstat(parent, &st) != 0 || (st.st_mode & 022) != 0
			|| st.st_uid != var.st_uid)) {
		writable = 1;
	}
	if (sShmChanged != 0 || writable != 0) {
		printf("shmstable: /dev/shm changed %d, %s group- or "
			"world-writable or not root's %d (mode %o, owner %d)\n",
			sShmChanged, parent, writable, (unsigned)st.st_mode,
			(int)st.st_uid);
		return;
	}
	printf("shmstable\n");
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


//! A user namespace of the caller's own, with its IDs mapped to root.
static bool
own_userns()
{
	uid_t uid = getuid();
	gid_t gid = getgid();
	if (unshare(CLONE_NEWUSER) != 0)
		return false;
	char map[64];
	write_file("/proc/self/setgroups", "deny");
	snprintf(map, sizeof(map), "0 %d 1\n", (int)uid);
	if (!write_file("/proc/self/uid_map", map))
		return false;
	snprintf(map, sizeof(map), "0 %d 1\n", (int)gid);
	return write_file("/proc/self/gid_map", map);
}


/*!	Review of PR #109, finding 2 (the CVE-2013-1858 class): a CLONE_FS
	child that unshare()s CLONE_NEWUSER or CLONE_FS has file system
	information of its own, so its chdir() and umask() do not reach the
	parent; setns() into a user namespace is EINVAL while it is shared.
*/
static void
part_leave()
{
	const char* kinds[] = { "xuserns", "xunsharefs" };
	for (int i = 0; i < 2; i++) {
		pid_t pid = fork();
		if (pid == 0) {
			if (chdir("/") != 0)
				_exit(1);
			umask(022);
			int status = run_fs_child(CLONE_FS, kinds[i]);
			getpid();	// the next call takes a pending change over
			bool moved = !cwd_is("/");
			mode_t mask = umask(022);
			if (status != 0 || moved || mask != 022) {
				printf("leave: %s: child %d, parent's cwd moved %d, umask "
					"%03o\n", kinds[i], status, moved, (unsigned)mask);
				_exit(1);
			}
			_exit(0);
		}
		int status;
		waitpid(pid, &status, 0);
		if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
			return;
	}
	// setns(): a user namespace held by a child that waits
	int ready[2];
	if (pipe(ready) != 0)
		return;
	pid_t holder = fork();
	if (holder == 0) {
		close(ready[0]);
		bool made = own_userns();
		if (write(ready[1], made ? "y" : "n", 1) != 1)
			_exit(1);
		pause();
		_exit(0);
	}
	close(ready[1]);
	char answer = 'n';
	if (read(ready[0], &answer, 1) != 1)
		answer = 'n';
	close(ready[0]);
	char path[64];
	snprintf(path, sizeof(path), "/proc/%d/ns/user", (int)holder);
	sUserNsFd = open(path, O_RDONLY | O_CLOEXEC);
	int status = answer == 'y' && sUserNsFd >= 0
		? run_fs_child(CLONE_FS, "xsetns") : -1;
	kill(holder, SIGKILL);
	waitpid(holder, NULL, 0);
	if (sUserNsFd >= 0)
		close(sUserNsFd);
	if (status != 0) {
		printf("leave: xsetns: child %d (0: EINVAL, 14: joined, 15: other "
			"error; holder %c)\n", status, answer);
		return;
	}
	printf("leave\n");
}


/*!	Review of PR #109, finding 3: the partner chdir()s into a directory of
	mode 0111 (searchable, not readable): the parent's working directory
	follows, as on Linux (a working directory needs search permission
	only).
*/
static void
part_cwd0111()
{
	pid_t pid = fork();
	if (pid == 0) {
		snprintf(sDir, sizeof(sDir), "/tmp/rg-chromens-x-%d", (int)getpid());
		if (mkdir(sDir, 0700) != 0 || chmod(sDir, 0111) != 0)
			_exit(2);
		if (chdir("/") != 0)
			_exit(2);
		int status = run_fs_child(CLONE_FS, "cwd0111");
		getpid();
		bool followed = cwd_is(sDir);
		if (chdir("/") != 0)
			_exit(2);
		rmdir(sDir);
		if (status != 0 || !followed) {
			printf("cwd0111: child %d, parent followed %d\n", status,
				followed);
			_exit(1);
		}
		printf("cwd0111\n");
		_exit(0);
	}
	int status;
	waitpid(pid, &status, 0);
	if (!WIFEXITED(status) || WEXITSTATUS(status) > 1)
		printf("cwd0111: status %#x\n", status);
	fflush(stdout);
}


/*!	Review of PR #109, finding 4: in a mount namespace of their own, the
	CLONE_FS partner moves into a tmpfs and pivot_root()s to it; the
	parent's root follows (pivot_root() moves every root that was the old
	one), and the partner's earlier chdir() must not bring the old root
	back.
*/
static void
part_pivot()
{
	pid_t pid = fork();
	if (pid == 0) {
		if (!own_userns() || unshare(CLONE_NEWNS) != 0) {
			printf("pivot: setup: %s\n", strerror(errno));
			_exit(1);
		}
		mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL);
		strcpy(sDir, "/mnt");
		if (mount("tmpfs", sDir, "tmpfs", 0, NULL) != 0
			|| mkdir("/mnt/old", 0755) != 0
			|| close(open("/mnt/rg-pivot-marker", O_CREAT | O_WRONLY,
				0644)) != 0) {
			printf("pivot: tmpfs: %s\n", strerror(errno));
			_exit(1);
		}
		int status = run_fs_child(CLONE_FS, "pivot");
		getpid();
		bool moved = access("/rg-pivot-marker", F_OK) == 0;
		if (status != 0 || !moved) {
			printf("pivot: child %d, parent's root is the new one %d\n",
				status, moved);
			_exit(1);
		}
		printf("pivot\n");
		_exit(0);
	}
	int status;
	waitpid(pid, &status, 0);
	fflush(stdout);
}


/*!	Review of PR #109, finding 1 ("libc-chromens uaf <rounds>", run on
	--smp 2): a multi-threaded team in a mount namespace of its own whose
	CLONE_FS partner takes the empty root (another namespace), while three
	threads walk paths and another process makes and frees namespaces.
	Linux moves the whole fs_struct; Renguin refuses to move a
	multi-threaded team and ends it (fail closed). Either way the round
	ends and the system lives: "uaf <rounds>".
*/
static volatile int sStop;


static void*
walker(void*)
{
	struct stat st;
	while (!sStop) {
		stat("/", &st);
		int fd = open("/", O_RDONLY | O_DIRECTORY);
		if (fd >= 0)
			close(fd);
		access("/proc/self", F_OK);
	}
	return NULL;
}


static void
part_uaf(int rounds)
{
	pid_t churner = fork();
	if (churner == 0) {
		for (;;) {
			pid_t p = fork();
			if (p == 0) {
				if (own_userns())
					unshare(CLONE_NEWNS);
				_exit(0);
			}
			if (p > 0)
				waitpid(p, NULL, 0);
		}
	}
	int done = 0;
	int other = 0;
	for (int i = 0; i < rounds; i++) {
		pid_t pid = fork();
		if (pid == 0) {
			if (!own_userns() || unshare(CLONE_NEWNS) != 0)
				_exit(50);
			pthread_t threads[3];
			for (int t = 0; t < 3; t++)
				pthread_create(&threads[t], NULL, walker, NULL);
			int status = run_fs_child(CLONE_FS, "empty");
			for (int k = 0; k < 50; k++)
				getpid();
			sStop = 1;
			_exit(status == 0 ? 0 : 60);
		}
		int status;
		waitpid(pid, &status, 0);
		if ((WIFEXITED(status) && WEXITSTATUS(status) == 0)
			|| (WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)) {
			done++;
		} else if (other++ == 0)
			printf("uaf: round %d status %#x\n", i, status);
	}
	kill(churner, SIGKILL);
	waitpid(churner, NULL, 0);
	printf("uaf %d\n", done);
}


/*!	Re-review of PR #109, N1 ("libc-chromens uaf2 <rounds>", run on
	--smp 2): the same without CLONE_FS: a multi-threaded team, the only
	member of its mount namespace, chroot()s to a /proc directory itself
	while three threads walk paths. Linux chroot()s it (0); Renguin
	refuses to move a multi-threaded team into the empty root's namespace
	(EINVAL, a deviation of section 7) instead of freeing the namespace the
	other threads use. Either way the round ends: "uaf2 <rounds>".
*/
static void
part_uaf2(int rounds)
{
	int done = 0;
	int other = 0;
	for (int i = 0; i < rounds; i++) {
		pid_t pid = fork();
		if (pid == 0) {
			if (!own_userns() || unshare(CLONE_NEWNS) != 0)
				_exit(50);
			pthread_t threads[3];
			for (int t = 0; t < 3; t++)
				pthread_create(&threads[t], NULL, walker, NULL);
			usleep(1000);
			int result = syscall(SYS_chroot, "/proc/self/fdinfo/");
			int error = errno;
			for (int k = 0; k < 50; k++)
				getpid();
			sStop = 1;
			_exit(result == 0 || error == EINVAL ? 0 : 60);
		}
		int status;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
			done++;
		else if (other++ == 0)
			printf("uaf2: round %d status %#x\n", i, status);
	}
	printf("uaf2 %d\n", done);
}


/*!	Review of PR #109, finding 5 ("libc-chromens sticky"): /dev/shm is
	mode 1777 and keeps its sticky bit's promise: a file of root's cannot
	be unlinked or renamed by uid 65534, which can unlink its own. Needs
	root: the program runs itself again with RENGUIN_ROOT=1 (Renguin's
	"linux --root"); without root (a Linux host's user) it says so.
*/
static void
part_sticky(char** argv)
{
	if (getuid() != 0 && getenv("RENGUIN_ROOT") == NULL) {
		setenv("RENGUIN_ROOT", "1", 1);
		execv("/proc/self/exe", argv);
	}
	if (getuid() != 0) {
		printf("sticky: skipped (not root)\n");
		return;
	}
	char path[64], other[64];
	snprintf(path, sizeof(path), "/dev/shm/rg-sticky-%d", (int)getpid());
	snprintf(other, sizeof(other), "/dev/shm/rg-sticky-%d-x", (int)getpid());
	int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0644);
	if (fd < 0) {
		printf("sticky: create: %s\n", strerror(errno));
		return;
	}
	close(fd);
	pid_t pid = fork();
	if (pid == 0) {
		if (setresgid(65534, 65534, 65534) != 0
			|| setresuid(65534, 65534, 65534) != 0) {
			_exit(2);
		}
		int unlinked = unlink(path) == 0 ? 1 : errno == EPERM ? 0 : 3;
		int renamed = rename(path, other) == 0 ? 1 : errno == EPERM ? 0 : 3;
		// its own file it may remove
		char mine[64];
		snprintf(mine, sizeof(mine), "/dev/shm/rg-sticky-%d-own",
			(int)getpid());
		int own = close(open(mine, O_CREAT | O_EXCL | O_WRONLY, 0600)) == 0
			&& unlink(mine) == 0 ? 0 : 1;
		// re-review of PR #109, N2: where Renguin mounts /dev/shm's
		// tmpfs, uid 65534 can make no name next to the mount point (so
		// none can be swapped for a link before the mount)
		int swap = 0;
		struct stat shm, point;
		if (access("/boot/system/var", F_OK) == 0) {
			// Renguin: /boot/system/var/renguin/shm is /dev/shm's volume
			if (stat("/dev/shm", &shm) != 0
				|| stat("/boot/system/var/renguin/shm", &point) != 0
				|| shm.st_dev != point.st_dev
				|| mkdir("/boot/system/var/renguin/rg-x", 0755) == 0) {
				rmdir("/boot/system/var/renguin/rg-x");
				swap = 2;
			}
		}
		// re-review of PR #109, N3: also through a mount namespace's walk
		// (a /dev/shm descriptor from before, unlinkat() relative to it);
		// Linux: EPERM too (root's file, no CAP_FOWNER over it)
		int dirfd = open("/dev/shm", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
		const char* name = strrchr(path, '/') + 1;
		int nsUnlinked = 0;
		if (dirfd >= 0 && own_userns() && unshare(CLONE_NEWNS) == 0) {
			nsUnlinked = unlinkat(dirfd, name, 0) == 0 ? 1
				: errno == EPERM || errno == EACCES ? 0 : 1;
		} else
			nsUnlinked = 1;
		_exit(unlinked * 16 + renamed * 4 + own + swap * 32
			+ nsUnlinked * 2);
	}
	int status;
	waitpid(pid, &status, 0);
	bool there = access(path, F_OK) == 0;
	unlink(path);
	unlink(other);
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || !there) {
		printf("sticky: uid 65534: status %#x (16: unlinked root's file, "
			"4: renamed it, 1: could not remove its own, 2: unlinked it in "
			"a mount namespace, 64: could make a name next to /dev/shm's "
			"mount point or it is not /dev/shm's), still there %d\n",
			status, there);
		return;
	}
	printf("sticky\n");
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
	if (argc > 1 && strcmp(argv[1], "uaf") == 0) {
		part_uaf(argc > 2 ? atoi(argv[2]) : 300);
		return 0;
	}
	if (argc > 1 && strcmp(argv[1], "uaf2") == 0) {
		part_uaf2(argc > 2 ? atoi(argv[2]) : 300);
		return 0;
	}
	if (argc > 1 && strcmp(argv[1], "sticky") == 0) {
		part_sticky(argv);
		return 0;
	}
	part_share();
	part_leave();
	part_cwd0111();
	part_pivot();
	part_fdinfo();
	part_shm();
	part_shmstable();
	part_zygote("/proc/self/exe");
	printf("ok\n");
	return 0;
}
