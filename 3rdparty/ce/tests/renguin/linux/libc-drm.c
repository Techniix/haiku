/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * GPU render nodes for Linux programs (GPU item step 2,
 * docs/design/gpu-stack.md): the harness's render node without a GPU,
 * /dev/dri/renderD191 (renga_drm_test), as libdrm finds and uses one:
 *  - stat() shows Linux's numbers, major 226 and minor 191, so
 *    drmGetMinorType() (minor >> 6 == 2) calls it a render node;
 *  - DRM_IOCTL_VERSION and DRM_IOCTL_GET_CAP reach the driver;
 *  - sync objects work on the node's own descriptor;
 *  - a DRM request on another device's descriptor (/dev/syncobj, /dev/null)
 *    never reaches a driver: ENOTTY;
 *  - /sys as drmGetDevices2() and Mesa's loader read it (step 2b):
 *    /sys/dev/char/226:191 and /sys/class/drm/renderD191 lead to the node's
 *    directory (dev, uevent), whose device is the PCI function (QEMU's
 *    display controller: the test node reports its bus id) with
 *    subsystem pci, PCI_SLOT_NAME and vendor and device in 0x%04x;
 *  - confined (step 2c, security model 6.2 "Devices"): in a user and mount
 *    namespace (a later table, as bubblewrap with --dev-bind /dev), null,
 *    zero, random, urandom and the render node open; physical memory,
 *    poke, uinput, a raw disk, a network device, a keyboard and Haiku's
 *    terminals under /dev/tt and /dev/pts fail with EACCES (those of them
 *    that exist on the machine); an O_PATH descriptor of /dev/misc/mem is
 *    allowed but reopening it through /proc/self/fd reads nothing; the
 *    first table, outside, still opens /dev/misc/mem. Also refused: a
 *    symlink to /dev/misc/mem, openat2() of it, and a read-write reopen
 *    through /proc/self/fd of a read-only /dev/misc/mem descriptor passed
 *    in (only a duplicate, still read-only). In the first table under
 *    no_new_privs (confined, no mount namespace), /dev/misc/mem fails
 *    with EACCES and /dev/null and the render node open.
 * "--only confined-off" runs only the namespace part with the Manager's
 * sandbox_dri switch off (renguin_test writes the setting): the render
 * node then fails with EACCES too, and /dev/null still opens.
 * Linux's <drm/drm.h> values are written out, so the build host needs no
 * DRM headers. Prints one word per step; the first failure stops with a
 * message on stderr.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <dirent.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

struct drm_version { int major, minor, patchlevel; size_t name_len;
	char* name; size_t date_len; char* date; size_t desc_len; char* desc; };
struct drm_get_cap { uint64_t capability, value; };
struct drm_syncobj_create { uint32_t handle, flags; };

#define VERSION		_IOWR('d', 0x00, struct drm_version)
#define GET_CAP		_IOWR('d', 0x0c, struct drm_get_cap)
#define CREATE		_IOWR('d', 0xBF, struct drm_syncobj_create)
#define CAP_SYNCOBJ				0x13
#define CAP_SYNCOBJ_TIMELINE	0x14

#define FAIL(what) do { fprintf(stderr, "%s: %s\n", what, strerror(errno)); \
	return 1; } while (0)

//! The first line of a /sys file, without its newline.
static int
sys_line(const char* path, char* line, size_t size)
{
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return -1;
	if (fgets(line, size, file) == NULL)
		line[0] = '\0';
	fclose(file);
	line[strcspn(line, "\n")] = '\0';
	return 0;
}


//! Whether /sys file \a path has a line starting with \a prefix.
static int
sys_has(const char* path, const char* prefix)
{
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return 0;
	char line[256];
	int found = 0;
	while (!found && fgets(line, sizeof(line), file) != NULL)
		found = strncmp(line, prefix, strlen(prefix)) == 0;
	fclose(file);
	return found;
}


