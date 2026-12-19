/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	/dev/dri/renderD191: a render node without a GPU, for the harness
	(GPU item step 2, docs/design/gpu-stack.md "Render nodes for Linux
	programs"). Like Linux's vgem without buffers: it answers
	DRM_IOCTL_VERSION and DRM_IOCTL_GET_CAP, and the sync object requests
	go to generic/syncobj/v2 with one handle table per open descriptor, as
	a GPU driver's render node does. 191 is the last render minor, so a
	real GPU's node (128 and up) is never taken.

	Written from Linux's uapi (<drm/drm.h>: struct drm_version,
	struct drm_get_cap and their numbers; drm_copy_field()'s length rule);
	no Linux code.
*/


#include <Drivers.h>
#include <KernelExport.h>
#include <kernel.h>

#include <stdio.h>
#include <string.h>

#include <PCI.h>

#include <drm/drm_syncobj.h>
#include <syncobj_module.h>


#define DEVICE_NAME "dri/renderD191"


// <drm/drm.h>, x86_64 and other LP64 layouts
struct linux_drm_version {
	int32	version_major;
	int32	version_minor;
	int32	version_patchlevel;
	uint32	_pad;
	uint64	name_len;
	uint64	name;
	uint64	date_len;
	uint64	date;
	uint64	desc_len;
	uint64	desc;
};

struct linux_drm_get_cap {
	uint64	capability;
	uint64	value;
};

#define LINUX_DRM_IOCTL_VERSION	_LINUX_IOWR('d', 0x00, \
	struct linux_drm_version)
struct linux_drm_unique {
	uint64	unique_len;
	uint64	unique;
};

#define LINUX_DRM_IOCTL_GET_UNIQUE	_LINUX_IOWR('d', 0x01, \
	struct linux_drm_unique)
#define LINUX_DRM_IOCTL_GET_CAP	_LINUX_IOWR('d', 0x0c, \
	struct linux_drm_get_cap)

#define LINUX_DRM_CAP_PRIME				0x05
#define LINUX_DRM_CAP_SYNCOBJ			0x13
#define LINUX_DRM_CAP_SYNCOBJ_TIMELINE	0x14


int32 api_version = B_CUR_DRIVER_API_VERSION;

static syncobj_module_info* sSyncObj;


static status_t
copy_out(void* to, const void* from, size_t size, bool user)
{
	if (user)
		return user_memcpy(to, from, size);
	memcpy(to, from, size);
	return B_OK;
}


//! drm_copy_field(): copies what fits, reports the whole length
static status_t
copy_field(uint64* length, uint64 address, const char* value, bool user)
{
	size_t valueLength = strlen(value);
	if (*length != 0 && address != 0) {
		size_t size = min_c(*length, (uint64)valueLength);
		if (user && !IS_USER_ADDRESS((void*)(addr_t)address))
			return B_BAD_ADDRESS;
		if (copy_out((void*)(addr_t)address, value, size, user) != B_OK)
			return B_BAD_ADDRESS;
	}
	*length = valueLength;
	return B_OK;
}


static status_t
drm_test_open(const char* name, uint32 flags, void** _cookie)
{
	return sSyncObj->open_file((syncobj_file**)_cookie);
}


static status_t
drm_test_close(void* cookie)
{
	return B_OK;
}


static status_t
drm_test_free(void* cookie)
{
	sSyncObj->close_file((syncobj_file*)cookie);
	return B_OK;
}


