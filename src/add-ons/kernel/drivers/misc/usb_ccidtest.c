/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	Driver choice test drivers for USB (docs/design/driver-choice.md,
	sections 4.2 and 7.1): two drivers for QEMU's usb-ccid smartcard reader
	(08e6:4433, one interface of class 0x0b), which no other Renga driver
	claims.
	- usb_ccidtest (this file): a default, matched by the device's IDs (the
	  device as a whole).
	- usb_ccidtest_alt (usb_ccidtest_alt.c, built from this file with
	  CCIDTEST_ALTERNATIVE): an alternative, matched by the interface class,
	  so it is offered interface 0 and claims nothing unless chosen.
	Each publishes misc/<name>/<n> for every device it is given; reading one
	returns "<name> <usb id>". Harness images only (3rdparty/ce/Jamfile);
	the driver_choice suite plugs the device in and out through the harness
	("CE-HOST usb_ccid add|remove").
*/


#include <stdio.h>
#include <string.h>

#include <Drivers.h>
#include <KernelExport.h>
#include <USB3.h>
#include <lock.h>

#include <driver_choice_info.h>


#ifdef CCIDTEST_ALTERNATIVE
#	define DRIVER_NAME	"usb_ccidtest_alt"
#else
#	define DRIVER_NAME	"usb_ccidtest"
#endif
#define CCID_VENDOR_ID	0x08e6
#define CCID_PRODUCT_ID	0x4433
#define CCID_CLASS		0x0b
#define MAX_DEVICES		4


int32 api_version = B_CUR_DRIVER_API_VERSION;

driver_choice_info driver_choice = {
	DRIVER_CHOICE_INFO_VERSION,
	"native",
	"1.0-test",
#ifdef CCIDTEST_ALTERNATIVE
	true		// alternative: claims nothing unless chosen
#else
	false
#endif
};

static usb_module_info* sUSB = NULL;
static mutex sLock = MUTEX_INITIALIZER(DRIVER_NAME);
static usb_device sDevices[MAX_DEVICES];
static bool sUsed[MAX_DEVICES];
static char* sNames[MAX_DEVICES + 1];
static char sNameBuffers[MAX_DEVICES][48];


static status_t
device_added(usb_device device, void** _cookie)
{
	mutex_lock(&sLock);
	for (int32 i = 0; i < MAX_DEVICES; i++) {
		if (sUsed[i])
			continue;
		sUsed[i] = true;
		sDevices[i] = device;
		*_cookie = (void*)(addr_t)(i + 1);
		mutex_unlock(&sLock);
		dprintf(DRIVER_NAME ": device %" B_PRIu32 " added as %" B_PRId32 "\n",
			device, i);
		return B_OK;
	}
	mutex_unlock(&sLock);
	return B_NO_MEMORY;
}


static status_t
device_removed(void* cookie)
{
	int32 index = (int32)(addr_t)cookie - 1;
	if (index < 0 || index >= MAX_DEVICES)
		return B_BAD_VALUE;
	mutex_lock(&sLock);
	sUsed[index] = false;
	mutex_unlock(&sLock);
	dprintf(DRIVER_NAME ": device %" B_PRId32 " removed\n", index);
	return B_OK;
}


static usb_notify_hooks sHooks = {
	&device_added,
	&device_removed
};


status_t
init_hardware(void)
{
	return B_OK;
}


status_t
init_driver(void)
{
	if (get_module(B_USB_MODULE_NAME, (module_info**)&sUSB) != B_OK)
		return ENODEV;

#ifdef CCIDTEST_ALTERNATIVE
	static usb_support_descriptor sSupport = {
		CCID_CLASS, 0, 0, 0, 0
	};
#else
	static usb_support_descriptor sSupport = {
		0, 0, 0, CCID_VENDOR_ID, CCID_PRODUCT_ID
	};
#endif
	sUSB->register_driver(DRIVER_NAME, &sSupport, 1, NULL);
	sUSB->install_notify(DRIVER_NAME, &sHooks);
	return B_OK;
}


void
uninit_driver(void)
{
	sUSB->uninstall_notify(DRIVER_NAME);
	put_module(B_USB_MODULE_NAME);
}


static status_t
ccid_open(const char* name, uint32 flags, void** _cookie)
{
	// "misc/<name>/<n>" with a single digit n (the kernel has no sscanf)
	static const char kPrefix[] = "misc/" DRIVER_NAME "/";
	if (strncmp(name, kPrefix, sizeof(kPrefix) - 1) != 0
		|| name[sizeof(kPrefix) - 1] < '0'
		|| name[sizeof(kPrefix) - 1] >= '0' + MAX_DEVICES
		|| name[sizeof(kPrefix)] != '\0')
		return B_ENTRY_NOT_FOUND;
	int32 index = name[sizeof(kPrefix) - 1] - '0';
	mutex_lock(&sLock);
	bool used = sUsed[index];
	mutex_unlock(&sLock);
	if (!used)
		return ENODEV;
	*_cookie = (void*)(addr_t)index;
	return B_OK;
}


static status_t
ccid_close(void* cookie)
{
	return B_OK;
}


static status_t
ccid_free(void* cookie)
{
	return B_OK;
}


static status_t
ccid_read(void* cookie, off_t position, void* buffer, size_t* _length)
{
	int32 index = (int32)(addr_t)cookie;
	char text[64];
	mutex_lock(&sLock);
	int length = snprintf(text, sizeof(text), DRIVER_NAME " %" B_PRIu32 "\n",
		sDevices[index]);
	mutex_unlock(&sLock);
	if (position >= length) {
		*_length = 0;
		return B_OK;
	}
	size_t count = min_c(*_length, (size_t)(length - position));
	if (user_memcpy(buffer, text + position, count) != B_OK)
		return B_BAD_ADDRESS;
	*_length = count;
	return B_OK;
}


static status_t
ccid_write(void* cookie, off_t position, const void* buffer, size_t* _length)
{
	*_length = 0;
	return B_NOT_ALLOWED;
}


static status_t
ccid_control(void* cookie, uint32 op, void* buffer, size_t length)
{
	return B_DEV_INVALID_IOCTL;
}


const char**
publish_devices(void)
{
	int32 count = 0;
	mutex_lock(&sLock);
	for (int32 i = 0; i < MAX_DEVICES; i++) {
		if (!sUsed[i])
			continue;
		snprintf(sNameBuffers[i], sizeof(sNameBuffers[i]),
			"misc/" DRIVER_NAME "/%" B_PRId32, i);
		sNames[count++] = sNameBuffers[i];
	}
	mutex_unlock(&sLock);
	sNames[count] = NULL;
	return (const char**)sNames;
}


device_hooks*
find_device(const char* name)
{
	static device_hooks hooks = {
		ccid_open, ccid_close, ccid_free, ccid_control, ccid_read,
		ccid_write, NULL, NULL, NULL, NULL
	};
	return &hooks;
}