//! The first character or block device below \a dir (depth first).
static int
find_device(const char* dir, char* out, size_t size, int depth)
{
	if (depth > 6)
		return 0;
	DIR* d = opendir(dir);
	if (d == NULL)
		return 0;
	struct dirent* entry;
	int found = 0;
	while (!found && (entry = readdir(d)) != NULL) {
		if (entry->d_name[0] == '.')
			continue;
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
		struct stat st;
		if (lstat(path, &st) != 0)
			continue;
		if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode)) {
			snprintf(out, size, "%s", path);
			found = 1;
		} else if (S_ISDIR(st.st_mode))
			found = find_device(path, out, size, depth + 1);
	}
	closedir(d);
	return found;
}


#define MAX_REFUSED 12

/*!	Inside a user and mount namespace: the allowlist (step 2c). \a refused
	lists devices that exist outside; \a driOn whether the Manager's
	sandbox_dri switch is on. Returns the child's exit status: 0, or 1 with
	a message.
*/
struct open_how_linux { uint64_t flags, mode, resolve; };

static int
confined_child(char refused[][PATH_MAX], int refusedCount, int driOn,
	int passedMem)
{
	if (unshare(CLONE_NEWUSER | CLONE_NEWNS) != 0)
		FAIL("unshare");

	// the decision is by the node, not by the name the program gives
	int linked = open("renguin-drm-memlink", O_RDONLY | O_CLOEXEC);
	if (linked >= 0 || errno != EACCES)
		FAIL("confined symlink to /dev/misc/mem");
	struct open_how_linux how = { O_RDONLY | O_CLOEXEC, 0, 0 };
	long viaOpenat2 = syscall(437, AT_FDCWD, "/dev/misc/mem", &how,
		sizeof(how));
	if (viaOpenat2 >= 0 || errno != EACCES)
		FAIL("confined openat2 /dev/misc/mem");
	// a descriptor passed in keeps its access, and gains none
	char passed[64];
	snprintf(passed, sizeof(passed), "/proc/self/fd/%d", passedMem);
	int widened = open(passed, O_RDWR | O_CLOEXEC);
	if (widened >= 0) {
		int mode = fcntl(widened, F_GETFL) & O_ACCMODE;
		if (mode != O_RDONLY) {
			fprintf(stderr, "confined: %s reopened with mode %d\n", passed,
				mode);
			return 1;
		}
		close(widened);
	}
	static const char* const kAllowed[] = { "/dev/null", "/dev/zero",
		"/dev/random", "/dev/urandom" };
	for (size_t i = 0; i < sizeof(kAllowed) / sizeof(kAllowed[0]); i++) {
		int fd = open(kAllowed[i], O_RDONLY | O_CLOEXEC);
		if (fd < 0) {
			fprintf(stderr, "confined %s: %s\n", kAllowed[i], strerror(errno));
			return 1;
		}
		close(fd);
	}
	// the controlling terminal: may not exist (ENXIO), never refused
	int tty = open("/dev/tty", O_RDWR | O_CLOEXEC);
	if (tty < 0 && errno == EACCES)
		FAIL("confined /dev/tty");
	if (tty >= 0)
		close(tty);

	int node = open("/dev/dri/renderD191", O_RDWR | O_CLOEXEC);
	if (driOn) {
		struct drm_version version;
		memset(&version, 0, sizeof(version));
		if (node < 0 || ioctl(node, VERSION, &version) != 0)
			FAIL("confined render node");
		close(node);
	} else if (node >= 0 || errno != EACCES) {
		fprintf(stderr, "confined render node with sandbox_dri off: %s\n",
			node >= 0 ? "opened" : strerror(errno));
		return 1;
	}

	for (int i = 0; i < refusedCount; i++) {
		int fd = open(refused[i], O_RDONLY | O_CLOEXEC | O_NONBLOCK);
		if (fd >= 0 || errno != EACCES) {
			fprintf(stderr, "confined %s: %s (want EACCES)\n", refused[i],
				fd >= 0 ? "opened" : strerror(errno));
			return 1;
		}
	}

	// O_PATH opens nothing; a reopen through /proc/self/fd is only a
	// duplicate of it, which reads nothing
	int path = open("/dev/misc/mem", O_PATH | O_CLOEXEC);
	if (path >= 0) {
		char link[64];
		snprintf(link, sizeof(link), "/proc/self/fd/%d", path);
		int reopened = open(link, O_RDONLY | O_CLOEXEC);
		char byte;
		if (reopened >= 0 && read(reopened, &byte, 1) >= 0) {
			fprintf(stderr, "confined: /dev/misc/mem read through %s\n",
				link);
			return 1;
		}
		if (reopened >= 0)
			close(reopened);
		close(path);
	} else if (access("/dev/misc", F_OK) == 0)
		FAIL("confined O_PATH /dev/misc/mem");
	return 0;
}


