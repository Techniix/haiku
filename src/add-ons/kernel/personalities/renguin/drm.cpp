/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	GPU nodes for Linux programs (GPU item step 2, docs/design/gpu-stack.md
	"Render nodes for Linux programs"; decision 3).

	- Device numbers: libdrm tells a node's type by its minor (minor >> 6:
	  2 is a render node) and finds the device through
	  /sys/dev/char/<major>:<minor>, so stat() shows Linux's numbers for GPU
	  nodes: 226 and 128 + N for dri/renderD<128 + N>, 195 for NVIDIA's
	  nodes (nvidia<N> N, nvidia-modeset 254, nvidiactl 255), as
	  Documentation/admin-guide/devices.txt and NVIDIA's driver give them.
	  Other devices keep the number devfs gives them.
	- Which driver a descriptor belongs to, so DRM and NVIDIA requests pass
	  through only on that driver's descriptors (security model 6.2).
*/


#include "renguin.h"

#include <stdio.h>
#include <string.h>

#include <fs/devfs.h>


//! The decimal number that is all of \a text (no sign, at most 9 digits).
static bool
parse_index(const char* text, uint32* _index)
{
	uint32 value = 0;
	size_t digits = 0;
	for (; text[digits] >= '0' && text[digits] <= '9'; digits++) {
		if (digits == 9)
			return false;
		value = value * 10 + (text[digits] - '0');
	}
	if (digits == 0 || text[digits] != '\0')
		return false;
	*_index = value;
	return true;
}


//! glibc's makedev(), the low 32 bits stat() reports
static uint32
linux_makedev(uint32 major, uint32 minor)
{
	return ((major & 0xfff) << 8) | (minor & 0xff)
		| ((minor & 0xfff00) << 12);
}


/*!	The GPU node kind and Linux numbers of the devfs path \a name ("dri/
	renderD128", "nvidiactl", "graphics/nvidia0"); RENGUIN_GPU_NONE for
	every other device.
*/
static int
gpu_node(const char* name, uint32* _major, uint32* _minor)
{
	uint32 index;
	if (strncmp(name, "dri/renderD", 11) == 0
		&& parse_index(name + 11, &index) && index >= 128 && index <= 191) {
		*_major = 226;
		*_minor = index;
		return RENGUIN_GPU_DRI;
	}
	if (strcmp(name, "nvidiactl") == 0) {
		*_major = 195;
		*_minor = 255;
		return RENGUIN_GPU_NVIDIA;
	}
	if (strcmp(name, "nvidia-modeset") == 0) {
		*_major = 195;
		*_minor = 254;
		return RENGUIN_GPU_NVIDIA;
	}
	if (strncmp(name, "graphics/nvidia", 15) == 0
		&& parse_index(name + 15, &index) && index < 254) {
		*_major = 195;
		*_minor = index;
		return RENGUIN_GPU_NVIDIA;
	}
	return RENGUIN_GPU_NONE;
}


uint32
renguin_linux_rdev(const struct stat& st)
{
	if (S_ISCHR(st.st_mode)) {
		char name[64];
		uint32 major;
		uint32 minor;
		if (devfs_get_device_name(st.st_dev, st.st_ino, name, sizeof(name))
				== B_OK
			&& gpu_node(name, &major, &minor) != RENGUIN_GPU_NONE) {
			return linux_makedev(major, minor);
		}
	}
	return (uint32)st.st_rdev;
}


int
renguin_gpu_fd_kind(int fd)
{
	char name[64];
	if (devfs_get_fd_device_name(fd, false, name, sizeof(name)) != B_OK)
		return RENGUIN_GPU_NONE;
	uint32 major;
	uint32 minor;
	return gpu_node(name, &major, &minor);
}


/*!	Linux's /dev/nvidia<N> is Quasar's /dev/graphics/nvidia<N> (Haiku keeps
	graphics drivers' nodes there). Returns true if \a path was changed.
*/
bool
renguin_gpu_linux_path_to_host(char* path, size_t size)
{
	uint32 index;
	if (strncmp(path, "/dev/nvidia", 11) != 0
		|| !parse_index(path + 11, &index) || index >= 254)
		return false;
	snprintf(path, size, "/dev/graphics/nvidia%" B_PRIu32, index);
	return true;
}