static status_t
drm_test_control(void* cookie, uint32 op, void* buffer, size_t length)
{
	bool user = IS_USER_ADDRESS(buffer);

	if (op == LINUX_DRM_IOCTL_VERSION) {
		linux_drm_version version;
		if ((user ? user_memcpy(&version, buffer, sizeof(version))
				: (memcpy(&version, buffer, sizeof(version)), B_OK)) != B_OK)
			return B_BAD_ADDRESS;
		version.version_major = 1;
		version.version_minor = 0;
		version.version_patchlevel = 0;
		if (copy_field(&version.name_len, version.name, "renga_drm_test",
				user) != B_OK
			|| copy_field(&version.date_len, version.date, "20261219", user)
				!= B_OK
			|| copy_field(&version.desc_len, version.desc,
				"Renga render node without a GPU (harness)", user) != B_OK)
			return B_BAD_ADDRESS;
		return copy_out(buffer, &version, sizeof(version), user);
	}

	if (op == LINUX_DRM_IOCTL_GET_UNIQUE) {
		// The bus id of the machine's first display controller, so /sys
		// can show this node on a PCI device as a GPU's would be (QEMU's
		// VGA or virtio-gpu); without one, an empty id (not on PCI).
		char unique[32] = "";
		pci_module_info* pci;
		if (get_module(B_PCI_MODULE_NAME, (module_info**)&pci) == B_OK) {
			pci_info info;
			for (int32 i = 0; pci->get_nth_pci_info(i, &info) == B_OK; i++) {
				if (info.class_base == PCI_display) {
					snprintf(unique, sizeof(unique), "pci:0000:%02x:%02x.%x",
						info.bus, info.device, info.function);
					break;
				}
			}
			put_module(B_PCI_MODULE_NAME);
		}
		linux_drm_unique request;
		if ((user ? user_memcpy(&request, buffer, sizeof(request))
				: (memcpy(&request, buffer, sizeof(request)), B_OK)) != B_OK)
			return B_BAD_ADDRESS;
		if (copy_field(&request.unique_len, request.unique, unique, user)
				!= B_OK)
			return B_BAD_ADDRESS;
		return copy_out(buffer, &request, sizeof(request), user);
	}

	if (op == LINUX_DRM_IOCTL_GET_CAP) {
		linux_drm_get_cap cap;
		if ((user ? user_memcpy(&cap, buffer, sizeof(cap))
				: (memcpy(&cap, buffer, sizeof(cap)), B_OK)) != B_OK)
			return B_BAD_ADDRESS;
		switch (cap.capability) {
			case LINUX_DRM_CAP_SYNCOBJ:
			case LINUX_DRM_CAP_SYNCOBJ_TIMELINE:
				cap.value = 1;
				break;
			case LINUX_DRM_CAP_PRIME:
				cap.value = 0;
					// no buffers to share
				break;
			default:
				return B_BAD_VALUE;
					// EINVAL, as Linux for an unknown capability
		}
		return copy_out(buffer, &cap, sizeof(cap), user);
	}

	// sync objects, as a GPU driver's node forwards them
	if (sSyncObj->is_syncobj_ioctl(op))
		return sSyncObj->ioctl((syncobj_file*)cookie, op, buffer, length);

	return B_DEV_INVALID_IOCTL;
}


static status_t
drm_test_read(void* cookie, off_t position, void* buffer, size_t* _length)
{
	*_length = 0;
	return B_NOT_ALLOWED;
}


static status_t
drm_test_write(void* cookie, off_t position, const void* buffer,
	size_t* _length)
{
	*_length = 0;
	return B_NOT_ALLOWED;
}


static device_hooks sDeviceHooks = {
	&drm_test_open,
	&drm_test_close,
	&drm_test_free,
	&drm_test_control,
	&drm_test_read,
	&drm_test_write,
	NULL,	// select
	NULL,	// deselect
	NULL,	// readv
	NULL	// writev
};


status_t
init_hardware()
{
	return B_OK;
}


status_t
init_driver()
{
	return get_module(B_SYNCOBJ_MODULE_V2_NAME, (module_info**)&sSyncObj);
}


void
uninit_driver()
{
	put_module(B_SYNCOBJ_MODULE_V2_NAME);
}


const char**
publish_devices()
{
	static const char* devices[] = { DEVICE_NAME, NULL };
	return devices;
}


device_hooks*
find_device(const char* name)
{
	return &sDeviceHooks;
}
