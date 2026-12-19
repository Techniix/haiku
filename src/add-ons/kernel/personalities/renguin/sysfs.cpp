/*
 * Copyright 2026, Renguin contributors.
 * Distributed under the terms of the MIT License.
 *
 * A Linux /sys, generated on demand, and the uevents of
 * NETLINK_KOBJECT_UEVENT (batch 17, roadmap R8;
 * docs/design/renguin-completion.md, docs/design/renguin-security-model.md
 * section 4.6).
 *
 * Model: FreeBSD's linsysfs (sys/compat/linsysfs, linsysfs.c and
 * linsysfs_net.c, BSD-2-Clause; read at 1a59c35f and 349fcf07), which
 * builds the same kind of tree on pseudofs: dev/char, devices/system/cpu
 * with online, possible and present, class/net with its attributes. No
 * code is taken from it (Renguin has no pseudofs: procfs.cpp's descriptors
 * and path hooks serve /sys as they serve /proc); the formats are Linux's
 * own (drivers/input/input.c, drivers/base/core.c, net-sysfs.c), written
 * from their documented output.
 *
 * The tree (canonical paths; the class/, bus/ and dev/ entries are
 * relative links into devices/, as on Linux):
 *
 *   block/                       empty (no block devices are shown)
 *   bus/usb/devices/<name>       -> devices/usb/<name>
 *   class/input/input<N>         -> devices/virtual/input/input<N>
 *   class/input/event<N>         -> devices/virtual/input/input<N>/event<N>
 *   class/sound/card<N>          -> devices/virtual/sound/card<N>
 *   class/video4linux/           empty until V4L2 (R11)
 *   class/net/<if>               -> devices/virtual/net/<if>
 *   dev/block/                   empty
 *   dev/char/<major>:<minor>     -> the input event node's device
 *   devices/system/cpu/          online, possible, present, kernel_max,
 *                                cpu<N>/{online,uevent,topology/...}
 *   devices/virtual/input/input<N>/  name, phys, uniq, uevent,
 *                                properties, modalias, id/, capabilities/,
 *                                subsystem, event<N>/{dev,uevent,device,
 *                                subsystem}
 *   devices/virtual/net/<if>/    address, addr_len, flags, ifindex, iflink,
 *                                mtu, type, operstate, carrier,
 *                                tx_queue_len, uevent, subsystem
 *   devices/virtual/sound/card<N>/  id, number, uevent, subsystem
 *   devices/usb/<name>/          idVendor, idProduct, bcdDevice, bcdUSB,
 *                                bDeviceClass, bDeviceSubClass,
 *                                bDeviceProtocol, bMaxPacketSize0,
 *                                bNumConfigurations, busnum, devnum,
 *                                devpath, speed, descriptors, uevent,
 *                                subsystem
 *
 * Sources: input devices are the gamepad core's pads (generic/gamepad,
 * F-42: hardware pads and uinput devices, /dev/input/event<N>); USB
 * devices the USB stack's tree (get_nth_roothub(), get_nth_child());
 * sound cards Haiku's multi-audio nodes (/dev/audio/hmulti); interfaces
 * net.cpp's list (the names NETLINK_ROUTE gives); CPUs the scheduler's.
 * Nothing is cached for reading: every open() reads the source again.
 *
 * Device numbers: "dev" and the dev/char names are the numbers stat() of
 * the node gives a Linux program (Haiku's devfs node number, split as
 * glibc's major() and minor() split it), not Linux's 13:64+N, so the two
 * always agree (libudev's udev_device_new_from_devnum()).
 *
 * Uevents (renguin_uevent_start(), on the first uevent socket that joins a
 * group): a kernel thread sends each hot-plug event as Linux formats it,
 * "ACTION@DEVPATH" and KEY=VALUE strings, to group 1 (the kernel's) and
 * group 4 (where libudev-zero listens: a device manager's rebroadcast),
 * and in udevd's "libudev" format, with the ID_INPUT* properties udevd's
 * input_id builtin would add, to group 2 (systemd's and eudev's libudev).
 * Input (the gamepad core's listener: add and remove of input<N> and
 * event<N>), USB (a notify-only USB "driver" that matches everything) and
 * sound (the card list compared again a second after each USB change).
 */


#include "renguin.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <KernelExport.h>
#include <OS.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>

#include <USB3.h>
#include <condition_variable.h>
#include <gamepad_module.h>
#include <kernel.h>
#include <lock.h>
#include <smp.h>
#include <syscalls.h>
#include <AutoDeleter.h>
#include <util/AutoLock.h>
#include <vfs.h>


//#define TRACE_SYSFS
#ifdef TRACE_SYSFS
#	define TRACE(x...) dprintf("renguin sysfs: " x)
#else
#	define TRACE(x...)
#endif


// linux_defs.h's dirent types (it is not included: its linux_dirent64
// meets the GNU compatibility headers' own, which <gamepad_module.h> needs)
#define LX_DT_UNKNOWN	0
#define LX_DT_DIR		4
#define LX_DT_REG		8
#define LX_DT_LNK		10

static const int kMaxComponents = 10;
static const int kMaxLinkHops = 8;
static const int32 kMaxSoundCards = 8;
static const int32 kMaxUSBDevices = 64;
static const int32 kMaxInterfaces = 16;


// #pragma mark - text


struct sys_text {
	char*	data;
	size_t	size;
	size_t	capacity;

	void Printf(const char* format, ...)
	{
		if (size >= capacity)
			return;
		va_list args;
		va_start(args, format);
		int length = vsnprintf(data + size, capacity - size, format, args);
		va_end(args);
		if (length < 0)
			return;
		size = min_c(size + length, capacity - 1);
	}
};


static bool
parse_number(const char* text, int32* _value)
{
	if (*text < '0' || *text > '9')
		return false;
	int64 value = 0;
	for (; *text != '\0'; text++) {
		if (*text < '0' || *text > '9')
			return false;
		value = value * 10 + (*text - '0');
		if (value > INT32_MAX)
			return false;
	}
	*_value = (int32)value;
	return true;
}


//! "<prefix><N>" with a decimal N.
static bool
parse_prefixed(const char* text, const char* prefix, int32* _value)
{
	size_t length = strlen(prefix);
	return strncmp(text, prefix, length) == 0
		&& parse_number(text + length, _value);
}


// #pragma mark - input devices (the gamepad core)


static mutex sModuleLock = MUTEX_INITIALIZER("renguin sysfs modules");
static gamepad_module_info* sGamepad = NULL;
static bool sGamepadTried = false;
static usb_module_info* sUSB = NULL;
static bool sUSBTried = false;


static gamepad_module_info*
gamepad_module()
{
	MutexLocker locker(sModuleLock);
	if (!sGamepadTried) {
		sGamepadTried = true;
		if (get_module(GAMEPAD_MODULE_NAME, (module_info**)&sGamepad) != B_OK)
			sGamepad = NULL;
	}
	return sGamepad;
}


static usb_module_info*
usb_module()
{
	MutexLocker locker(sModuleLock);
	if (!sUSBTried) {
		sUSBTried = true;
		if (get_module(B_USB_MODULE_NAME, (module_info**)&sUSB) != B_OK)
			sUSB = NULL;
	}
	return sUSB;
}


//! The pad /dev/input/event<index>, into a heap copy the caller frees.
static gamepad_device_info*
input_info(int32 index)
{
	gamepad_module_info* gamepad = gamepad_module();
	if (gamepad == NULL || index < 0 || index >= GAMEPAD_MAX_DEVICES)
		return NULL;
	gamepad_device_info* info
		= (gamepad_device_info*)malloc(sizeof(gamepad_device_info));
	if (info == NULL)
		return NULL;
	if (gamepad->get_info(index, info) != B_OK) {
		free(info);
		return NULL;
	}
	return info;
}


static bool
input_exists(int32 index)
{
	gamepad_device_info* info = input_info(index);
	free(info);
	return info != NULL;
}


/*!	The device number stat() gives a Linux program for /dev/input/event<N>
	(file.cpp's stat_to_linux() keeps the low 32 bits), split as glibc's
	major() and minor() split a dev_t.
*/
static bool
input_devnum(int32 index, uint32* _major, uint32* _minor)
{
	char path[48];
	snprintf(path, sizeof(path), "/dev/input/event%" B_PRId32, index);
	struct stat st;
	if (vfs_read_stat(-1, path, true, &st, true) != B_OK)
		return false;
	uint32 device = (uint32)st.st_rdev;
	*_major = (device >> 8) & 0xfff;
	*_minor = (device & 0xff) | ((device >> 12) & 0xfff00);
	return true;
}


//! The Linux unsigned long \a word (64 bits) of a byte bitmap.
static uint64
bitmap_word(const uint8* bits, size_t bytes, size_t word)
{
	uint64 value = 0;
	for (size_t i = 0; i < 8; i++) {
		size_t byte = word * 8 + i;
		if (byte < bytes)
			value |= (uint64)bits[byte] << (i * 8);
	}
	return value;
}


/*!	Linux's input_print_bitmap(): the words from the highest one that is
	not zero down to word 0, in hex, separated by spaces.
*/
static void
print_bitmap(sys_text& out, const uint8* bits, size_t bytes, uint32 maxBit)
{
	size_t words = max_c((size_t)(maxBit + 63) / 64, (size_t)1);
		// Linux's BITS_TO_LONGS(max)
	int32 i = (int32)words - 1;
	for (; i > 0; i--) {
		if (bits != NULL && bitmap_word(bits, bytes, i) != 0)
			break;
	}
	for (; i >= 0; i--) {
		out.Printf("%" B_PRIx64 "%s",
			bits != NULL ? bitmap_word(bits, bytes, i) : (uint64)0,
			i > 0 ? " " : "");
	}
}


static bool
test_bit(const uint8* bits, size_t bytes, uint32 bit)
{
	return bit / 8 < bytes && (bits[bit / 8] & (1 << (bit % 8))) != 0;
}


//! Linux's input_print_modalias_bits().
static void
print_modalias_bits(sys_text& out, char name, const uint8* bits,
	size_t bytes, uint32 minBit, uint32 maxBit)
{
	out.Printf("%c", name);
	if (bits == NULL)
		return;
	for (uint32 i = minBit; i < maxBit; i++) {
		if (test_bit(bits, bytes, i))
			out.Printf("%X,", i);
	}
}