static int
confined(int driOn)
{
	// the devices to refuse, found outside (those that exist here)
	static char refused[MAX_REFUSED][PATH_MAX];
	int count = 0;
	static const char* const kNamed[] = { "/dev/misc/mem", "/dev/misc/poke",
		"/dev/input/uinput", "/dev/uinput", "/dev/tt/p0", "/dev/pts/0" };
	struct stat st;
	for (size_t i = 0; i < sizeof(kNamed) / sizeof(kNamed[0]); i++) {
		if (stat(kNamed[i], &st) == 0 && count < MAX_REFUSED)
			snprintf(refused[count++], PATH_MAX, "%s", kNamed[i]);
	}
	static const char* const kSearched[] = { "/dev/disk", "/dev/net",
		"/dev/input/keyboard", "/dev/input/mouse" };
	for (size_t i = 0; i < sizeof(kSearched) / sizeof(kSearched[0]); i++) {
		if (count < MAX_REFUSED
			&& find_device(kSearched[i], refused[count], PATH_MAX, 0))
			count++;
	}
	if (stat("/dev/misc/mem", &st) != 0 || stat("/dev/input/uinput", &st) != 0
		|| count < 4) {
		fprintf(stderr, "confined: only %d devices to refuse\n", count);
		return 1;
	}

	unlink("renguin-drm-memlink");
	if (symlink("/dev/misc/mem", "renguin-drm-memlink") != 0)
		FAIL("symlink");
	int passedMem = open("/dev/misc/mem", O_RDONLY);
	if (passedMem < 0)
		FAIL("unconfined /dev/misc/mem");
	pid_t child = fork();
	if (child < 0)
		FAIL("fork");
	if (child == 0)
		_exit(confined_child(refused, count, driOn, passedMem));
	int status;
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0) {
		errno = 0;
		fprintf(stderr, "confined: child status %#x\n", status);
		return 1;
	}

	close(passedMem);
	unlink("renguin-drm-memlink");

	// the first table keeps today's /dev
	int mem = open("/dev/misc/mem", O_RDONLY | O_CLOEXEC);
	if (mem < 0)
		FAIL("unconfined /dev/misc/mem");
	close(mem);

	// confined in the first table (no_new_privs): the never-allowed class
	// only; the render node and /dev/null still open
	child = fork();
	if (child < 0)
		FAIL("fork");
	if (child == 0) {
		if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
			_exit(2);
		int fd = open("/dev/misc/mem", O_RDONLY | O_CLOEXEC);
		if (fd >= 0 || errno != EACCES)
			_exit(3);
		fd = open("/dev/null", O_RDWR | O_CLOEXEC);
		if (fd < 0)
			_exit(4);
		close(fd);
		fd = open("/dev/dri/renderD191", O_RDWR | O_CLOEXEC);
		if (fd < 0)
			_exit(5);
		close(fd);
		_exit(0);
	}
	if (waitpid(child, &status, 0) != child || !WIFEXITED(status)
		|| WEXITSTATUS(status) != 0) {
		errno = 0;
		fprintf(stderr, "no_new_privs: child status %#x\n", status);
		return 1;
	}
	return 0;
}


