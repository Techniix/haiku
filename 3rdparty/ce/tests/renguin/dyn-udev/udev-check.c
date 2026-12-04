/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * libudev on Renguin's /sys and uevents (batch 17, roadmap R8): the Linux
 * root's libudev (Alpine's libudev-zero) loaded as SDL loads it, with
 * dlopen(). Linked against musl only (the library is musl's). Built
 * without kernel headers: the uinput and libudev declarations it needs are
 * below. One line per part that worked, then "ok".
 *
 *  load            dlopen("libudev.so.1") and its functions
 *  monitor_add     a uinput pad made after udev_monitor_enable_receiving()
 *                  arrives on the "udev" monitor as "add" of
 *                  /dev/input/event<N> with ID_INPUT_JOYSTICK=1
 *  enumerate       udev_enumerate on subsystem "input" lists it; its parent
 *                  input<N> has the pad's name as sysattr "name"
 *  devnum          udev_device_new_from_devnum('c', stat().st_rdev) finds
 *                  the same device
 *  monitor_remove  destroying the pad arrives as "remove"
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>


#define CHECK(condition, ...) \
	do { \
		if (!(condition)) { \
			printf("FAIL %s:%d: ", __func__, __LINE__); \
			printf(__VA_ARGS__); \
			printf(" (errno %d %s)\n", errno, strerror(errno)); \
			exit(1); \
		} \
	} while (0)


// <linux/input.h> and <linux/uinput.h>
struct input_id {
	uint16_t bustype, vendor, product, version;
};
struct input_absinfo {
	int32_t value, minimum, maximum, fuzz, flat, resolution;
};
struct uinput_setup {
	struct input_id id;
	char name[80];
	uint32_t ff_effects_max;
};
struct uinput_abs_setup {
	uint16_t code;
	struct input_absinfo absinfo;
};
#define EV_KEY			0x01
#define EV_ABS			0x03
#define BTN_SOUTH		0x130
#define BTN_EAST		0x131
#define BTN_START		0x13b
#define ABS_X			0x00
#define ABS_Y			0x01
#define BUS_USB			0x03
#define UI_DEV_CREATE	_IO('U', 1)
#define UI_DEV_DESTROY	_IO('U', 2)
#define UI_DEV_SETUP	_IOW('U', 3, struct uinput_setup)
#define UI_ABS_SETUP	_IOW('U', 4, struct uinput_abs_setup)
#define UI_SET_EVBIT	_IOW('U', 100, int)
#define UI_SET_KEYBIT	_IOW('U', 101, int)
#define UI_SET_ABSBIT	_IOW('U', 103, int)
#define UI_GET_SYSNAME(length)	_IOC(_IOC_READ, 'U', 44, length)

// <libudev.h>
struct udev;
struct udev_device;
struct udev_monitor;
struct udev_enumerate;
struct udev_list_entry;

static struct udev* (*udev_new)(void);
static struct udev_monitor* (*udev_monitor_new_from_netlink)(struct udev*,
	const char*);
static int (*udev_monitor_filter_add_match_subsystem_devtype)(
	struct udev_monitor*, const char*, const char*);
static int (*udev_monitor_enable_receiving)(struct udev_monitor*);
static int (*udev_monitor_get_fd)(struct udev_monitor*);
static struct udev_device* (*udev_monitor_receive_device)(
	struct udev_monitor*);
static const char* (*udev_device_get_action)(struct udev_device*);
static const char* (*udev_device_get_devnode)(struct udev_device*);
static const char* (*udev_device_get_syspath)(struct udev_device*);
static const char* (*udev_device_get_subsystem)(struct udev_device*);
static const char* (*udev_device_get_property_value)(struct udev_device*,
	const char*);
static const char* (*udev_device_get_sysattr_value)(struct udev_device*,
	const char*);
static struct udev_device* (*udev_device_get_parent_with_subsystem_devtype)(
	struct udev_device*, const char*, const char*);
static struct udev_device* (*udev_device_new_from_syspath)(struct udev*,
	const char*);
static struct udev_device* (*udev_device_new_from_devnum)(struct udev*, char,
	dev_t);
static struct udev_device* (*udev_device_unref)(struct udev_device*);
static struct udev_enumerate* (*udev_enumerate_new)(struct udev*);
static int (*udev_enumerate_add_match_subsystem)(struct udev_enumerate*,
	const char*);
static int (*udev_enumerate_scan_devices)(struct udev_enumerate*);
static struct udev_list_entry* (*udev_enumerate_get_list_entry)(
	struct udev_enumerate*);
static struct udev_list_entry* (*udev_list_entry_get_next)(
	struct udev_list_entry*);
static const char* (*udev_list_entry_get_name)(struct udev_list_entry*);


static void*
symbol(void* library, const char* name)
{
	void* address = dlsym(library, name);
	CHECK(address != NULL, "dlsym %s", name);
	return address;
}


#define LOAD(name) *(void**)&name = symbol(library, #name)


static void
load(void)
{
	void* library = dlopen("libudev.so.1", RTLD_NOW);
	CHECK(library != NULL, "dlopen libudev.so.1: %s", dlerror());
	LOAD(udev_new);
	LOAD(udev_monitor_new_from_netlink);
	LOAD(udev_monitor_filter_add_match_subsystem_devtype);
	LOAD(udev_monitor_enable_receiving);
	LOAD(udev_monitor_get_fd);
	LOAD(udev_monitor_receive_device);
	LOAD(udev_device_get_action);
	LOAD(udev_device_get_devnode);
	LOAD(udev_device_get_syspath);
	LOAD(udev_device_get_subsystem);
	LOAD(udev_device_get_property_value);
	LOAD(udev_device_get_sysattr_value);
	LOAD(udev_device_get_parent_with_subsystem_devtype);
	LOAD(udev_device_new_from_syspath);
	LOAD(udev_device_new_from_devnum);
	LOAD(udev_device_unref);
	LOAD(udev_enumerate_new);
	LOAD(udev_enumerate_add_match_subsystem);
	LOAD(udev_enumerate_scan_devices);
	LOAD(udev_enumerate_get_list_entry);
	LOAD(udev_list_entry_get_next);
	LOAD(udev_list_entry_get_name);
	printf("load\n");
}


//! Waits for \a action of \a devnode on the monitor; the device, or NULL.
static struct udev_device*
wait_for(struct udev_monitor* monitor, const char* action,
	const char* devnode)
{
	int fd = udev_monitor_get_fd(monitor);
	for (int round = 0; round < 50; round++) {
		struct pollfd poller = { fd, POLLIN, 0 };
		if (poll(&poller, 1, 200) != 1)
			continue;
		struct udev_device* device;
		while ((device = udev_monitor_receive_device(monitor)) != NULL) {
			const char* deviceAction = udev_device_get_action(device);
			const char* node = udev_device_get_devnode(device);
			if (deviceAction != NULL && strcmp(deviceAction, action) == 0
				&& node != NULL && strcmp(node, devnode) == 0) {
				return device;
			}
			udev_device_unref(device);
		}
	}
	return NULL;
}


static int
make_pad(char* sysname, size_t size)
{
	int pad = open("/dev/uinput", O_RDWR | O_CLOEXEC);
	CHECK(pad >= 0, "open /dev/uinput");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_KEY) == 0, "UI_SET_EVBIT");
	CHECK(ioctl(pad, UI_SET_EVBIT, EV_ABS) == 0, "UI_SET_EVBIT");
	int buttons[] = { BTN_SOUTH, BTN_EAST, BTN_START };
	for (size_t i = 0; i < 3; i++)
		CHECK(ioctl(pad, UI_SET_KEYBIT, buttons[i]) == 0, "UI_SET_KEYBIT");
	int axes[] = { ABS_X, ABS_Y };
	for (size_t i = 0; i < 2; i++) {
		CHECK(ioctl(pad, UI_SET_ABSBIT, axes[i]) == 0, "UI_SET_ABSBIT");
		struct uinput_abs_setup setup;
		memset(&setup, 0, sizeof(setup));
		setup.code = axes[i];
		setup.absinfo.minimum = -32768;
		setup.absinfo.maximum = 32767;
		CHECK(ioctl(pad, UI_ABS_SETUP, &setup) == 0, "UI_ABS_SETUP");
	}
	struct uinput_setup setup;
	memset(&setup, 0, sizeof(setup));
	setup.id.bustype = BUS_USB;
	setup.id.vendor = 0x045e;
	setup.id.product = 0x028e;
	setup.id.version = 0x0110;
	strcpy(setup.name, "Renguin udev pad");
	CHECK(ioctl(pad, UI_DEV_SETUP, &setup) == 0, "UI_DEV_SETUP");
	CHECK(ioctl(pad, UI_DEV_CREATE) == 0, "UI_DEV_CREATE");
	CHECK(ioctl(pad, UI_GET_SYSNAME(size), sysname) >= 0
		&& strncmp(sysname, "input", 5) == 0, "UI_GET_SYSNAME");
	return pad;
}