//! Linux's input_print_modalias().
static void
print_modalias(sys_text& out, const gamepad_device_info& info)
{
	out.Printf("input:b%04Xv%04Xp%04Xe%04X-", info.id.bustype,
		info.id.vendor, info.id.product, info.id.version);
	print_modalias_bits(out, 'e', info.ev_bits, sizeof(info.ev_bits), 0,
		EV_MAX);
	print_modalias_bits(out, 'k', info.key_bits, sizeof(info.key_bits),
		KEY_MIN_INTERESTING, KEY_MAX);
	print_modalias_bits(out, 'r', NULL, 0, 0, REL_MAX);
	print_modalias_bits(out, 'a', info.abs_bits, sizeof(info.abs_bits), 0,
		ABS_MAX);
	print_modalias_bits(out, 'm', NULL, 0, 0, MSC_MAX);
	print_modalias_bits(out, 'l', NULL, 0, 0, LED_MAX);
	print_modalias_bits(out, 's', NULL, 0, 0, SND_MAX);
	print_modalias_bits(out, 'f', info.ff_bits, sizeof(info.ff_bits), 0,
		FF_MAX);
	print_modalias_bits(out, 'w', NULL, 0, 0, SW_MAX);
}


/*!	PR #99 review: a string a program chose (a uinput pad's name, phys and
	uniq) inside uevent text, which is split into variables at line ends:
	control characters (below 0x20, and DEL) become '?', so the string can
	never start a variable of its own in the uevent file, in the kernel's
	messages or in udevd's, which go out with the kernel's credentials.
*/
static void
print_safe(sys_text& out, const char* format, const char* value)
{
	char safe[96];
	size_t i = 0;
	for (; value[i] != '\0' && i < sizeof(safe) - 1; i++) {
		uint8 c = (uint8)value[i];
		safe[i] = c < 0x20 || c == 0x7f ? '?' : (char)c;
	}
	safe[i] = '\0';
	out.Printf(format, safe);
}


/*!	The uevent variables of input<N>, one per line, as Linux's
	input_dev_uevent() makes them.
*/
static void
input_uevent(sys_text& out, const gamepad_device_info& info)
{
	out.Printf("PRODUCT=%x/%x/%x/%x\n", info.id.bustype, info.id.vendor,
		info.id.product, info.id.version);
	print_safe(out, "NAME=\"%s\"\n", info.name);
	if (info.phys[0] != '\0')
		print_safe(out, "PHYS=\"%s\"\n", info.phys);
	if (info.uniq[0] != '\0')
		print_safe(out, "UNIQ=\"%s\"\n", info.uniq);
	out.Printf("PROP=");
	print_bitmap(out, info.prop_bits, sizeof(info.prop_bits), INPUT_PROP_MAX);
	out.Printf("\nEV=");
	print_bitmap(out, info.ev_bits, sizeof(info.ev_bits), EV_MAX);
	out.Printf("\n");
	if (test_bit(info.ev_bits, sizeof(info.ev_bits), EV_KEY)) {
		out.Printf("KEY=");
		print_bitmap(out, info.key_bits, sizeof(info.key_bits), KEY_MAX);
		out.Printf("\n");
	}
	if (test_bit(info.ev_bits, sizeof(info.ev_bits), EV_ABS)) {
		out.Printf("ABS=");
		print_bitmap(out, info.abs_bits, sizeof(info.abs_bits), ABS_MAX);
		out.Printf("\n");
	}
	if (test_bit(info.ev_bits, sizeof(info.ev_bits), EV_FF)) {
		out.Printf("FF=");
		print_bitmap(out, info.ff_bits, sizeof(info.ff_bits), FF_MAX);
		out.Printf("\n");
	}
	out.Printf("MODALIAS=");
	print_modalias(out, info);
	out.Printf("\n");
}


static void
event_uevent(sys_text& out, int32 index)
{
	uint32 major, minor;
	if (input_devnum(index, &major, &minor)) {
		out.Printf("MAJOR=%" B_PRIu32 "\nMINOR=%" B_PRIu32 "\n", major,
			minor);
	}
	out.Printf("DEVNAME=input/event%" B_PRId32 "\n", index);
}


/*!	What udevd's input_id builtin adds (systemd's udev-builtin-input_id.c,
	as libudev-zero's set_properties_from_evdev() redoes it; written from
	that ISC code's rules): ID_INPUT and the kind of device. Only for the
	group 2 messages: on Linux they come from udevd, not from the kernel.
*/
static void
input_id_properties(sys_text& out, const gamepad_device_info& info)
{
	const uint8* ev = info.ev_bits;
	const uint8* key = info.key_bits;
	const uint8* abs = info.abs_bits;
	size_t evSize = sizeof(info.ev_bits);
	size_t keySize = sizeof(info.key_bits);
	size_t absSize = sizeof(info.abs_bits);

	out.Printf("ID_INPUT=1\n");
	bool joystick = false;
	if (test_bit(ev, evSize, EV_ABS)) {
		bool hasXY = test_bit(abs, absSize, ABS_X)
			&& test_bit(abs, absSize, ABS_Y);
		bool joystickButtons = false;
		for (uint32 bit = BTN_JOYSTICK; bit < BTN_DIGI; bit++) {
			if (test_bit(key, keySize, bit))
				joystickButtons = true;
		}
		for (uint32 bit = BTN_TRIGGER_HAPPY1; bit <= BTN_TRIGGER_HAPPY40;
				bit++) {
			if (test_bit(key, keySize, bit))
				joystickButtons = true;
		}
		bool joystickAxes = test_bit(abs, absSize, ABS_RX)
			|| test_bit(abs, absSize, ABS_RY) || test_bit(abs, absSize, ABS_RZ)
			|| test_bit(abs, absSize, ABS_THROTTLE)
			|| test_bit(abs, absSize, ABS_RUDDER)
			|| test_bit(abs, absSize, ABS_WHEEL)
			|| test_bit(abs, absSize, ABS_GAS)
			|| test_bit(abs, absSize, ABS_BRAKE);
		if (joystickButtons || (hasXY && joystickAxes)
			|| (hasXY && !test_bit(key, keySize, BTN_TOUCH)
				&& !test_bit(key, keySize, BTN_LEFT))) {
			joystick = true;
		}
	}
	if (joystick)
		out.Printf("ID_INPUT_JOYSTICK=1\n");
	if (test_bit(ev, evSize, EV_KEY)) {
		bool anyKey = false;
		for (uint32 bit = KEY_ESC; bit < BTN_MISC; bit++) {
			if (test_bit(key, keySize, bit))
				anyKey = true;
		}
		if (anyKey)
			out.Printf("ID_INPUT_KEY=1\n");
	}
}


// #pragma mark - sound cards


struct sound_card {
	char	id[32];			// the multi-audio driver's name
	char	node[64];		// its Haiku node, never shown
};


//! The multi-audio nodes /dev/audio/hmulti/<driver>/<n>, in order.
static int32
sound_cards(sound_card* cards, int32 maxCount)
{
	int32 count = 0;
	int dir = _kern_open_dir(-1, "/dev/audio/hmulti");
	if (dir < 0)
		return 0;
	char buffer[sizeof(struct dirent) + B_FILE_NAME_LENGTH];
	struct dirent* entry = (struct dirent*)buffer;
	while (count < maxCount
		&& _kern_read_dir(dir, entry, sizeof(buffer), 1) == 1) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		char driver[B_FILE_NAME_LENGTH];
		strlcpy(driver, entry->d_name, sizeof(driver));
		char path[B_PATH_NAME_LENGTH];
		snprintf(path, sizeof(path), "/dev/audio/hmulti/%s", driver);
		int sub = _kern_open_dir(-1, path);
		if (sub < 0)
			continue;
		char subBuffer[sizeof(struct dirent) + B_FILE_NAME_LENGTH];
		struct dirent* subEntry = (struct dirent*)subBuffer;
		while (count < maxCount
			&& _kern_read_dir(sub, subEntry, sizeof(subBuffer), 1) == 1) {
			if (subEntry->d_name[0] == '.')
				continue;
			sound_card& card = cards[count++];
			strlcpy(card.id, driver, sizeof(card.id));
			snprintf(card.node, sizeof(card.node), "%s/%s", driver,
				subEntry->d_name);
		}
		_kern_close(sub);
	}
	_kern_close(dir);
	return count;
}


static int32
sound_card_count()
{
	sound_card cards[kMaxSoundCards];
	return sound_cards(cards, kMaxSoundCards);
}


// #pragma mark - USB devices


struct usb_entry {
	usb_device	device;
	char		name[32];		// "usb<bus>" or "<bus>-<port>[.<port>...]"
	int32		bus;
	char		devpath[24];	// the ports after the bus, "0" for a root hub
	usb_device_descriptor descriptor;
};

/*!	PR #99 review: the USB devices as the stack's notify hooks reported
	them, with a copy of each device descriptor taken in the hook, while
	the device is certainly there. /sys reads only this list, never a
	usb_device the stack may have freed meanwhile. Filled from the first
	/sys USB access or uevent socket on (usb_cache_start()).
*/
static mutex sUSBLock = MUTEX_INITIALIZER("renguin sysfs usb");
static mutex sUSBStartLock = MUTEX_INITIALIZER("renguin sysfs usb start");
static usb_entry sUSBCache[kMaxUSBDevices];
static bool sUSBCacheUsed[kMaxUSBDevices];
static bool sUSBListening = false;
static bool sUSBInitialScan = false;
	// install_notify() reports the devices there already: no "add" for
	// them, as Linux sends none for devices present before a listener
static void usb_cache_start();


