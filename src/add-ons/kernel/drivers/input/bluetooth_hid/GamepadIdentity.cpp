/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


//!	The identity of a Bluetooth gamepad's evdev node (GamepadEvdevBridge.h).


#include "Driver.h"
#include "HIDDevice.h"
#include "GamepadEvdevBridge.h"

#include <stdio.h>
#include <string.h>

#include <linux/input.h>


status_t
gamepad_hid_get_identity(HIDDevice* device, gamepad_hid_identity& identity)
{
	// what the bluetooth_server gave with BLUETOOTH_HID_SET_IDENTITY (the
	// device's SDP Device ID record), zeroed if it gave nothing
	const bluetooth_hid_identity& given = device->Identity();
	identity.bus = BUS_BLUETOOTH;
	identity.vendor = given.vendor;
	identity.product = given.product;
	identity.version = given.version;

	strlcpy(identity.name, given.name, sizeof(identity.name));
	if (identity.name[0] == '\0') {
		snprintf(identity.name, sizeof(identity.name),
			"Bluetooth HID %04x:%04x", identity.vendor, identity.product);
	}
	strlcpy(identity.uniq, given.uniq, sizeof(identity.uniq));
	snprintf(identity.phys, sizeof(identity.phys), "bluetooth_hid/%s",
		given.uniq[0] != '\0' ? given.uniq : "unknown");
	return B_OK;
}
