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

#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>

#include <PCI.h>
#include <fs/devfs.h>
#include <lock.h>
#include <syscalls.h>
#include <util/AutoLock.h>


// Linux's _IOWR(), as <drm/drm.h> uses it
#define LINUX_IOWR(type, nr, size) \
	((3U << 30) | ((uint32)(size) << 16) | ((uint32)(type) << 8) | (nr))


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
renguin_gpu_device_kind(const char* name)
{
	uint32 major;
	uint32 minor;
	return gpu_node(name, &major, &minor);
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


// #pragma mark - nodes for /sys (step 2b)


/*!	DRM_IOCTL_GET_UNIQUE (<drm/drm.h>): the node's bus id,
	"pci:<domain>:<bus>:<device>.<function>". Renga's render nodes answer
	it (a kernel-side call, from here) so /sys can link a node to its PCI
	device, as Linux's sysfs does from the device tree.
*/
struct linux_drm_unique {
	uint64	unique_len;
	uint64	unique;
};
#define LINUX_DRM_IOCTL_GET_UNIQUE	LINUX_IOWR('d', 0x01, \
	sizeof(struct linux_drm_unique))

static const int32 kMaxDrmNodes = 16;
static mutex sDrmNodesLock = MUTEX_INITIALIZER("renguin drm nodes");
static renguin_drm_node sDrmNodes[kMaxDrmNodes];
static int32 sDrmNodeCount = 0;
static bigtime_t sDrmNodesRead = 0;


static uint32
parse_hex(const char* text, size_t digits, bool* _ok)
{
	uint32 value = 0;
	for (size_t i = 0; i < digits; i++) {
		char ch = text[i];
		uint32 digit;
		if (ch >= '0' && ch <= '9')
			digit = ch - '0';
		else if (ch >= 'a' && ch <= 'f')
			digit = ch - 'a' + 10;
		else if (ch >= 'A' && ch <= 'F')
			digit = ch - 'A' + 10;
		else {
			*_ok = false;
			return 0;
		}
		value = value * 16 + digit;
	}
	return value;
}


//! "pci:0000:01:00.0" into \a node's slot and PCI attributes.
static bool
node_pci(const char* unique, renguin_drm_node& node)
{
	// "pci:" dddd ":" bb ":" dd "." f
	if (strlen(unique) != 16 || strncmp(unique, "pci:", 4) != 0
		|| unique[8] != ':' || unique[11] != ':' || unique[14] != '.')
		return false;
	bool ok = true;
	uint32 domain = parse_hex(unique + 4, 4, &ok);
	uint32 bus = parse_hex(unique + 9, 2, &ok);
	uint32 device = parse_hex(unique + 12, 2, &ok);
	uint32 function = parse_hex(unique + 15, 1, &ok);
	if (!ok || domain != 0)
		return false;

	pci_module_info* pci;
	if (get_module(B_PCI_MODULE_NAME, (module_info**)&pci) != B_OK)
		return false;
	pci_info info;
	bool found = false;
	for (int32 i = 0; pci->get_nth_pci_info(i, &info) == B_OK; i++) {
		if (info.bus == bus && info.device == device
			&& info.function == function) {
			found = true;
			break;
		}
	}
	put_module(B_PCI_MODULE_NAME);
	if (!found)
		return false;

	node.pci = true;
	strlcpy(node.slot, unique + 4, sizeof(node.slot));
	node.vendor = info.vendor_id;
	node.device = info.device_id;
	node.revision = info.revision;
	node.class_code = ((uint32)info.class_base << 16)
		| ((uint32)info.class_sub << 8) | info.class_api;
	if ((info.header_type & PCI_header_type_mask) == PCI_header_type_generic) {
		node.subsystem_vendor = info.u.h0.subsystem_vendor_id;
		node.subsystem_device = info.u.h0.subsystem_id;
	}
	return true;
}


static void
read_drm_nodes()
{
	sDrmNodeCount = 0;
	int dir = _kern_open_dir(-1, "/dev/dri");
	if (dir < 0)
		return;
	char buffer[sizeof(struct dirent) + B_FILE_NAME_LENGTH];
	struct dirent* entry = (struct dirent*)buffer;
	while (sDrmNodeCount < kMaxDrmNodes
		&& _kern_read_dir(dir, entry, sizeof(buffer), 1) == 1) {
		uint32 minor;
		if (strncmp(entry->d_name, "renderD", 7) != 0
			|| !parse_index(entry->d_name + 7, &minor) || minor < 128
			|| minor > 191)
			continue;
		renguin_drm_node& node = sDrmNodes[sDrmNodeCount];
		memset(&node, 0, sizeof(node));
		node.minor = minor;

		char path[64];
		snprintf(path, sizeof(path), "/dev/dri/%s", entry->d_name);
		int fd = _kern_open(-1, path, O_RDWR, 0);
		if (fd >= 0) {
			char unique[64] = "";
			linux_drm_unique request = { sizeof(unique) - 1,
				(uint64)(addr_t)unique };
			if (_kern_ioctl(fd, LINUX_DRM_IOCTL_GET_UNIQUE, &request,
					sizeof(request)) == B_OK
				&& request.unique_len < sizeof(unique)) {
				unique[request.unique_len] = '\0';
				node_pci(unique, node);
			}
			_kern_close(fd);
		}
		sDrmNodeCount++;
	}
	_kern_close(dir);
}


/*!	The render nodes, read again at most once a second: a path walk in /sys
	asks for them at every step.
*/
int32
renguin_drm_nodes(renguin_drm_node* nodes, int32 maxCount)
{
	MutexLocker locker(sDrmNodesLock);
	bigtime_t now = system_time();
	if (sDrmNodesRead == 0 || now - sDrmNodesRead > 1000000) {
		read_drm_nodes();
		sDrmNodesRead = now;
	}
	int32 count = min_c(sDrmNodeCount, maxCount);
	memcpy(nodes, sDrmNodes, sizeof(renguin_drm_node) * count);
	return count;
}


bool
renguin_drm_find_node(uint32 minor, renguin_drm_node* _node)
{
	renguin_drm_node nodes[kMaxDrmNodes];
	int32 count = renguin_drm_nodes(nodes, kMaxDrmNodes);
	for (int32 i = 0; i < count; i++) {
		if (nodes[i].minor == minor) {
			*_node = nodes[i];
			return true;
		}
	}
	return false;
}


//! The directory below /sys/devices that holds \a node's drm/ directory.
void
renguin_drm_node_parent(const renguin_drm_node& node, char* path, size_t size)
{
	if (node.pci)
		snprintf(path, size, "pci0000:00/%s", node.slot);
	else
		strlcpy(path, "virtual", size);
}