//! The Linux name of \a device ("usb1", "1-2", "1-2.4").
static bool
usb_name(usb_module_info* usb, usb_device device, usb_entry* entry)
{
	uint8 ports[8];
	int32 depth = 0;
	usb_device current = device;
	while (true) {
		usb_device parent;
		uint8 port;
		if (usb->get_device_parent(current, &parent, &port) != B_OK)
			break;
		if (depth == (int32)sizeof(ports))
			return false;
		ports[depth++] = port + 1;
		current = parent;
	}
	// current is a root hub: which one?
	int32 bus = -1;
	for (uint32 i = 0; i < 16; i++) {
		usb_device root;
		if (usb->get_nth_roothub(i, &root) != B_OK)
			break;
		if (root == current) {
			bus = i + 1;
			break;
		}
	}
	if (bus < 0)
		return false;
	entry->device = device;
	entry->bus = bus;
	if (depth == 0) {
		snprintf(entry->name, sizeof(entry->name), "usb%" B_PRId32, bus);
		strlcpy(entry->devpath, "0", sizeof(entry->devpath));
		return true;
	}
	entry->devpath[0] = '\0';
	for (int32 i = depth - 1; i >= 0; i--) {
		char part[8];
		snprintf(part, sizeof(part), "%s%u", i == depth - 1 ? "" : ".",
			ports[i]);
		strlcat(entry->devpath, part, sizeof(entry->devpath));
	}
	snprintf(entry->name, sizeof(entry->name), "%" B_PRId32 "-%s", bus,
		entry->devpath);
	return true;
}


static int32
usb_devices(usb_entry* entries, int32 maxCount)
{
	usb_cache_start();
	MutexLocker locker(sUSBLock);
	int32 count = 0;
	for (int32 i = 0; i < kMaxUSBDevices && count < maxCount; i++) {
		if (sUSBCacheUsed[i])
			entries[count++] = sUSBCache[i];
	}
	return count;
}


static usb_entry*
usb_find(const char* name)
{
	usb_entry* entry = (usb_entry*)malloc(sizeof(usb_entry));
	if (entry == NULL)
		return NULL;
	usb_cache_start();
	MutexLocker locker(sUSBLock);
	for (int32 i = 0; i < kMaxUSBDevices; i++) {
		if (sUSBCacheUsed[i] && strcmp(sUSBCache[i].name, name) == 0) {
			*entry = sUSBCache[i];
			return entry;
		}
	}
	free(entry);
	return NULL;
}


//! Renga's device number on the bus (there is no usbfs to open it with).
static uint32
usb_devnum(usb_device device)
{
	return ((uint32)device - 1) % 127 + 1;
}


static void
usb_uevent(sys_text& out, const usb_entry& entry,
	const usb_device_descriptor& descriptor)
{
	out.Printf("DEVTYPE=usb_device\n");
	out.Printf("PRODUCT=%x/%x/%x\n", descriptor.vendor_id,
		descriptor.product_id, descriptor.device_version);
	out.Printf("TYPE=%d/%d/%d\n", descriptor.device_class,
		descriptor.device_subclass, descriptor.device_protocol);
	out.Printf("BUSNUM=%03" B_PRId32 "\nDEVNUM=%03" B_PRIu32 "\n", entry.bus,
		usb_devnum(entry.device));
}


// #pragma mark - the tree


/*!	Splits a canonical /sys path into components (after "/sys"); false if
	it is not one or has too many.
*/
static bool
split(const char* path, char* storage, size_t storageSize,
	const char** components, int* _count)
{
	if (strncmp(path, "/sys", 4) != 0 || (path[4] != '\0' && path[4] != '/'))
		return false;
	if (strlcpy(storage, path + 4, storageSize) >= storageSize)
		return false;
	int count = 0;
	char* save = NULL;
	for (char* c = strtok_r(storage, "/", &save); c != NULL;
			c = strtok_r(NULL, "/", &save)) {
		if (count == kMaxComponents)
			return false;
		components[count++] = c;
	}
	*_count = count;
	return true;
}


static const char* const kInputAttributes[] = {
	"name", "phys", "uniq", "uevent", "properties", "modalias", NULL
};
static const char* const kInputIDs[] = {
	"bustype", "vendor", "product", "version", NULL
};
static const char* const kInputCapabilities[] = {
	"ev", "key", "rel", "abs", "msc", "led", "snd", "ff", "sw", NULL
};
static const char* const kNetAttributes[] = {
	"address", "addr_len", "broadcast", "carrier", "flags", "ifindex",
	"iflink", "mtu", "operstate", "tx_queue_len", "type", "uevent", NULL
};
static const char* const kUSBAttributes[] = {
	"idVendor", "idProduct", "bcdDevice", "bcdUSB", "bDeviceClass",
	"bDeviceSubClass", "bDeviceProtocol", "bMaxPacketSize0",
	"bNumConfigurations", "busnum", "devnum", "devpath", "speed",
	"descriptors", "uevent", NULL
};
static const char* const kCPUFiles[] = {
	"online", "possible", "present", "kernel_max", NULL
};


struct entry_sink {
	renguin_sysfs_entry_hook	hook;
	void*						cookie;
	// lookup by listing: the name looked for and what it is
	const char*					wanted;
	uint8						found;

	void Add(const char* name, uint8 type)
	{
		if (hook != NULL)
			hook(cookie, name, type);
		if (wanted != NULL && found == LX_DT_UNKNOWN
			&& strcmp(wanted, name) == 0) {
			found = type;
		}
	}

	void AddList(const char* const* names, uint8 type)
	{
		for (int i = 0; names[i] != NULL; i++)
			Add(names[i], type);
	}
};


static bool
find_net_interface(const char* name, renguin_net_interface* _interface)
{
	renguin_net_interface* list = (renguin_net_interface*)malloc(
		sizeof(renguin_net_interface) * kMaxInterfaces);
	if (list == NULL)
		return false;
	int32 count = renguin_net_interface_list(list, kMaxInterfaces);
	bool found = false;
	for (int32 i = 0; i < count; i++) {
		if (strcmp(list[i].name, name) == 0) {
			*_interface = list[i];
			found = true;
			break;
		}
	}
	free(list);
	return found;
}


static void
list_net_interfaces(entry_sink& sink, uint8 type)
{
	renguin_net_interface* list = (renguin_net_interface*)malloc(
		sizeof(renguin_net_interface) * kMaxInterfaces);
	if (list == NULL)
		return;
	int32 count = renguin_net_interface_list(list, kMaxInterfaces);
	for (int32 i = 0; i < count; i++)
		sink.Add(list[i].name, type);
	free(list);
}


static void
list_inputs(entry_sink& sink, bool events)
{
	char name[24];
	for (int32 i = 0; i < GAMEPAD_MAX_DEVICES; i++) {
		if (!input_exists(i))
			continue;
		snprintf(name, sizeof(name), "input%" B_PRId32, i);
		sink.Add(name, LX_DT_LNK);
		if (events) {
			snprintf(name, sizeof(name), "event%" B_PRId32, i);
			sink.Add(name, LX_DT_LNK);
		}
	}
}


/*!	Lists the directory \a c[0..n-1] into \a sink. False if it is not a
	directory of the tree.
*/
// #pragma mark - GPU render nodes (drm.cpp, GPU item step 2b)


static const int32 kMaxDrmNodes = 16;
static const char* const kPCIAttributes[] = { "vendor", "device",
	"subsystem_vendor", "subsystem_device", "revision", "class", "uevent",
	NULL };


//! The render node renderD<minor> named by \a name.
static bool
drm_node_named(const char* name, renguin_drm_node* _node)
{
	int32 minor;
	return parse_prefixed(name, "renderD", &minor) && minor >= 128
		&& renguin_drm_find_node((uint32)minor, _node);
}


//! The PCI slot \a slot with at least one render node, its first one.
static bool
drm_slot(const char* slot, renguin_drm_node* _node)
{
	renguin_drm_node nodes[kMaxDrmNodes];
	int32 count = renguin_drm_nodes(nodes, kMaxDrmNodes);
	for (int32 i = 0; i < count; i++) {
		if (nodes[i].pci && strcmp(nodes[i].slot, slot) == 0) {
			*_node = nodes[i];
			return true;
		}
	}
	return false;
}


/*!	Lists render nodes: all (\a slot NULL, \a virtualOnly false), those of
	a PCI slot, or those not on PCI; as "renderD<N>" or "226:<N>".
*/
static bool
list_drm(entry_sink& sink, const char* slot, bool virtualOnly, bool numbers,
	uint8 type)
{
	renguin_drm_node nodes[kMaxDrmNodes];
	int32 count = renguin_drm_nodes(nodes, kMaxDrmNodes);
	bool any = false;
	for (int32 i = 0; i < count; i++) {
		if (slot != NULL
			&& (!nodes[i].pci || strcmp(nodes[i].slot, slot) != 0))
			continue;
		if (virtualOnly && nodes[i].pci)
			continue;
		char name[24];
		if (numbers)
			snprintf(name, sizeof(name), "226:%" B_PRIu32, nodes[i].minor);
		else
			snprintf(name, sizeof(name), "renderD%" B_PRIu32, nodes[i].minor);
		sink.Add(name, type);
		any = true;
	}
	return any;
}


//! The PCI slots with render nodes, once each.
static void
list_drm_slots(entry_sink& sink, uint8 type)
{
	renguin_drm_node nodes[kMaxDrmNodes];
	int32 count = renguin_drm_nodes(nodes, kMaxDrmNodes);
	for (int32 i = 0; i < count; i++) {
		if (!nodes[i].pci)
			continue;
		bool seen = false;
		for (int32 j = 0; j < i; j++) {
			if (nodes[j].pci && strcmp(nodes[j].slot, nodes[i].slot) == 0)
				seen = true;
		}
		if (!seen)
			sink.Add(nodes[i].slot, type);
	}
}


static bool
any_pci_drm()
{
	renguin_drm_node nodes[kMaxDrmNodes];
	int32 count = renguin_drm_nodes(nodes, kMaxDrmNodes);
	for (int32 i = 0; i < count; i++) {
		if (nodes[i].pci)
			return true;
	}
	return false;
}


static void
read_drm_node(const renguin_drm_node& node, const char* leaf, sys_text& out)
{
	if (strcmp(leaf, "dev") == 0)
		out.Printf("226:%" B_PRIu32 "\n", node.minor);
	else if (strcmp(leaf, "uevent") == 0) {
		out.Printf("MAJOR=226\nMINOR=%" B_PRIu32 "\nDEVNAME=dri/renderD%"
			B_PRIu32 "\n", node.minor, node.minor);
	}
}


