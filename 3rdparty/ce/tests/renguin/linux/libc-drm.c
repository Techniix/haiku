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
 *    never reaches a driver: ENOTTY.
 * Linux's <drm/drm.h> values are written out, so the build host needs no
 * DRM headers. Prints one word per step; the first failure stops with a
 * message on stderr.
 */

#include <errno.h>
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
	puts("ok");
	return 0;
}
