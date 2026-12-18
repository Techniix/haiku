/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The bluetooth_hid driver (RenkuOS #396, relay M-22 b), without a radio:
	this test plays the bluetooth_server's part on the control device, as
	bluetooth_hid.h describes it. It gives a gamepad's identity
	(BLUETOOTH_HID_SET_IDENTITY, Renga) and report descriptor
	(BLUETOOTH_HID_CREATE), and writes input reports. Per relay M-23 the
	pad must reach Renga's gamepad path (F-42) like a USB one: a BJoystick
	node and a /dev/input/event node for SDL and Linux programs.

	  bluetooth_hid.control         /dev/input/bluetooth_hid/control opens
	  bluetooth_hid.create          a D-input pad descriptor is taken
	  bluetooth_hid.joystick_node   /dev/joystick/bluetooth/<n> appears
	  bluetooth_hid.evdev_identity  a new /dev/input/event node, bus
	                                Bluetooth, the vendor, product, version
	                                and name given
	  bluetooth_hid.evdev_input     a report written to the control device
	                                arrives as EV_KEY (button 1 down) and
	                                EV_ABS (X axis)
	  bluetooth_hid.identity_busy   no identity change once created
	  bluetooth_hid.removed         closing the control device removes the
	                                event and joystick nodes, also while both
	                                are still open
	  bluetooth_hid.no_identity     without an identity: bus Bluetooth and
	                                a generic name
	  bluetooth_hid.bad_descriptor  an empty descriptor is refused
*/


#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <OS.h>

#include <bluetooth_hid.h>

#include <linux/input.h>

#include <set>
#include <string>


#define SUITE "bluetooth_hid"

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[512];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


// The D-input pad of gamepad_protocol_test: gamepad application, 16
// buttons, a hat, X, Y, Z, Rz as 8-bit values; reports of 7 bytes.
static const uint8 kDescriptor[] = {
	0x05, 0x01, 0x09, 0x05, 0xa1, 0x01,
	0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01,
	0x75, 0x01, 0x95, 0x10, 0x81, 0x02,
	0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07, 0x35, 0x00,
	0x46, 0x3b, 0x01, 0x65, 0x14, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
	0x75, 0x04, 0x95, 0x01, 0x81, 0x03,
	0x65, 0x00, 0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,
	0x15, 0x00, 0x26, 0xff, 0x00, 0x75, 0x08, 0x95, 0x04, 0x81, 0x02,
	0xc0
};


static std::set<std::string>
list_dir(const char* path, const char* prefix)
{
	std::set<std::string> names;
	DIR* dir = opendir(path);
	if (dir == NULL)
		return names;
	while (struct dirent* entry = readdir(dir)) {
		if (entry->d_name[0] == '.')
			continue;
		if (strncmp(entry->d_name, prefix, strlen(prefix)) == 0)
			names.insert(entry->d_name);
	}
	closedir(dir);
	return names;
}


//!	Waits up to 3 s for a name in \a path that is not in \a before.
static std::string
wait_new(const char* path, const char* prefix,
	const std::set<std::string>& before)
{
	for (int i = 0; i < 30; i++) {
		std::set<std::string> now = list_dir(path, prefix);
		for (std::set<std::string>::iterator it = now.begin();
				it != now.end(); it++) {
			if (before.find(*it) == before.end())
				return *it;
		}
		snooze(100000);
	}
	return "";
}


//!	Waits up to 3 s for \a path to be gone.
static bool
wait_gone(const char* path)
{
	for (int i = 0; i < 30; i++) {
		if (access(path, F_OK) != 0)
			return true;
		snooze(100000);
	}
	return false;
}


static int
create(int control, const bluetooth_hid_identity* identity,
	const uint8* descriptor, uint32 length)
{
	if (identity != NULL
		&& ioctl(control, BLUETOOTH_HID_SET_IDENTITY,
			(void*)identity, sizeof(*identity)) != 0) {
		return errno;
	}
	static bluetooth_hid_create_info info;
	memset(&info, 0, sizeof(info));
	info.descriptor_length = length;
	memcpy(info.descriptor, descriptor, length);
	return ioctl(control, BLUETOOTH_HID_CREATE, &info, sizeof(info)) == 0
		? 0 : errno;
}


int
main()
{
	int control = open(BLUETOOTH_HID_CONTROL_PATH, O_RDWR);
	report("control", control >= 0, "open %s: %s", BLUETOOTH_HID_CONTROL_PATH,
		control >= 0 ? "ok" : strerror(errno));
	if (control < 0) {
		printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
		return 1;
	}

	std::set<std::string> eventsBefore = list_dir("/dev/input", "event");
	std::set<std::string> padsBefore = list_dir("/dev/joystick/bluetooth",
		"");

	bluetooth_hid_identity identity;
	memset(&identity, 0, sizeof(identity));
	identity.vendor = 0x2dc8;
	identity.product = 0x6012;
	identity.version = 0x0100;
	strlcpy(identity.name, "Renga test Bluetooth pad", sizeof(identity.name));
	strlcpy(identity.uniq, "e4:17:d8:00:00:01", sizeof(identity.uniq));
	int error = create(control, &identity, kDescriptor, sizeof(kDescriptor));
	report("create", error == 0, "identity and descriptor (%zu bytes): %s",
		sizeof(kDescriptor), strerror(error));

	std::string pad = wait_new("/dev/joystick/bluetooth", "", padsBefore);
	report("joystick_node", !pad.empty(), "/dev/joystick/bluetooth/%s",
		pad.empty() ? "(none)" : pad.c_str());

	std::string event = wait_new("/dev/input", "event", eventsBefore);
	std::string eventPath = "/dev/input/" + event;
	int eventFD = event.empty() ? -1 : open(eventPath.c_str(), O_RDONLY);
	struct input_id id;
	memset(&id, 0, sizeof(id));
	char name[128] = "";
	bool gotID = eventFD >= 0 && ioctl(eventFD, EVIOCGID, &id) >= 0;
	bool gotName = eventFD >= 0
		&& ioctl(eventFD, EVIOCGNAME(sizeof(name)), name) > 0;
	report("evdev_identity", gotID && gotName && id.bustype == BUS_BLUETOOTH
		&& id.vendor == 0x2dc8 && id.product == 0x6012
		&& id.version == 0x0100
		&& strcmp(name, "Renga test Bluetooth pad") == 0,
		"%s: bus 0x%x vendor %04x product %04x version %04x name \"%s\"",
		event.empty() ? "no event node" : eventPath.c_str(), id.bustype,
		id.vendor, id.product, id.version, name);

	// button 1 down, hat centered (8), X right
	bool keyDown = false, axisX = false;
	int events = 0;
	if (eventFD >= 0) {
		snooze(200000);
			// the bridge's reader starts with the open
		static const uint8 kReport[7] = { 0x01, 0x00, 0x08, 0xff, 0x80, 0x80,
			0x80 };
		for (int attempt = 0; attempt < 3 && !(keyDown && axisX); attempt++) {
			write(control, kReport, sizeof(kReport));
			bigtime_t end = system_time() + 1000000;
			while (system_time() < end && !(keyDown && axisX)) {
				struct pollfd poller = { eventFD, POLLIN, 0 };
				if (poll(&poller, 1, 100) <= 0)
					continue;
				struct input_event input;
				if (read(eventFD, &input, sizeof(input))
						!= (ssize_t)sizeof(input)) {
					break;
				}
				events++;
				if (input.type == EV_KEY && input.value == 1)
					keyDown = true;
				if (input.type == EV_ABS && input.code == ABS_X)
					axisX = true;
			}
		}
	}
	report("evdev_input", keyDown && axisX, "%d events read: button down %d, "
		"ABS_X %d", events, keyDown, axisX);

	error = ioctl(control, BLUETOOTH_HID_SET_IDENTITY, &identity,
		sizeof(identity)) == 0 ? 0 : errno;
	report("identity_busy", error == B_BUSY, "after create: %s (want %s)",
		strerror(error), strerror(B_BUSY));

	// The event and joystick nodes stay open: both must go anyway. An open
	// joystick node keeps the driver's device until it is closed (its
	// "removed" path, not the delete path); the event node belongs to the
	// gamepad core and goes with the device's DeviceRemoved().
	std::string padPath = "/dev/joystick/bluetooth/" + pad;
	int padFD = pad.empty() ? -1 : open(padPath.c_str(), O_RDONLY);
	close(control);
	bool eventGone = !event.empty() && wait_gone(eventPath.c_str());
	bool padGone = !pad.empty() && wait_gone(padPath.c_str());
	report("removed", padFD >= 0 && eventGone && padGone, "with %s and %s "
		"still open (%s): event node gone %d, joystick node gone %d",
		eventPath.c_str(), padPath.c_str(), padFD >= 0 ? "ok" : "not opened",
		eventGone, padGone);
	if (eventFD >= 0)
		close(eventFD);
	if (padFD >= 0)
		close(padFD);

	// no identity: still a Bluetooth pad
	control = open(BLUETOOTH_HID_CONTROL_PATH, O_RDWR);
	eventsBefore = list_dir("/dev/input", "event");
	error = control >= 0 ? create(control, NULL, kDescriptor,
		sizeof(kDescriptor)) : errno;
	event = error == 0 ? wait_new("/dev/input", "event", eventsBefore) : "";
	eventPath = "/dev/input/" + event;
	eventFD = event.empty() ? -1 : open(eventPath.c_str(), O_RDONLY);
	memset(&id, 0, sizeof(id));
	name[0] = '\0';
	gotID = eventFD >= 0 && ioctl(eventFD, EVIOCGID, &id) >= 0;
	gotName = eventFD >= 0
		&& ioctl(eventFD, EVIOCGNAME(sizeof(name)), name) > 0;
	report("no_identity", gotID && gotName && id.bustype == BUS_BLUETOOTH
		&& strcmp(name, "Bluetooth HID 0000:0000") == 0,
		"create: %s; %s: bus 0x%x name \"%s\"", strerror(error),
		event.empty() ? "no event node" : eventPath.c_str(), id.bustype, name);
	if (eventFD >= 0)
		close(eventFD);
	if (control >= 0)
		close(control);
	if (!event.empty())
		wait_gone(eventPath.c_str());

	control = open(BLUETOOTH_HID_CONTROL_PATH, O_RDWR);
	error = control >= 0 ? create(control, NULL, kDescriptor, 0) : errno;
	report("bad_descriptor", error != 0, "an empty descriptor: %s",
		strerror(error));
	if (control >= 0)
		close(control);

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