static void
read_pci(const renguin_drm_node& node, const char* leaf, sys_text& out)
{
	if (strcmp(leaf, "vendor") == 0)
		out.Printf("0x%04x\n", node.vendor);
	else if (strcmp(leaf, "device") == 0)
		out.Printf("0x%04x\n", node.device);
	else if (strcmp(leaf, "subsystem_vendor") == 0)
		out.Printf("0x%04x\n", node.subsystem_vendor);
	else if (strcmp(leaf, "subsystem_device") == 0)
		out.Printf("0x%04x\n", node.subsystem_device);
	else if (strcmp(leaf, "revision") == 0)
		out.Printf("0x%02x\n", node.revision);
	else if (strcmp(leaf, "class") == 0)
		out.Printf("0x%06" B_PRIx32 "\n", node.class_code);
	else if (strcmp(leaf, "uevent") == 0) {
		// drivers/pci/pci-driver.c's pci_uevent(); no DRIVER= (Haiku's
		// driver names mean nothing to Linux programs)
		out.Printf("PCI_CLASS=%" B_PRIX32 "\nPCI_ID=%04X:%04X\n"
			"PCI_SUBSYS_ID=%04X:%04X\nPCI_SLOT_NAME=%s\n"
			"MODALIAS=pci:v%08Xd%08Xsv%08Xsd%08Xbc%02Xsc%02Xi%02X\n",
			node.class_code, node.vendor, node.device, node.subsystem_vendor,
			node.subsystem_device, node.slot, node.vendor, node.device,
			node.subsystem_vendor, node.subsystem_device,
			(unsigned)(node.class_code >> 16), (unsigned)((node.class_code >> 8)
				& 0xff), (unsigned)(node.class_code & 0xff));
	}
}


static bool
list_components(const char** c, int n, entry_sink& sink)
{
	char name[48];
	if (n == 0) {
		sink.Add("block", LX_DT_DIR);
		sink.Add("bus", LX_DT_DIR);
		sink.Add("class", LX_DT_DIR);
		sink.Add("dev", LX_DT_DIR);
		sink.Add("devices", LX_DT_DIR);
		return true;
	}
	const char* top = c[0];
	if (strcmp(top, "block") == 0)
		return n == 1;
	if (strcmp(top, "bus") == 0) {
		if (n == 1) {
			sink.Add("pci", LX_DT_DIR);
			sink.Add("usb", LX_DT_DIR);
			return true;
		}
		if (strcmp(c[1], "pci") == 0) {
			// bus/pci/devices: the PCI functions with render nodes
			if (n == 2) {
				sink.Add("devices", LX_DT_DIR);
				return true;
			}
			if (n == 3 && strcmp(c[2], "devices") == 0) {
				list_drm_slots(sink, LX_DT_LNK);
				return true;
			}
			return false;
		}
		if (strcmp(c[1], "usb") != 0)
			return false;
		if (n == 2) {
			sink.Add("devices", LX_DT_DIR);
			sink.Add("drivers", LX_DT_DIR);
			return true;
		}
		if (n == 3 && strcmp(c[2], "drivers") == 0)
			return true;
		if (n == 3 && strcmp(c[2], "devices") == 0) {
			usb_entry* entries
				= (usb_entry*)malloc(sizeof(usb_entry) * kMaxUSBDevices);
			if (entries == NULL)
				return true;
			int32 count = usb_devices(entries, kMaxUSBDevices);
			for (int32 i = 0; i < count; i++)
				sink.Add(entries[i].name, LX_DT_LNK);
			free(entries);
			return true;
		}
		return false;
	}
	if (strcmp(top, "class") == 0) {
		if (n == 1) {
			sink.Add("drm", LX_DT_DIR);
			sink.Add("input", LX_DT_DIR);
			sink.Add("net", LX_DT_DIR);
			sink.Add("sound", LX_DT_DIR);
			sink.Add("video4linux", LX_DT_DIR);
			return true;
		}
		if (n != 2)
			return false;
		if (strcmp(c[1], "drm") == 0) {
			list_drm(sink, NULL, false, false, LX_DT_LNK);
			return true;
		}
		if (strcmp(c[1], "input") == 0) {
			list_inputs(sink, true);
			return true;
		}
		if (strcmp(c[1], "net") == 0) {
			list_net_interfaces(sink, LX_DT_LNK);
			return true;
		}
		if (strcmp(c[1], "sound") == 0) {
			int32 cards = sound_card_count();
			for (int32 i = 0; i < cards; i++) {
				snprintf(name, sizeof(name), "card%" B_PRId32, i);
				sink.Add(name, LX_DT_LNK);
			}
			return true;
		}
		return strcmp(c[1], "video4linux") == 0;
	}
	if (strcmp(top, "dev") == 0) {
		if (n == 1) {
			sink.Add("block", LX_DT_DIR);
			sink.Add("char", LX_DT_DIR);
			return true;
		}
		if (n != 2)
			return false;
		if (strcmp(c[1], "block") == 0)
			return true;
		if (strcmp(c[1], "char") != 0)
			return false;
		for (int32 i = 0; i < GAMEPAD_MAX_DEVICES; i++) {
			uint32 major, minor;
			if (!input_exists(i) || !input_devnum(i, &major, &minor))
				continue;
			snprintf(name, sizeof(name), "%" B_PRIu32 ":%" B_PRIu32, major,
				minor);
			sink.Add(name, LX_DT_LNK);
		}
		list_drm(sink, NULL, false, true, LX_DT_LNK);
		return true;
	}
	if (strcmp(top, "devices") != 0)
		return false;

	// devices/
	if (n == 1) {
		if (any_pci_drm())
			sink.Add("pci0000:00", LX_DT_DIR);
		sink.Add("system", LX_DT_DIR);
		sink.Add("usb", LX_DT_DIR);
		sink.Add("virtual", LX_DT_DIR);
		return true;
	}
	if (strcmp(c[1], "pci0000:00") == 0) {
		// devices/pci0000:00/<slot>/drm/renderD<N> (flat: no bridges)
		if (n == 2) {
			list_drm_slots(sink, LX_DT_DIR);
			return true;
		}
		renguin_drm_node node;
		if (!drm_slot(c[2], &node))
			return false;
		if (n == 3) {
			sink.AddList(kPCIAttributes, LX_DT_REG);
			sink.Add("drm", LX_DT_DIR);
			sink.Add("subsystem", LX_DT_LNK);
			return true;
		}
		if (strcmp(c[3], "drm") != 0)
			return false;
		if (n == 4) {
			list_drm(sink, c[2], false, false, LX_DT_DIR);
			return true;
		}
		if (n != 5 || !drm_node_named(c[4], &node) || !node.pci
			|| strcmp(node.slot, c[2]) != 0)
			return false;
		sink.Add("dev", LX_DT_REG);
		sink.Add("uevent", LX_DT_REG);
		sink.Add("device", LX_DT_LNK);
		sink.Add("subsystem", LX_DT_LNK);
		return true;
	}
	if (strcmp(c[1], "system") == 0) {
		if (n == 2) {
			sink.Add("cpu", LX_DT_DIR);
			return true;
		}
		if (strcmp(c[2], "cpu") != 0)
			return false;
		int32 cpus = smp_get_num_cpus();
		if (n == 3) {
			sink.AddList(kCPUFiles, LX_DT_REG);
			for (int32 i = 0; i < cpus; i++) {
				snprintf(name, sizeof(name), "cpu%" B_PRId32, i);
				sink.Add(name, LX_DT_DIR);
			}
			return true;
		}
		int32 cpu;
		if (!parse_prefixed(c[3], "cpu", &cpu) || cpu >= cpus)
			return false;
		if (n == 4) {
			if (cpu > 0)
				sink.Add("online", LX_DT_REG);
			sink.Add("uevent", LX_DT_REG);
			sink.Add("topology", LX_DT_DIR);
			return true;
		}
		if (n == 5 && strcmp(c[4], "topology") == 0) {
			sink.Add("core_id", LX_DT_REG);
			sink.Add("physical_package_id", LX_DT_REG);
			return true;
		}
		return false;
	}
	if (strcmp(c[1], "usb") == 0) {
		if (n == 2) {
			usb_entry* entries
				= (usb_entry*)malloc(sizeof(usb_entry) * kMaxUSBDevices);
			if (entries == NULL)
				return true;
			int32 count = usb_devices(entries, kMaxUSBDevices);
			for (int32 i = 0; i < count; i++)
				sink.Add(entries[i].name, LX_DT_DIR);
			free(entries);
			return true;
		}
		if (n != 3)
			return false;
		usb_entry* entry = usb_find(c[2]);
		if (entry == NULL)
			return false;
		free(entry);
		sink.AddList(kUSBAttributes, LX_DT_REG);
		sink.Add("subsystem", LX_DT_LNK);
		return true;
	}
	if (strcmp(c[1], "virtual") != 0)
		return false;
	if (n == 2) {
		entry_sink probe = { NULL, NULL, NULL, LX_DT_UNKNOWN };
		if (list_drm(probe, NULL, true, false, LX_DT_DIR))
			sink.Add("drm", LX_DT_DIR);
		sink.Add("input", LX_DT_DIR);
		sink.Add("net", LX_DT_DIR);
		sink.Add("sound", LX_DT_DIR);
		return true;
	}
	if (strcmp(c[2], "drm") == 0) {
		if (n == 3)
			return list_drm(sink, NULL, true, false, LX_DT_DIR);
		renguin_drm_node node;
		if (n != 4 || !drm_node_named(c[3], &node) || node.pci)
			return false;
		sink.Add("dev", LX_DT_REG);
		sink.Add("uevent", LX_DT_REG);
		sink.Add("subsystem", LX_DT_LNK);
		return true;
	}
	if (strcmp(c[2], "input") == 0) {
		if (n == 3) {
			// the input<N> directories (no events here)
			char inputName[24];
			for (int32 i = 0; i < GAMEPAD_MAX_DEVICES; i++) {
				if (!input_exists(i))
					continue;
				snprintf(inputName, sizeof(inputName), "input%" B_PRId32, i);
				sink.Add(inputName, LX_DT_DIR);
			}
			return true;
		}
		int32 index;
		if (!parse_prefixed(c[3], "input", &index) || !input_exists(index))
			return false;
		if (n == 4) {
			sink.AddList(kInputAttributes, LX_DT_REG);
			sink.Add("id", LX_DT_DIR);
			sink.Add("capabilities", LX_DT_DIR);
			sink.Add("subsystem", LX_DT_LNK);
			snprintf(name, sizeof(name), "event%" B_PRId32, index);
			sink.Add(name, LX_DT_DIR);
			return true;
		}
		if (n != 5)
			return false;
		if (strcmp(c[4], "id") == 0) {
			sink.AddList(kInputIDs, LX_DT_REG);
			return true;
		}
		if (strcmp(c[4], "capabilities") == 0) {
			sink.AddList(kInputCapabilities, LX_DT_REG);
			return true;
		}
		int32 event;
		if (parse_prefixed(c[4], "event", &event) && event == index) {
			sink.Add("dev", LX_DT_REG);
			sink.Add("uevent", LX_DT_REG);
			sink.Add("device", LX_DT_LNK);
			sink.Add("subsystem", LX_DT_LNK);
			return true;
		}
		return false;
	}
	if (strcmp(c[2], "net") == 0) {
		if (n == 3) {
			list_net_interfaces(sink, LX_DT_DIR);
			return true;
		}
		renguin_net_interface interface;
		if (n != 4 || !find_net_interface(c[3], &interface))
			return false;
		sink.AddList(kNetAttributes, LX_DT_REG);
		sink.Add("subsystem", LX_DT_LNK);
		return true;
	}
	if (strcmp(c[2], "sound") == 0) {
		int32 cards = sound_card_count();
		if (n == 3) {
			for (int32 i = 0; i < cards; i++) {
				snprintf(name, sizeof(name), "card%" B_PRId32, i);
				sink.Add(name, LX_DT_DIR);
			}
			return true;
		}
		int32 card;
		if (n != 4 || !parse_prefixed(c[3], "card", &card) || card >= cards)
			return false;
		sink.Add("id", LX_DT_REG);
		sink.Add("number", LX_DT_REG);
		sink.Add("uevent", LX_DT_REG);
		sink.Add("subsystem", LX_DT_LNK);
		return true;
	}
	return false;
}


