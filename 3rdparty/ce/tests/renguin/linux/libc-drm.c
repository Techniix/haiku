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
 *    subsystem pci, PCI_SLOT_NAME and vendor and device in 0x%04x.
 * Linux's <drm/drm.h> values are written out, so the build host needs no
 * DRM headers. Prints one word per step; the first failure stops with a
 * message on stderr.
 */

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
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


int
main(void)
{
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
	puts("ok");
	return 0;
}