int
main(int argc, char** argv)
{
	if (argc == 3 && strcmp(argv[1], "--only") == 0
		&& strcmp(argv[2], "confined-off") == 0) {
		if (confined(0) != 0)
			return 1;
		puts("confined-off");
		puts("ok");
		return 0;
	}

	struct stat st;
	if (stat("/dev/dri/renderD191", &st) != 0)
		FAIL("stat /dev/dri/renderD191");
	if (!S_ISCHR(st.st_mode) || major(st.st_rdev) != 226
		|| minor(st.st_rdev) != 191 || (minor(st.st_rdev) >> 6) != 2) {
		errno = 0;
		fprintf(stderr, "numbers %u:%u\n", major(st.st_rdev),
			minor(st.st_rdev));
		return 1;
	}
	puts("numbers");

	int node = open("/dev/dri/renderD191", O_RDWR | O_CLOEXEC);
	if (node < 0)
		FAIL("open /dev/dri/renderD191");
	struct stat fst;
	if (fstat(node, &fst) != 0 || fst.st_rdev != st.st_rdev)
		FAIL("fstat numbers");

	char name[32] = "";
	struct drm_version version;
	memset(&version, 0, sizeof(version));
	if (ioctl(node, VERSION, &version) != 0 || version.name_len != 14)
		FAIL("version length");
	version.name = name;
	version.name_len = sizeof(name) - 1;
	if (ioctl(node, VERSION, &version) != 0
		|| strcmp(name, "renga_drm_test") != 0)
		FAIL("version");
	puts("version");

	struct drm_get_cap cap = { CAP_SYNCOBJ_TIMELINE, 0 };
	if (ioctl(node, GET_CAP, &cap) != 0 || cap.value != 1)
		FAIL("timeline cap");
	cap.capability = 0x7fff;
	if (ioctl(node, GET_CAP, &cap) == 0 || errno != EINVAL)
		FAIL("unknown cap");
	puts("caps");

	struct drm_syncobj_create create = { 0, 0 };
	if (ioctl(node, CREATE, &create) != 0 || create.handle == 0)
		FAIL("syncobj create");
	puts("syncobj");

	// tied to the driver: the same request on other descriptors
	int syncobj = open("/dev/syncobj", O_RDWR | O_CLOEXEC);
	int null = open("/dev/null", O_RDWR | O_CLOEXEC);
	memset(&version, 0, sizeof(version));
	if (syncobj < 0 || ioctl(syncobj, VERSION, &version) == 0
		|| errno != ENOTTY)
		FAIL("version on /dev/syncobj");
	if (null < 0 || ioctl(null, GET_CAP, &cap) == 0 || errno != ENOTTY)
		FAIL("cap on /dev/null");
	puts("tied");

	close(null);
	close(syncobj);
	close(node);

	// /sys, as libdrm walks it (drmGetDevice2(): dev/char, then device/)
	char line[128];
	char real[PATH_MAX];
	if (sys_line("/sys/dev/char/226:191/dev", line, sizeof(line)) != 0
		|| strcmp(line, "226:191") != 0)
		FAIL("sys dev/char/226:191/dev");
	if (!sys_has("/sys/class/drm/renderD191/uevent",
			"DEVNAME=dri/renderD191"))
		FAIL("sys class/drm uevent");
	if (realpath("/sys/dev/char/226:191/device/subsystem", real) == NULL
		|| strcmp(strrchr(real, '/'), "/pci") != 0) {
		fprintf(stderr, "subsystem %s\n", real);
		FAIL("sys device subsystem");
	}
	if (!sys_has("/sys/class/drm/renderD191/device/uevent", "PCI_SLOT_NAME="))
		FAIL("sys PCI_SLOT_NAME");
	if (sys_line("/sys/class/drm/renderD191/device/vendor", line,
			sizeof(line)) != 0 || strlen(line) != 6
		|| strncmp(line, "0x", 2) != 0)
		FAIL("sys vendor");
	if (sys_line("/sys/class/drm/renderD191/device/class", line,
			sizeof(line)) != 0 || strncmp(line, "0x03", 4) != 0)
		FAIL("sys class");
	puts("sysfs");

	if (confined(1) != 0)
		return 1;
	puts("confined");
	puts("ok");
	return 0;
}