//! "../" \a count times into \a out.
static void
up(char* out, size_t size, int count)
{
	out[0] = '\0';
	for (int i = 0; i < count; i++)
		strlcat(out, "../", size);
}


/*!	The target of the link \a c[0..n-1] (relative, as Linux's). The caller
	knows it is a link (listed as one).
*/
static bool
link_components(const char** c, int n, char* target, size_t size)
{
	char prefix[64];
	const char* leaf = c[n - 1];
	if (n >= 2 && strcmp(c[0], "devices") == 0
		&& strcmp(c[1], "pci0000:00") == 0) {
		up(prefix, sizeof(prefix), n - 1);
		if (n == 4 && strcmp(leaf, "subsystem") == 0) {
			snprintf(target, size, "%sbus/pci", prefix);
			return true;
		}
		if (n == 6 && strcmp(leaf, "subsystem") == 0) {
			snprintf(target, size, "%sclass/drm", prefix);
			return true;
		}
		if (n == 6 && strcmp(leaf, "device") == 0) {
			// renderD<N>/device: the PCI function two levels up
			strlcpy(target, "../..", size);
			return true;
		}
		return false;
	}
	if (strcmp(leaf, "subsystem") == 0) {
		up(prefix, sizeof(prefix), n - 1);
		const char* subsystem = NULL;
		if (n >= 3 && strcmp(c[1], "usb") == 0) {
			snprintf(target, size, "%sbus/usb", prefix);
			return true;
		}
		if (n >= 3 && strcmp(c[1], "virtual") == 0)
			subsystem = c[2];
		if (subsystem == NULL)
			return false;
		snprintf(target, size, "%sclass/%s", prefix, subsystem);
		return true;
	}
	if (strcmp(leaf, "device") == 0) {
		// devices/virtual/input/input<N>/event<N>/device
		snprintf(target, size, "../../%s", c[3]);
		return true;
	}
	if (n == 3 && (strcmp(c[0], "class") == 0 || strcmp(c[0], "dev") == 0)) {
		// class/drm/renderD<N> and dev/char/226:<N>
		renguin_drm_node node;
		int32 minor = -1;
		if (strcmp(c[1], "drm") == 0)
			parse_prefixed(leaf, "renderD", &minor);
		else if (strncmp(leaf, "226:", 4) == 0)
			parse_prefixed(leaf, "226:", &minor);
		if (minor >= 128 && renguin_drm_find_node((uint32)minor, &node)) {
			char parent[48];
			renguin_drm_node_parent(node, parent, sizeof(parent));
			snprintf(target, size, "../../devices/%s/drm/renderD%" B_PRIu32,
				parent, node.minor);
			return true;
		}
	}
	if (n == 3 && strcmp(c[0], "class") == 0) {
		int32 index;
		if (strcmp(c[1], "input") == 0
			&& parse_prefixed(leaf, "event", &index)) {
			snprintf(target, size,
				"../../devices/virtual/input/input%" B_PRId32 "/%s", index,
				leaf);
		} else
			snprintf(target, size, "../../devices/virtual/%s/%s", c[1], leaf);
		return true;
	}
	if (n == 3 && strcmp(c[0], "dev") == 0) {
		// dev/char/<major>:<minor>
		for (int32 i = 0; i < GAMEPAD_MAX_DEVICES; i++) {
			uint32 major, minor;
			char name[32];
			if (!input_devnum(i, &major, &minor))
				continue;
			snprintf(name, sizeof(name), "%" B_PRIu32 ":%" B_PRIu32, major,
				minor);
			if (strcmp(name, leaf) == 0) {
				snprintf(target, size,
					"../../devices/virtual/input/input%" B_PRId32
					"/event%" B_PRId32, i, i);
				return true;
			}
		}
		return false;
	}
	if (n == 4 && strcmp(c[0], "bus") == 0 && strcmp(c[1], "pci") == 0) {
		snprintf(target, size, "../../../devices/pci0000:00/%s", leaf);
		return true;
	}
	if (n == 4 && strcmp(c[0], "bus") == 0) {
		snprintf(target, size, "../../../devices/usb/%s", leaf);
		return true;
	}
	return false;
}


static void
print_cpu_range(sys_text& out)
{
	int32 cpus = smp_get_num_cpus();
	if (cpus <= 1)
		out.Printf("0\n");
	else
		out.Printf("0-%" B_PRId32 "\n", cpus - 1);
}


static bool
read_input(const char** c, int n, sys_text& out)
{
	// devices/virtual/input/input<N>/<attribute>, .../id/<x>,
	// .../capabilities/<x>, .../event<N>/{dev,uevent}
	int32 index;
	if (!parse_prefixed(c[3], "input", &index))
		return false;
	gamepad_device_info* info = input_info(index);
	if (info == NULL)
		return false;
	MemoryDeleter deleter(info);
	const char* leaf = c[n - 1];

	if (n == 5) {
		if (strcmp(leaf, "name") == 0)
			out.Printf("%s\n", info->name);
		else if (strcmp(leaf, "phys") == 0)
			out.Printf("%s\n", info->phys);
		else if (strcmp(leaf, "uniq") == 0)
			out.Printf("%s\n", info->uniq);
		else if (strcmp(leaf, "uevent") == 0)
			input_uevent(out, *info);
		else if (strcmp(leaf, "properties") == 0) {
			print_bitmap(out, info->prop_bits, sizeof(info->prop_bits),
				INPUT_PROP_MAX);
			out.Printf("\n");
		} else if (strcmp(leaf, "modalias") == 0) {
			print_modalias(out, *info);
			out.Printf("\n");
		} else
			return false;
		return true;
	}
	if (n != 6)
		return false;
	if (strcmp(c[4], "id") == 0) {
		uint16 value = strcmp(leaf, "bustype") == 0 ? info->id.bustype
			: strcmp(leaf, "vendor") == 0 ? info->id.vendor
			: strcmp(leaf, "product") == 0 ? info->id.product
			: info->id.version;
		out.Printf("%04x\n", value);
		return true;
	}
	if (strcmp(c[4], "capabilities") == 0) {
		if (strcmp(leaf, "ev") == 0)
			print_bitmap(out, info->ev_bits, sizeof(info->ev_bits), EV_MAX);
		else if (strcmp(leaf, "key") == 0)
			print_bitmap(out, info->key_bits, sizeof(info->key_bits), KEY_MAX);
		else if (strcmp(leaf, "abs") == 0)
			print_bitmap(out, info->abs_bits, sizeof(info->abs_bits), ABS_MAX);
		else if (strcmp(leaf, "ff") == 0)
			print_bitmap(out, info->ff_bits, sizeof(info->ff_bits), FF_MAX);
		else
			out.Printf("0");
		out.Printf("\n");
		return true;
	}
	// event<N>/
	if (strcmp(leaf, "dev") == 0) {
		uint32 major, minor;
		if (!input_devnum(index, &major, &minor))
			return false;
		out.Printf("%" B_PRIu32 ":%" B_PRIu32 "\n", major, minor);
		return true;
	}
	if (strcmp(leaf, "uevent") == 0) {
		event_uevent(out, index);
		return true;
	}
	return false;
}


static bool
read_net(const char* name, const char* leaf, sys_text& out)
{
	renguin_net_interface interface;
	if (!find_net_interface(name, &interface))
		return false;
	bool up = (interface.flags & 0x1) != 0;			// IFF_UP
	bool running = (interface.flags & 0x10000) != 0;	// IFF_LOWER_UP
	if (strcmp(leaf, "address") == 0 || strcmp(leaf, "broadcast") == 0) {
		uint8 length = interface.address_length > 0
			? interface.address_length : 6;
		for (uint8 i = 0; i < length; i++) {
			uint8 byte = strcmp(leaf, "broadcast") == 0
				? (strcmp(name, "lo") == 0 ? 0 : 0xff)
				: interface.address[i];
			out.Printf("%s%02x", i > 0 ? ":" : "", byte);
		}
		out.Printf("\n");
	} else if (strcmp(leaf, "addr_len") == 0) {
		out.Printf("%u\n", interface.address_length > 0
			? interface.address_length : 6);
	} else if (strcmp(leaf, "carrier") == 0)
		out.Printf("%d\n", running ? 1 : 0);
	else if (strcmp(leaf, "flags") == 0)
		out.Printf("0x%" B_PRIx32 "\n", interface.flags & 0xffff);
	else if (strcmp(leaf, "ifindex") == 0 || strcmp(leaf, "iflink") == 0)
		out.Printf("%" B_PRIu32 "\n", interface.index);
	else if (strcmp(leaf, "mtu") == 0)
		out.Printf("%" B_PRIu32 "\n", interface.mtu);
	else if (strcmp(leaf, "operstate") == 0) {
		out.Printf("%s\n", strcmp(name, "lo") == 0 ? "unknown"
			: up && running ? "up" : "down");
	} else if (strcmp(leaf, "tx_queue_len") == 0)
		out.Printf("1000\n");
	else if (strcmp(leaf, "type") == 0)
		out.Printf("%u\n", interface.type);
	else if (strcmp(leaf, "uevent") == 0) {
		out.Printf("INTERFACE=%s\nIFINDEX=%" B_PRIu32 "\n", interface.name,
			interface.index);
	} else
		return false;
	return true;
}


