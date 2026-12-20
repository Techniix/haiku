/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _LAPTOP_INPUT_SETTINGS_H
#define _LAPTOP_INPUT_SETTINGS_H


#include <driver_settings.h>
#include <SupportDefs.h>


/*!	Renga (relay M-22 item c): the on/off switches of the laptop input
	drivers imported from RenkuOS. Each switch is one boolean in the driver
	settings file of its driver (~/config/settings/kernel/drivers/<file>),
	read when the driver looks at a device, so a change takes effect at the
	next start. A missing file or line means the default, which is on.

	The Control Panel's "Mouse, keyboard and touchpad" page writes them.
	The SMBus (InterTouch) switch has three states and lives in
	<synaptics_intertouch.h>: no line is automatic (the known touchpads
	only), "intertouch true" always tries and "intertouch false" never does.
*/


// i2c_hid: the Precision Touchpad protocol handler. Off: a Precision
// Touchpad stays in mouse mode (one finger, no two finger scrolling).
#define LAPTOP_INPUT_PTP_SETTINGS		"i2c_hid"
#define LAPTOP_INPUT_PTP_PARAMETER		"precision_touchpad"

// i2c_elan: the native Elan I2C protocol driver. Off: the driver leaves
// the touchpad alone (i2c_hid takes it if it is also a HID device).
#define LAPTOP_INPUT_ELAN_SETTINGS		"i2c_elan"
#define LAPTOP_INPUT_ELAN_PARAMETER		"enabled"

// thinkpad_hkey: the ThinkPad Fn keys (volume, brightness, mic mute).
#define LAPTOP_INPUT_HKEY_SETTINGS		"thinkpad_hkey"
#define LAPTOP_INPUT_HKEY_PARAMETER		"enabled"


/*!	Returns the boolean \a parameter of the driver settings file \a
	settings, or \a byDefault if it is not set. Works in the kernel and in
	userland (libroot has the same driver settings API).
*/
static inline bool
laptop_input_setting(const char* settings, const char* parameter,
	bool byDefault)
{
	void* handle = load_driver_settings(settings);
	if (handle == NULL)
		return byDefault;
	bool value = get_driver_boolean_parameter(handle, parameter, byDefault,
		true);
	unload_driver_settings(handle);
	return value;
}


#endif	// _LAPTOP_INPUT_SETTINGS_H