int
main(void)
{
	setvbuf(stdout, NULL, _IONBF, 0);
	load();

	struct udev* udev = udev_new();
	CHECK(udev != NULL, "udev_new");
	struct udev_monitor* monitor = udev_monitor_new_from_netlink(udev, "udev");
	CHECK(monitor != NULL, "udev_monitor_new_from_netlink");
	udev_monitor_filter_add_match_subsystem_devtype(monitor, "input", NULL);
	CHECK(udev_monitor_enable_receiving(monitor) == 0,
		"udev_monitor_enable_receiving");

	char sysname[32] = "";
	int pad = make_pad(sysname, sizeof(sysname));
	int index = atoi(sysname + 5);
	char devnode[64];
	snprintf(devnode, sizeof(devnode), "/dev/input/event%d", index);

	struct udev_device* added = wait_for(monitor, "add", devnode);
	CHECK(added != NULL, "no \"add\" of %s", devnode);
	const char* value = udev_device_get_subsystem(added);
	CHECK(value != NULL && strcmp(value, "input") == 0, "subsystem %s",
		value);
	value = udev_device_get_property_value(added, "ID_INPUT_JOYSTICK");
	CHECK(value != NULL && strcmp(value, "1") == 0, "ID_INPUT_JOYSTICK %s",
		value);
	udev_device_unref(added);
	printf("monitor_add\n");

	struct udev_enumerate* enumerate = udev_enumerate_new(udev);
	CHECK(enumerate != NULL, "udev_enumerate_new");
	udev_enumerate_add_match_subsystem(enumerate, "input");
	CHECK(udev_enumerate_scan_devices(enumerate) == 0,
		"udev_enumerate_scan_devices");
	char syspath[256] = "";
	for (struct udev_list_entry* entry
			= udev_enumerate_get_list_entry(enumerate);
			entry != NULL; entry = udev_list_entry_get_next(entry)) {
		struct udev_device* device = udev_device_new_from_syspath(udev,
			udev_list_entry_get_name(entry));
		if (device == NULL)
			continue;
		const char* node = udev_device_get_devnode(device);
		if (node != NULL && strcmp(node, devnode) == 0) {
			snprintf(syspath, sizeof(syspath), "%s",
				udev_device_get_syspath(device));
			struct udev_device* parent
				= udev_device_get_parent_with_subsystem_devtype(device,
					"input", NULL);
			CHECK(parent != NULL, "no parent of %s", syspath);
			const char* name = udev_device_get_sysattr_value(parent, "name");
			CHECK(name != NULL
				&& strncmp(name, "Renguin udev pad", 16) == 0, "name %s",
				name);
		}
		udev_device_unref(device);
	}
	CHECK(syspath[0] != '\0', "%s not enumerated", devnode);
	printf("enumerate\n");

	struct stat st;
	CHECK(stat(devnode, &st) == 0, "stat %s", devnode);
	struct udev_device* byNumber = udev_device_new_from_devnum(udev, 'c',
		st.st_rdev);
	CHECK(byNumber != NULL
		&& strcmp(udev_device_get_syspath(byNumber), syspath) == 0,
		"udev_device_new_from_devnum");
	udev_device_unref(byNumber);
	printf("devnum\n");

	CHECK(ioctl(pad, UI_DEV_DESTROY) == 0, "UI_DEV_DESTROY");
	struct udev_device* removed = wait_for(monitor, "remove", devnode);
	CHECK(removed != NULL, "no \"remove\" of %s", devnode);
	udev_device_unref(removed);
	printf("monitor_remove\n");
	close(pad);
	printf("ok\n");
	return 0;
}