static bool
read_usb(const char* name, const char* leaf, sys_text& out)
{
	usb_entry* entry = usb_find(name);
	if (entry == NULL)
		return false;
	MemoryDeleter deleter(entry);
	const usb_device_descriptor& descriptor = entry->descriptor;

	if (strcmp(leaf, "idVendor") == 0)
		out.Printf("%04x\n", descriptor.vendor_id);
	else if (strcmp(leaf, "idProduct") == 0)
		out.Printf("%04x\n", descriptor.product_id);
	else if (strcmp(leaf, "bcdDevice") == 0)
		out.Printf("%04x\n", descriptor.device_version);
	else if (strcmp(leaf, "bcdUSB") == 0)
		out.Printf("%04x\n", descriptor.usb_version);
	else if (strcmp(leaf, "bDeviceClass") == 0)
		out.Printf("%02x\n", descriptor.device_class);
	else if (strcmp(leaf, "bDeviceSubClass") == 0)
		out.Printf("%02x\n", descriptor.device_subclass);
	else if (strcmp(leaf, "bDeviceProtocol") == 0)
		out.Printf("%02x\n", descriptor.device_protocol);
	else if (strcmp(leaf, "bMaxPacketSize0") == 0)
		out.Printf("%u\n", descriptor.max_packet_size_0);
	else if (strcmp(leaf, "bNumConfigurations") == 0)
		out.Printf("%u\n", descriptor.num_configurations);
	else if (strcmp(leaf, "busnum") == 0)
		out.Printf("%" B_PRId32 "\n", entry->bus);
	else if (strcmp(leaf, "devnum") == 0)
		out.Printf("%" B_PRIu32 "\n", usb_devnum(entry->device));
	else if (strcmp(leaf, "devpath") == 0)
		out.Printf("%s\n", entry->devpath);
	else if (strcmp(leaf, "speed") == 0) {
		// from bcdUSB: the stack does not say how the device is attached
		out.Printf("%s\n", descriptor.usb_version >= 0x300 ? "5000"
			: descriptor.usb_version >= 0x200 ? "480" : "12");
	} else if (strcmp(leaf, "descriptors") == 0) {
		// the device descriptor only (Linux adds the raw configuration
		// descriptors, which the stack does not keep whole)
		if (out.capacity - out.size < sizeof(descriptor))
			return false;
		memcpy(out.data + out.size, &descriptor, sizeof(descriptor));
		out.size += sizeof(descriptor);
	} else if (strcmp(leaf, "uevent") == 0)
		usb_uevent(out, *entry, descriptor);
	else
		return false;
	return true;
}


static bool
read_components(const char** c, int n, sys_text& out)
{
	if (n < 2 || strcmp(c[0], "devices") != 0)
		return false;
	const char* leaf = c[n - 1];
	if (strcmp(c[1], "system") == 0) {
		if (n == 4) {
			if (strcmp(leaf, "kernel_max") == 0)
				out.Printf("%d\n", SMP_MAX_CPUS - 1);
			else
				print_cpu_range(out);
			return true;
		}
		if (n == 5 && strcmp(leaf, "online") == 0) {
			out.Printf("1\n");
			return true;
		}
		if (n == 5 && strcmp(leaf, "uevent") == 0)
			return true;		// empty, as Linux's without a driver
		if (n == 6) {
			int32 cpu;
			parse_prefixed(c[3], "cpu", &cpu);
			out.Printf("%" B_PRId32 "\n",
				strcmp(leaf, "core_id") == 0 ? cpu : 0);
			return true;
		}
		return false;
	}
	if (strcmp(c[1], "pci0000:00") == 0) {
		renguin_drm_node node;
		if (n == 4 && drm_slot(c[2], &node)) {
			read_pci(node, leaf, out);
			return true;
		}
		if (n == 6 && drm_node_named(c[4], &node)) {
			read_drm_node(node, leaf, out);
			return true;
		}
		return false;
	}
	if (strcmp(c[1], "usb") == 0 && n == 4)
		return read_usb(c[2], leaf, out);
	if (strcmp(c[1], "virtual") != 0 || n < 5)
		return false;
	if (strcmp(c[2], "drm") == 0 && n == 5) {
		renguin_drm_node node;
		if (!drm_node_named(c[3], &node))
			return false;
		read_drm_node(node, leaf, out);
		return true;
	}
	if (strcmp(c[2], "input") == 0)
		return read_input(c, n, out);
	if (strcmp(c[2], "net") == 0 && n == 5)
		return read_net(c[3], leaf, out);
	if (strcmp(c[2], "sound") == 0 && n == 5) {
		int32 card;
		sound_card cards[kMaxSoundCards];
		int32 count = sound_cards(cards, kMaxSoundCards);
		if (!parse_prefixed(c[3], "card", &card) || card >= count)
			return false;
		if (strcmp(leaf, "id") == 0)
			out.Printf("%s\n", cards[card].id);
		else if (strcmp(leaf, "number") == 0)
			out.Printf("%" B_PRId32 "\n", card);
		// uevent: empty (a card has no node of its own)
		return true;
	}
	return false;
}


/*!	What \a c[0..n-1] is: listed in its parent directory. */
static uint8
entry_type(const char** c, int n)
{
	if (n == 0)
		return LX_DT_DIR;
	entry_sink sink = { NULL, NULL, c[n - 1], LX_DT_UNKNOWN };
	if (!list_components(c, n - 1, sink))
		return LX_DT_UNKNOWN;
	return sink.found;
}


//! Normalizes "/sys/..." lexically (".", "..", "//"); false if it leaves /sys.
static bool
normalize_sys(const char* path, char* out, size_t outSize)
{
	char* scratch = (char*)malloc(B_PATH_NAME_LENGTH);
	if (scratch == NULL)
		return false;
	MemoryDeleter deleter(scratch);
	size_t length = 0;
	scratch[0] = '\0';
	const char* p = path;
	while (*p != '\0') {
		while (*p == '/')
			p++;
		if (*p == '\0')
			break;
		const char* start = p;
		while (*p != '\0' && *p != '/')
			p++;
		size_t componentLength = p - start;
		if (componentLength == 1 && start[0] == '.')
			continue;
		if (componentLength == 2 && start[0] == '.' && start[1] == '.') {
			while (length > 0 && scratch[length - 1] != '/')
				length--;
			if (length > 0)
				length--;
			scratch[length] = '\0';
			continue;
		}
		if (length + 1 + componentLength + 1 > B_PATH_NAME_LENGTH)
			return false;
		scratch[length++] = '/';
		memcpy(scratch + length, start, componentLength);
		length += componentLength;
		scratch[length] = '\0';
	}
	if (strncmp(scratch, "/sys", 4) != 0
		|| (scratch[4] != '\0' && scratch[4] != '/')) {
		return false;
	}
	return strlcpy(out, scratch, outSize) < outSize;
}


// #pragma mark - entry points (procfs.cpp)


int32
renguin_sysfs_lookup(const char* path, bool followLeaf, char* canonical,
	size_t canonicalSize)
{
	char* buffers = (char*)malloc(B_PATH_NAME_LENGTH * 3);
	if (buffers == NULL)
		return RENGUIN_SYSFS_NONE;
	MemoryDeleter deleter(buffers);
	char* current = buffers;
	char* storage = buffers + B_PATH_NAME_LENGTH;
	char* next = buffers + B_PATH_NAME_LENGTH * 2;
	if (!normalize_sys(path, current, B_PATH_NAME_LENGTH))
		return RENGUIN_SYSFS_NONE;

	for (int hops = 0; hops <= kMaxLinkHops; hops++) {
		const char* c[kMaxComponents];
		int n;
		if (!split(current, storage, B_PATH_NAME_LENGTH, c, &n))
			return RENGUIN_SYSFS_NONE;
		// walk: the first link on the way (or at the end, when followed)
		// restarts the walk at its target
		bool restarted = false;
		uint8 type = LX_DT_DIR;
		for (int i = 1; i <= n; i++) {
			type = entry_type(c, i);
			if (type == LX_DT_UNKNOWN)
				return RENGUIN_SYSFS_NONE;
			bool leaf = i == n;
			if (type == LX_DT_REG && !leaf)
				return RENGUIN_SYSFS_NONE;
			if (type != LX_DT_LNK || (leaf && !followLeaf))
				continue;
			char target[128];
			if (!link_components(c, i, target, sizeof(target)))
				return RENGUIN_SYSFS_NONE;
			// next = parent of c[i-1] + "/" + target + rest
			strlcpy(next, "/sys", B_PATH_NAME_LENGTH);
			for (int j = 0; j < i - 1; j++) {
				strlcat(next, "/", B_PATH_NAME_LENGTH);
				strlcat(next, c[j], B_PATH_NAME_LENGTH);
			}
			strlcat(next, "/", B_PATH_NAME_LENGTH);
			strlcat(next, target, B_PATH_NAME_LENGTH);
			for (int j = i; j < n; j++) {
				strlcat(next, "/", B_PATH_NAME_LENGTH);
				strlcat(next, c[j], B_PATH_NAME_LENGTH);
			}
			if (!normalize_sys(next, current, B_PATH_NAME_LENGTH))
				return RENGUIN_SYSFS_NONE;
			restarted = true;
			break;
		}
		if (restarted)
			continue;
		if (strlcpy(canonical, current, canonicalSize) >= canonicalSize)
			return RENGUIN_SYSFS_NONE;
		return type == LX_DT_DIR ? RENGUIN_SYSFS_DIR
			: type == LX_DT_LNK ? RENGUIN_SYSFS_LINK : RENGUIN_SYSFS_FILE;
	}
	return RENGUIN_SYSFS_NONE;		// ELOOP, as Linux would say
}


