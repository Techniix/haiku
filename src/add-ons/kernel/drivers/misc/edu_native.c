/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	Driver choice test driver (docs/design/driver-choice.md, section 7): a
	native legacy driver for QEMU's edu device (1234:11e8), declared as an
	alternative to LinuxKPI's lkpi_pcitest, which is the default. It runs a
	device only where the driver policy chooses it. It reserves every edu
	device the policy allows and publishes misc/edu_native/<n> for each;
	reading one returns the device's PCI location ("<bus>:<dev>.<fn>").
	Harness images only (3rdparty/ce/Jamfile).
*/


#include <stdio.h>
#include <string.h>

#include <Drivers.h>
#include <KernelExport.h>
#include <PCI.h>

#include <driver_choice.h>


#define DRIVER_NAME		"edu_native"
#define EDU_VENDOR_ID	0x1234
#define EDU_DEVICE_ID	0x11e8
#define MAX_DEVICES		4


int32 api_version = B_CUR_DRIVER_API_VERSION;

/* The copy in the user's add-ons (edu_native_user/) has its own version,
 * so the driver_choice test can tell which copy runs. */
#ifndef EDU_NATIVE_VERSION
#	define EDU_NATIVE_VERSION	"1.0-test"
#endif

driver_choice_info driver_choice = {
	DRIVER_CHOICE_INFO_VERSION,
	"native",
	EDU_NATIVE_VERSION,
	true		// alternative: claims nothing unless chosen
};

static pci_module_info* sPCI = NULL;
static pci_info sDevices[MAX_DEVICES];
static int32 sDeviceCount = 0;
static char* sNames[MAX_DEVICES + 1];
static char sNameBuffers[MAX_DEVICES][32];


static void
release_devices(void)
{
	for (int32 i = 0; i < sDeviceCount; i++) {
		sPCI->unreserve_device(sDevices[i].bus, sDevices[i].device,
			sDevices[i].function, DRIVER_NAME, NULL);
	}
	sDeviceCount = 0;
}


status_t
init_hardware(void)
{
	return B_OK;
}


status_t
init_driver(void)
{
	if (get_module(B_PCI_MODULE_NAME, (module_info**)&sPCI) != B_OK)
		return ENODEV;

	pci_info info;
	for (int32 index = 0; sDeviceCount < MAX_DEVICES
			&& sPCI->get_nth_pci_info(index, &info) == B_OK; index++) {
		if (info.vendor_id != EDU_VENDOR_ID || info.device_id != EDU_DEVICE_ID)
			continue;
		status_t status = sPCI->reserve_device(info.bus, info.device,
			info.function, DRIVER_NAME, NULL);
		if (status != B_OK) {
			dprintf(DRIVER_NAME ": %02x:%02x.%x not ours: %s\n", info.bus,
				info.device, info.function, strerror(status));
			continue;
		}
		sDevices[sDeviceCount] = info;
		snprintf(sNameBuffers[sDeviceCount], sizeof(sNameBuffers[0]),
			"misc/" DRIVER_NAME "/%" B_PRId32, sDeviceCount);
		sNames[sDeviceCount] = sNameBuffers[sDeviceCount];
		sDeviceCount++;
	}
	sNames[sDeviceCount] = NULL;

	if (sDeviceCount == 0) {
		put_module(B_PCI_MODULE_NAME);
		sPCI = NULL;
		return ENODEV;
	}
	dprintf(DRIVER_NAME ": runs %" B_PRId32 " device(s)\n", sDeviceCount);
	return B_OK;
}


void
uninit_driver(void)
{
	if (sPCI == NULL)
		return;
	release_devices();
	put_module(B_PCI_MODULE_NAME);
	sPCI = NULL;
}


static int32
device_index(const char* name)
{
	for (int32 i = 0; i < sDeviceCount; i++) {
		if (strcmp(name, sNames[i]) == 0)
			return i;
	}
	return -1;
}


static status_t
edu_open(const char* name, uint32 flags, void** _cookie)
{
	int32 index = device_index(name);
	if (index < 0)
		return B_ENTRY_NOT_FOUND;
	*_cookie = &sDevices[index];
	return B_OK;
}


static status_t
edu_close(void* cookie)
{
	return B_OK;
}


static status_t
edu_free(void* cookie)
{
	return B_OK;
}


static status_t
edu_read(void* cookie, off_t position, void* buffer, size_t* _length)
{
	const pci_info* info = (const pci_info*)cookie;
	char text[32];
	int length = snprintf(text, sizeof(text), "%02x:%02x.%x\n", info->bus,
		info->device, info->function);
	if (position >= length) {
		*_length = 0;
		return B_OK;
	}
	size_t count = length - position;
	if (count > *_length)
		count = *_length;
	if (user_memcpy(buffer, text + position, count) != B_OK)
		return B_BAD_ADDRESS;
	*_length = count;
	return B_OK;
}


static status_t
edu_write(void* cookie, off_t position, const void* buffer, size_t* _length)
{
	*_length = 0;
	return B_NOT_ALLOWED;
}


/* Test hook (driver choice, one driver per device): try to reserve the PCI
 * device at the bus/device/function in arg (uint8[3]) and release it again
 * at once if that worked. Returns the reservation's status. */
#define EDU_NATIVE_TRY_RESERVE	0x45445501

static status_t
edu_control(void* cookie, uint32 op, void* arg, size_t length)
{
	if (op == EDU_NATIVE_TRY_RESERVE) {
		uint8 location[3];
		if (length < sizeof(location)
			|| user_memcpy(location, arg, sizeof(location)) != B_OK)
			return B_BAD_VALUE;
		status_t status = sPCI->reserve_device(location[0], location[1],
			location[2], DRIVER_NAME, NULL);
		dprintf(DRIVER_NAME ": try reserve %02x:%02x.%x: %s\n", location[0],
			location[1], location[2], strerror(status));
		if (status == B_OK) {
			sPCI->unreserve_device(location[0], location[1], location[2],
				DRIVER_NAME, NULL);
		}
		return status;
	}
	return B_DEV_INVALID_IOCTL;
}


const char**
publish_devices(void)
{
	return (const char**)sNames;
}


device_hooks*
find_device(const char* name)
{
	static device_hooks hooks = {
		edu_open,
		edu_close,
		edu_free,
		edu_control,
		edu_read,
		edu_write,
	};
	return &hooks;
}