bool
renguin_sysfs_list(const char* path, renguin_sysfs_entry_hook hook,
	void* cookie)
{
	char storage[RENGUIN_PROC_PATH_MAX * 2];
	const char* c[kMaxComponents];
	int n;
	if (!split(path, storage, sizeof(storage), c, &n))
		return false;
	entry_sink sink = { hook, cookie, NULL, LX_DT_UNKNOWN };
	return list_components(c, n, sink);
}


ssize_t
renguin_sysfs_read(const char* path, char* buffer, size_t size)
{
	char storage[RENGUIN_PROC_PATH_MAX * 2];
	const char* c[kMaxComponents];
	int n;
	if (!split(path, storage, sizeof(storage), c, &n) || size == 0)
		return -1;
	sys_text out = { buffer, 0, size };
	buffer[0] = '\0';
	if (!read_components(c, n, out))
		return -1;
	return out.size;
}


bool
renguin_sysfs_readlink(const char* path, char* target, size_t size)
{
	char storage[RENGUIN_PROC_PATH_MAX * 2];
	const char* c[kMaxComponents];
	int n;
	if (!split(path, storage, sizeof(storage), c, &n) || n == 0)
		return false;
	if (entry_type(c, n) != LX_DT_LNK)
		return false;
	return link_components(c, n, target, size);
}


// #pragma mark - uevents


/*!	A hot-plug event waiting for the uevent thread. Input events carry the
	pad's index (the thread reads the pad then); USB and sound events carry
	their device path and variables, made where the device was still there.
*/
enum uevent_kind {
	UEVENT_INPUT,
	UEVENT_USB,
	UEVENT_SOUND_RESCAN
};

struct uevent_item {
	uevent_item*	next;
	uevent_kind		kind;
	bool			added;
	int32			index;
	char			devpath[64];
	char			variables[256];
};

/*!	What the thread knows about each pad it announced, so that a removal can
	repeat the variables Linux repeats, when the pad is gone already.
*/
struct input_record {
	char*		inputVariables;		// input<N>'s uevent variables
	char*		eventVariables;		// event<N>'s
	char*		idProperties;		// ID_INPUT... (group 2)
};

static mutex sUeventLock = MUTEX_INITIALIZER("renguin uevents");
static ConditionVariable sUeventCondition;
static uevent_item* sUeventHead = NULL;
static uevent_item* sUeventTail = NULL;
static thread_id sUeventThread = -1;
static bool sUeventQuit = false;
static bool sUeventStarted = false;
static const int32 kMaxQueuedUevents = 256;
static int32 sUeventQueued = 0;
static uint64 sUeventsDropped = 0;
static bool sGamepadListening = false;
static bigtime_t sSoundRescanAt = 0;
static uint64 sSequence = 0;
static input_record sInputs[GAMEPAD_MAX_DEVICES];
static char sSoundCards[kMaxSoundCards][32];
static int32 sSoundCardCount = 0;

static const char* const kUSBDriverName = "renguin_sysfs";


static bool
uevents_running()
{
	return sUeventStarted && !sUeventQuit;
}


/*!	PR #99 review: at most kMaxQueuedUevents wait for the thread; past
	that an event is dropped and counted (a source that changes faster
	than the thread sends, or a stuck thread, cannot take kernel memory
	without bound). Linux drops uevents to full sockets too.
*/
static void
queue_item(uevent_item* item)
{
	MutexLocker locker(sUeventLock);
	if (sUeventQuit) {
		free(item);
		return;
	}
	if (sUeventQueued >= kMaxQueuedUevents) {
		sUeventsDropped++;
		if ((sUeventsDropped & (sUeventsDropped - 1)) == 0) {
			dprintf("renguin: %" B_PRIu64 " uevents dropped (queue full)\n",
				sUeventsDropped);
		}
		free(item);
		return;
	}
	sUeventQueued++;
	item->next = NULL;
	if (sUeventTail != NULL)
		sUeventTail->next = item;
	else
		sUeventHead = item;
	sUeventTail = item;
	sUeventCondition.NotifyAll();
}


static void
input_listener(void* cookie, int32 index, bool added)
{
	uevent_item* item = (uevent_item*)calloc(1, sizeof(uevent_item));
	if (item == NULL)
		return;
	item->kind = UEVENT_INPUT;
	item->added = added;
	item->index = index;
	queue_item(item);
}


/*!	The stack's notify hooks (under its explore lock): the device goes into
	(or out of) the cache, and a uevent is queued once uevents run. The
	cookie is the cache slot.
*/
static status_t
usb_device_added(usb_device device, void** _cookie)
{
	usb_module_info* usb = sUSB;
	if (usb == NULL)
		return B_ERROR;
	usb_entry entry;
	const usb_device_descriptor* descriptor
		= usb->get_device_descriptor(device);
	if (descriptor == NULL || !usb_name(usb, device, &entry))
		return B_ERROR;
	entry.descriptor = *descriptor;

	int32 slot = -1;
	{
		MutexLocker locker(sUSBLock);
		for (int32 i = 0; i < kMaxUSBDevices; i++) {
			if (!sUSBCacheUsed[i]) {
				slot = i;
				sUSBCacheUsed[i] = true;
				sUSBCache[i] = entry;
				break;
			}
		}
	}
	if (slot < 0)
		return B_NO_MEMORY;
	*_cookie = (void*)(addr_t)(slot + 1);

	if (!sUSBInitialScan && uevents_running()) {
		uevent_item* item = (uevent_item*)calloc(1, sizeof(uevent_item));
		if (item != NULL) {
			item->kind = UEVENT_USB;
			item->added = true;
			snprintf(item->devpath, sizeof(item->devpath), "/devices/usb/%s",
				entry.name);
			sys_text text = { item->variables, 0, sizeof(item->variables) };
			usb_uevent(text, entry, entry.descriptor);
			queue_item(item);
		}
	}
	return B_OK;
}


static status_t
usb_device_removed(void* cookie)
{
	int32 slot = (int32)(addr_t)cookie - 1;
	if (slot < 0 || slot >= kMaxUSBDevices)
		return B_OK;
	usb_entry entry;
	{
		MutexLocker locker(sUSBLock);
		entry = sUSBCache[slot];
		sUSBCacheUsed[slot] = false;
	}
	if (uevents_running()) {
		uevent_item* item = (uevent_item*)calloc(1, sizeof(uevent_item));
		if (item != NULL) {
			item->kind = UEVENT_USB;
			item->added = false;
			snprintf(item->devpath, sizeof(item->devpath), "/devices/usb/%s",
				entry.name);
			sys_text text = { item->variables, 0, sizeof(item->variables) };
			usb_uevent(text, entry, entry.descriptor);
			queue_item(item);
		}
	}
	return B_OK;
}


static const usb_notify_hooks kUSBHooks = {
	&usb_device_added,
	&usb_device_removed
};


//! Registers the notify-only USB driver once (the cache's source).
static void
usb_cache_start()
{
	MutexLocker locker(sUSBStartLock);
	if (sUSBListening)
		return;
	usb_module_info* usb = usb_module();
	if (usb == NULL)
		return;
	if (usb->register_driver(kUSBDriverName, NULL, 0, NULL) != B_OK)
		return;
	sUSBInitialScan = true;
	sUSBListening = usb->install_notify(kUSBDriverName, &kUSBHooks) == B_OK;
	sUSBInitialScan = false;
}


//! MurmurHash2 (Austin Appleby, public domain), as libudev's filters use.
static uint32
murmur_hash2(const char* key, size_t length, uint32 seed)
{
	const uint32 m = 0x5bd1e995;
	const int r = 24;
	uint32 h = seed ^ (uint32)length;
	const uint8* data = (const uint8*)key;
	while (length >= 4) {
		uint32 k = data[0] | (data[1] << 8) | (data[2] << 16)
			| ((uint32)data[3] << 24);
		k *= m;
		k ^= k >> r;
		k *= m;
		h *= m;
		h ^= k;
		data += 4;
		length -= 4;
	}
	switch (length) {
		case 3:
			h ^= data[2] << 16;
			// fall through
		case 2:
			h ^= data[1] << 8;
			// fall through
		case 1:
			h ^= data[0];
			h *= m;
	}
	h ^= h >> 13;
	h *= m;
	h ^= h >> 15;
	return h;
}


//! Appends "KEY=VALUE\0" for every line of \a lines.
static size_t
append_lines(char* buffer, size_t offset, size_t size, const char* lines)
{
	if (lines == NULL)
		return offset;
	while (*lines != '\0') {
		const char* end = strchr(lines, '\n');
		size_t length = end != NULL ? (size_t)(end - lines) : strlen(lines);
		if (length > 0 && offset + length + 1 <= size) {
			memcpy(buffer + offset, lines, length);
			buffer[offset + length] = '\0';
			offset += length + 1;
		}
		lines += length;
		if (*lines == '\n')
			lines++;
	}
	return offset;
}


static size_t
append_string(char* buffer, size_t offset, size_t size, const char* format,
	...)
{
	if (offset >= size)
		return offset;
	va_list args;
	va_start(args, format);
	int length = vsnprintf(buffer + offset, size - offset, format, args);
	va_end(args);
	if (length < 0 || offset + length + 1 > size)
		return offset;
	return offset + length + 1;
}


static uint32
to_big_endian(uint32 value)
{
	return B_HOST_TO_BENDIAN_INT32(value);
}


/*!	Sends one uevent: the kernel's format to groups 1 and 4, udevd's to
	group 2. \a variables are the device's uevent lines; \a udevExtra the
	properties udevd would add.
*/
static void
send_uevent(bool added, const char* devpath, const char* subsystem,
	const char* variables, const char* udevExtra)
{
	static const size_t kSize = 4096;
	char* buffer = (char*)malloc(kSize * 2);
	if (buffer == NULL)
		return;
	MemoryDeleter deleter(buffer);
	const char* action = added ? "add" : "remove";
	uint64 sequence = ++sSequence;

	// kernel format: "add@/devices/..." then the variables
	size_t length = append_string(buffer, 0, kSize, "%s@%s", action, devpath);
	size_t properties = length;
	length = append_string(buffer, length, kSize, "ACTION=%s", action);
	length = append_string(buffer, length, kSize, "DEVPATH=%s", devpath);
	length = append_string(buffer, length, kSize, "SUBSYSTEM=%s", subsystem);
	length = append_lines(buffer, length, kSize, variables);
	length = append_string(buffer, length, kSize, "SEQNUM=%" B_PRIu64,
		sequence);
	renguin_uevent_broadcast(0x1 | 0x4, buffer, length);

	// udevd's format: a header, then the same properties and udevd's own
	struct monitor_netlink_header {
		char	prefix[8];
		uint32	magic;
		uint32	header_size;
		uint32	properties_off;
		uint32	properties_len;
		uint32	filter_subsystem_hash;
		uint32	filter_devtype_hash;
		uint32	filter_tag_bloom_hi;
		uint32	filter_tag_bloom_lo;
	};
	char* udev = buffer + kSize;
	monitor_netlink_header* header = (monitor_netlink_header*)udev;
	memset(header, 0, sizeof(*header));
	strcpy(header->prefix, "libudev");
	header->magic = to_big_endian(0xfeedcafe);
	header->header_size = sizeof(*header);
	header->properties_off = sizeof(*header);
	header->filter_subsystem_hash
		= to_big_endian(murmur_hash2(subsystem, strlen(subsystem), 0));
	size_t udevLength = sizeof(*header);
	size_t bodyLength = min_c(length - properties, kSize - sizeof(*header));
		// (PR #99 review: the udevd copy has the header in front)
	memcpy(udev + udevLength, buffer + properties, bodyLength);
	udevLength += bodyLength;
	udevLength = append_lines(udev, udevLength, kSize, udevExtra);
	udevLength = append_string(udev, udevLength, kSize,
		"USEC_INITIALIZED=%" B_PRId64, system_time());
	header->properties_len = udevLength - sizeof(*header);
	renguin_uevent_broadcast(0x2, udev, udevLength);
	TRACE("uevent %s %s (%zu bytes)\n", action, devpath, length);
}


static char*
text_copy(const char* text)
{
	return strdup(text != NULL ? text : "");
}


static void
input_record_clear(int32 index)
{
	input_record& record = sInputs[index];
	free(record.inputVariables);
	free(record.eventVariables);
	free(record.idProperties);
	memset(&record, 0, sizeof(record));
}


//! Remembers pad \a index (true if it is there).
static bool
input_record_fill(int32 index)
{
	input_record_clear(index);
	gamepad_device_info* info = input_info(index);
	if (info == NULL)
		return false;
	MemoryDeleter deleter(info);
	char* text = (char*)malloc(RENGUIN_SYSFS_ATTR_MAX);
	if (text == NULL)
		return false;
	MemoryDeleter textDeleter(text);
	sys_text out = { text, 0, RENGUIN_SYSFS_ATTR_MAX };
	text[0] = '\0';
	input_uevent(out, *info);
	sInputs[index].inputVariables = text_copy(text);
	out.size = 0;
	text[0] = '\0';
	event_uevent(out, index);
	sInputs[index].eventVariables = text_copy(text);
	out.size = 0;
	text[0] = '\0';
	input_id_properties(out, *info);
	sInputs[index].idProperties = text_copy(text);
	return sInputs[index].inputVariables != NULL
		&& sInputs[index].eventVariables != NULL
		&& sInputs[index].idProperties != NULL;
}


static void
handle_input(int32 index, bool added)
{
	if (index < 0 || index >= GAMEPAD_MAX_DEVICES)
		return;
	char inputPath[64], eventPath[64];
	snprintf(inputPath, sizeof(inputPath),
		"/devices/virtual/input/input%" B_PRId32, index);
	snprintf(eventPath, sizeof(eventPath), "%s/event%" B_PRId32, inputPath,
		index);
	if (added) {
		if (!input_record_fill(index))
			return;
		const input_record& record = sInputs[index];
		send_uevent(true, inputPath, "input", record.inputVariables,
			record.idProperties);
		send_uevent(true, eventPath, "input", record.eventVariables,
			record.idProperties);
		return;
	}
	const input_record& record = sInputs[index];
	if (record.inputVariables == NULL)
		return;
	send_uevent(false, eventPath, "input", record.eventVariables,
		record.idProperties);
	send_uevent(false, inputPath, "input", record.inputVariables,
		record.idProperties);
	input_record_clear(index);
}


//! Compares the sound cards with the last list: uevents for the changes.
static void
rescan_sound(bool announce)
{
	sound_card cards[kMaxSoundCards];
	int32 count = sound_cards(cards, kMaxSoundCards);
	// cards are numbered by position: a change at position i is a removal
	// and an addition there
	int32 common = 0;
	while (common < count && common < sSoundCardCount
		&& strcmp(cards[common].id, sSoundCards[common]) == 0) {
		common++;
	}
	char path[64];
	for (int32 i = sSoundCardCount - 1; announce && i >= common; i--) {
		snprintf(path, sizeof(path), "/devices/virtual/sound/card%" B_PRId32,
			i);
		send_uevent(false, path, "sound", NULL, NULL);
	}
	for (int32 i = common; announce && i < count; i++) {
		snprintf(path, sizeof(path), "/devices/virtual/sound/card%" B_PRId32,
			i);
		send_uevent(true, path, "sound", NULL, NULL);
	}
	for (int32 i = 0; i < count; i++)
		strlcpy(sSoundCards[i], cards[i].id, sizeof(sSoundCards[i]));
	sSoundCardCount = count;
}


static status_t
uevent_thread(void*)
{
	while (true) {
		uevent_item* item = NULL;
		bool soundDue = false;
		{
			MutexLocker locker(sUeventLock);
			while (sUeventHead == NULL && !sUeventQuit) {
				bigtime_t timeout = sSoundRescanAt != 0
					? sSoundRescanAt - system_time() : B_INFINITE_TIMEOUT;
				if (sSoundRescanAt != 0 && timeout <= 0)
					break;
				ConditionVariableEntry entry;
				sUeventCondition.Add(&entry);
				locker.Unlock();
				entry.Wait(B_RELATIVE_TIMEOUT, sSoundRescanAt != 0
					? timeout : B_INFINITE_TIMEOUT);
				locker.Lock();
			}
			if (sUeventQuit)
				break;
			if (sUeventHead != NULL) {
				item = sUeventHead;
				sUeventHead = item->next;
				if (sUeventHead == NULL)
					sUeventTail = NULL;
				sUeventQueued--;
			} else if (sSoundRescanAt != 0
				&& system_time() >= sSoundRescanAt) {
				sSoundRescanAt = 0;
				soundDue = true;
			}
		}
		if (soundDue) {
			rescan_sound(true);
			continue;
		}
		if (item == NULL)
			continue;
		switch (item->kind) {
			case UEVENT_INPUT:
				handle_input(item->index, item->added);
				break;
			case UEVENT_USB:
			{
				send_uevent(item->added, item->devpath, "usb",
					item->variables, NULL);
				// a USB audio device's card appears or goes a little later
				MutexLocker locker(sUeventLock);
				sSoundRescanAt = system_time() + 1000000;
				break;
			}
			case UEVENT_SOUND_RESCAN:
				rescan_sound(true);
				break;
		}
		free(item);
	}
	return B_OK;
}


void
renguin_uevent_start()
{
	{
		MutexLocker locker(sUeventLock);
		if (sUeventStarted)
			return;
		sUeventStarted = true;
		sUeventQuit = false;
		sUeventCondition.Init(&sUeventCondition, "renguin uevents");
	}

	// What there is now (no events for it, as on Linux), then the sources.
	for (int32 i = 0; i < GAMEPAD_MAX_DEVICES; i++)
		input_record_fill(i);
	rescan_sound(false);

	thread_id thread = spawn_kernel_thread(&uevent_thread, "renguin uevents",
		B_NORMAL_PRIORITY, NULL);
	if (thread < 0) {
		dprintf("renguin: no uevent thread: %s\n", strerror(thread));
		return;
	}
	sUeventThread = thread;
	resume_thread(thread);

	gamepad_module_info* gamepad = gamepad_module();
	if (gamepad != NULL && gamepad->add_listener(&input_listener, NULL) == B_OK)
		sGamepadListening = true;
	usb_cache_start();
	dprintf("renguin: uevents started (input %s, USB %s)\n",
		sGamepadListening ? "yes" : "no", sUSBListening ? "yes" : "no");
}


void
renguin_sysfs_uninit()
{
	if (sGamepadListening)
		sGamepad->remove_listener(&input_listener, NULL);
	if (sUSBListening) {
		sUSB->uninstall_notify(kUSBDriverName);
			// its device_removed hooks run here: they empty the cache and
			// queue "remove" events, which the thread may still send or
			// which are freed below
		sUSBListening = false;
	}
	if (sUeventThread >= 0) {
		{
			MutexLocker locker(sUeventLock);
			sUeventQuit = true;
			sUeventCondition.NotifyAll();
		}
		status_t result;
		wait_for_thread(sUeventThread, &result);
		sUeventThread = -1;
	}
	{
		MutexLocker locker(sUeventLock);
		while (sUeventHead != NULL) {
			uevent_item* item = sUeventHead;
			sUeventHead = item->next;
			free(item);
		}
		sUeventTail = NULL;
		sUeventQueued = 0;
	}
	for (int32 i = 0; i < GAMEPAD_MAX_DEVICES; i++)
		input_record_clear(i);
	if (sGamepad != NULL)
		put_module(GAMEPAD_MODULE_NAME);
	{
		MutexLocker locker(sUSBLock);
		memset(sUSBCacheUsed, 0, sizeof(sUSBCacheUsed));
	}
	if (sUSB != NULL)
		put_module(B_USB_MODULE_NAME);
	sGamepad = NULL;
	sUSB = NULL;
	sGamepadTried = sUSBTried = false;
}
