/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef _DRIVER_POLICY_H
#define _DRIVER_POLICY_H


/*!	Driver choice (docs/design/driver-choice.md, relay M-12/M-13): the
	interpretation of the policy file ~/config/settings/kernel/drivers/
	driver_policy, shared by the kernel (which decides which driver may run
	a device) and the tools (libdriverchoice, the drivers command, the
	Control Panel page).

	The file is driver_settings:

		version 1
		device pci 14c3 7922 [<subvendor> <subdevice>] [at <location>] {
			state  chosen | disabled
			driver <name>			(chosen only)
			since  "<ISO time>"
			reason "<text>"			(optional)
		}
		device usb <vendor> <product> [interface <n>] [at <port path>] { ... }
		driver <name> {
			copy system | non-packaged | user
		}

	A device without an entry is Default. The most specific entry for a
	device applies: a location counts most, then subsystem IDs or a USB
	interface, then the IDs. A file that does not validate is ignored as a
	whole (Default everywhere): it is never half-applied.

	Header-only and free of kernel types beyond driver_settings, so that it
	is tested in userland (3rdparty/ce/tests/driver_choice/
	driver_policy_test).
*/


#include <stdlib.h>
#include <string.h>

#include <driver_settings.h>


#ifdef __cplusplus
extern "C" {
#endif


#define DRIVER_POLICY_FILE_NAME		"driver_policy"
#define DRIVER_POLICY_VERSION		1
#define DRIVER_POLICY_MAX_LOCATION	32

enum {
	DRIVER_POLICY_BUS_PCI = 1,
	DRIVER_POLICY_BUS_USB = 2
};

typedef enum {
	DRIVER_POLICY_DEFAULT = 0,
	DRIVER_POLICY_CHOSEN,
	DRIVER_POLICY_DISABLED
} driver_policy_state;

typedef enum {
	DRIVER_POLICY_COPY_SYSTEM = 0,
	DRIVER_POLICY_COPY_NON_PACKAGED,
	DRIVER_POLICY_COPY_USER
} driver_policy_copy;

/*!	Why driver_policy_allows() answered as it did. */
typedef enum {
	DRIVER_POLICY_REASON_DEFAULT = 0,		// allowed: no entry, a default
	DRIVER_POLICY_REASON_CHOSEN,			// allowed: the chosen driver
	DRIVER_POLICY_REASON_CHOSEN_MISSING,	// allowed: the chosen one is
											// not installed, so Default
	DRIVER_POLICY_REASON_NOT_CHOSEN,		// refused: another one is chosen
	DRIVER_POLICY_REASON_ALTERNATIVE,		// refused: alternative, not chosen
	DRIVER_POLICY_REASON_DISABLED,			// refused: the device is disabled
	DRIVER_POLICY_REASON_NOT_NATIVE,		// refused: safe mode, native only
	DRIVER_POLICY_REASON_NOT_DEFAULT_TABLE,	// refused: the defaults table
											// names another driver
	DRIVER_POLICY_REASON_OTHER_MECHANISM	// refused (kernel): a driver of
											// the other mechanism (legacy or
											// new-style) runs the device
} driver_policy_reason;

/*!	A device as the policy names it. For PCI, \c product is the device ID;
	\c interface is -1 when not known or not USB; \c location is "" when
	not known (a rule with a location then does not match).
*/
typedef struct {
	int			bus;
	unsigned	vendor;
	unsigned	product;
	unsigned	subvendor;
	unsigned	subdevice;
	int			has_subsystem;
	int			interface;
	char		location[DRIVER_POLICY_MAX_LOCATION];
} driver_policy_device;

/*!	The entry that applies to a device. \c driver, \c since and \c reason
	point into the settings (valid while they are loaded); NULL if absent.
*/
typedef struct {
	driver_policy_state	state;
	const char*			driver;
	const char*			since;
	const char*			reason;
	int					specificity;	// 0: no entry
} driver_policy_entry;


// #pragma mark - helpers


static inline int
driver_policy_parse_hex(const char* text, unsigned maximum, unsigned* _value)
{
	if (text == NULL || text[0] == '\0' || strlen(text) > 8)
		return 0;
	unsigned value = 0;
	for (const char* c = text; *c != '\0'; c++) {
		unsigned digit;
		if (*c >= '0' && *c <= '9')
			digit = (unsigned)(*c - '0');
		else if (*c >= 'a' && *c <= 'f')
			digit = (unsigned)(*c - 'a' + 10);
		else if (*c >= 'A' && *c <= 'F')
			digit = (unsigned)(*c - 'A' + 10);
		else
			return 0;
		value = value * 16 + digit;
		if (value > maximum)
			return 0;
	}
	*_value = value;
	return 1;
}


static inline const driver_parameter*
driver_policy_find(const driver_parameter* parameters, int count,
	const char* name)
{
	for (int i = 0; i < count; i++) {
		if (parameters[i].name != NULL && strcmp(parameters[i].name, name) == 0)
			return &parameters[i];
	}
	return NULL;
}


static inline const char*
driver_policy_value(const driver_parameter* entry, const char* name)
{
	const driver_parameter* parameter = driver_policy_find(entry->parameters,
		entry->parameter_count, name);
	if (parameter == NULL || parameter->value_count != 1)
		return NULL;
	return parameter->values[0];
}


/*!	Parses the values of a "device" line into \a device (which then names
	what the rule requires). Returns 0 if the line is malformed.
*/
static inline int
driver_policy_parse_device(const driver_parameter* line,
	driver_policy_device* device)
{
	memset(device, 0, sizeof(*device));
	device->interface = -1;
	int count = line->value_count;
	char** values = line->values;
	if (count < 3)
		return 0;
	if (strcmp(values[0], "pci") == 0)
		device->bus = DRIVER_POLICY_BUS_PCI;
	else if (strcmp(values[0], "usb") == 0)
		device->bus = DRIVER_POLICY_BUS_USB;
	else
		return 0;
	if (!driver_policy_parse_hex(values[1], 0xffff, &device->vendor)
		|| !driver_policy_parse_hex(values[2], 0xffff, &device->product))
		return 0;
	int i = 3;
	if (device->bus == DRIVER_POLICY_BUS_PCI && i + 1 < count
		&& strcmp(values[i], "at") != 0) {
		if (!driver_policy_parse_hex(values[i], 0xffff, &device->subvendor)
			|| !driver_policy_parse_hex(values[i + 1], 0xffff,
				&device->subdevice))
			return 0;
		device->has_subsystem = 1;
		i += 2;
	}
	if (device->bus == DRIVER_POLICY_BUS_USB && i + 1 < count
		&& strcmp(values[i], "interface") == 0) {
		unsigned interface;
		if (!driver_policy_parse_hex(values[i + 1], 0xff, &interface))
			return 0;
		device->interface = (int)interface;
		i += 2;
	}
	if (i + 1 < count && strcmp(values[i], "at") == 0) {
		size_t length = strlen(values[i + 1]);
		if (length == 0 || length >= DRIVER_POLICY_MAX_LOCATION)
			return 0;
		memcpy(device->location, values[i + 1], length + 1);
		i += 2;
	}
	return i == count;
}


/*!	How specifically the rule \a rule matches \a device: 0 if it does not
	match, else 1 (IDs) + 2 (subsystem or interface) + 4 (location).
*/
static inline int
driver_policy_match(const driver_policy_device* rule,
	const driver_policy_device* device)
{
	if (rule->bus != device->bus || rule->vendor != device->vendor
		|| rule->product != device->product)
		return 0;
	int specificity = 1;
	if (rule->has_subsystem) {
		if (!device->has_subsystem || rule->subvendor != device->subvendor
			|| rule->subdevice != device->subdevice)
			return 0;
		specificity += 2;
	}
	if (rule->interface >= 0) {
		if (rule->interface != device->interface)
			return 0;
		specificity += 2;
	}
	if (rule->location[0] != '\0') {
		if (strcmp(rule->location, device->location) != 0)
			return 0;
		specificity += 4;
	}
	return specificity;
}


static inline int
driver_policy_same_rule(const driver_policy_device* a,
	const driver_policy_device* b)
{
	return a->bus == b->bus && a->vendor == b->vendor
		&& a->product == b->product && a->has_subsystem == b->has_subsystem
		&& (!a->has_subsystem || (a->subvendor == b->subvendor
			&& a->subdevice == b->subdevice))
		&& a->interface == b->interface
		&& strcmp(a->location, b->location) == 0;
}


// #pragma mark - API


/*!	Whether \a settings is a policy the kernel may apply: "version 1", every
	"device" line well-formed with a valid state (a chosen one naming its
	driver), no two lines for the same rule, every "driver" block with a
	valid copy. NULL (no file) is valid: Default everywhere.
*/
static inline int
driver_policy_validate(const driver_settings* settings)
{
	if (settings == NULL)
		return 1;
	const driver_parameter* version = driver_policy_find(
		settings->parameters, settings->parameter_count, "version");
	if (version == NULL || version->value_count != 1
		|| strcmp(version->values[0], "1") != 0)
		return 0;
	for (int i = 0; i < settings->parameter_count; i++) {
		const driver_parameter* entry = &settings->parameters[i];
		if (strcmp(entry->name, "version") == 0)
			continue;
		if (strcmp(entry->name, "device") == 0) {
			driver_policy_device rule;
			if (!driver_policy_parse_device(entry, &rule))
				return 0;
			const char* state = driver_policy_value(entry, "state");
			if (state == NULL)
				return 0;
			if (strcmp(state, "chosen") == 0) {
				const char* driver = driver_policy_value(entry, "driver");
				if (driver == NULL || driver[0] == '\0')
					return 0;
			} else if (strcmp(state, "disabled") != 0)
				return 0;
			for (int j = 0; j < i; j++) {
				const driver_parameter* other = &settings->parameters[j];
				driver_policy_device otherRule;
				if (strcmp(other->name, "device") == 0
					&& driver_policy_parse_device(other, &otherRule)
					&& driver_policy_same_rule(&rule, &otherRule))
					return 0;
			}
		} else if (strcmp(entry->name, "driver") == 0) {
			if (entry->value_count != 1)
				return 0;
			const char* copy = driver_policy_value(entry, "copy");
			if (copy != NULL && strcmp(copy, "system") != 0
				&& strcmp(copy, "non-packaged") != 0
				&& strcmp(copy, "user") != 0)
				return 0;
		} else
			return 0;
	}
	return 1;
}


/*!	The entry that applies to \a device in a validated \a settings (NULL:
	none). Returns the entry's specificity (0: Default, no entry).
*/
static inline int
driver_policy_lookup(const driver_settings* settings,
	const driver_policy_device* device, driver_policy_entry* _entry)
{
	memset(_entry, 0, sizeof(*_entry));
	_entry->state = DRIVER_POLICY_DEFAULT;
	if (settings == NULL)
		return 0;
	for (int i = 0; i < settings->parameter_count; i++) {
		const driver_parameter* entry = &settings->parameters[i];
		if (strcmp(entry->name, "device") != 0)
			continue;
		driver_policy_device rule;
		if (!driver_policy_parse_device(entry, &rule))
			continue;
		int specificity = driver_policy_match(&rule, device);
		if (specificity <= _entry->specificity)
			continue;
		const char* state = driver_policy_value(entry, "state");
		_entry->state = state != NULL && strcmp(state, "chosen") == 0
			? DRIVER_POLICY_CHOSEN : DRIVER_POLICY_DISABLED;
		_entry->driver = _entry->state == DRIVER_POLICY_CHOSEN
			? driver_policy_value(entry, "driver") : NULL;
		_entry->since = driver_policy_value(entry, "since");
		_entry->reason = driver_policy_value(entry, "reason");
		_entry->specificity = specificity;
	}
	return _entry->specificity;
}


/*!	Which copy of \a driver the policy names (system when none). */
static inline driver_policy_copy
driver_policy_copy_of(const driver_settings* settings, const char* driver)
{
	if (settings == NULL || driver == NULL)
		return DRIVER_POLICY_COPY_SYSTEM;
	for (int i = 0; i < settings->parameter_count; i++) {
		const driver_parameter* entry = &settings->parameters[i];
		if (strcmp(entry->name, "driver") != 0 || entry->value_count != 1
			|| strcmp(entry->values[0], driver) != 0)
			continue;
		const char* copy = driver_policy_value(entry, "copy");
		if (copy == NULL)
			break;
		if (strcmp(copy, "non-packaged") == 0)
			return DRIVER_POLICY_COPY_NON_PACKAGED;
		if (strcmp(copy, "user") == 0)
			return DRIVER_POLICY_COPY_USER;
		break;
	}
	return DRIVER_POLICY_COPY_SYSTEM;
}


/*!	The decision (design section 4.1): may \a driver run \a device?
	\a alternative and \a native are the driver's own declaration
	(driver_choice_info); \a chosenInstalled tells whether the chosen driver
	of the entry is installed (the caller's check: stat() or the candidate
	list); \a defaultDriver is the defaults table's driver for this ID, or
	NULL if the table does not list it; \a nativeOnly and \a ignorePolicy
	are the safe-mode options. \a settings must be validated (or NULL).
*/
static inline int
driver_policy_allows(const driver_settings* settings, const char* driver,
	int alternative, int native, const driver_policy_device* device,
	int (*chosenInstalled)(const char* chosen, void* cookie), void* cookie,
	const char* defaultDriver, int nativeOnly, int ignorePolicy,
	driver_policy_reason* _reason)
{
	if (nativeOnly && !native) {
		*_reason = DRIVER_POLICY_REASON_NOT_NATIVE;
		return 0;
	}

	driver_policy_entry entry;
	if (!ignorePolicy)
		driver_policy_lookup(settings, device, &entry);
	else {
		memset(&entry, 0, sizeof(entry));
		entry.state = DRIVER_POLICY_DEFAULT;
	}

	if (entry.state == DRIVER_POLICY_DISABLED) {
		*_reason = DRIVER_POLICY_REASON_DISABLED;
		return 0;
	}

	int chosenMissing = 0;
	if (entry.state == DRIVER_POLICY_CHOSEN) {
		if (chosenInstalled == NULL
			|| chosenInstalled(entry.driver, cookie)) {
			if (strcmp(entry.driver, driver) == 0) {
				*_reason = DRIVER_POLICY_REASON_CHOSEN;
				return 1;
			}
			*_reason = DRIVER_POLICY_REASON_NOT_CHOSEN;
			return 0;
		}
		chosenMissing = 1;
	}

	// Default
	if (alternative) {
		*_reason = DRIVER_POLICY_REASON_ALTERNATIVE;
		return 0;
	}
	if (defaultDriver != NULL && strcmp(defaultDriver, driver) != 0) {
		*_reason = DRIVER_POLICY_REASON_NOT_DEFAULT_TABLE;
		return 0;
	}
	*_reason = chosenMissing ? DRIVER_POLICY_REASON_CHOSEN_MISSING
		: DRIVER_POLICY_REASON_DEFAULT;
	return 1;
}


/*!	The defaults table (/boot/system/data/drivers/defaults, built and
	checked with the image): for an ID several shipped default drivers
	claim, the one that runs it. Same "device" lines as the policy, each
	with "driver <name>":

		device pci 10ec 8139 { driver rtl81xx }

	Returns the driver of the most specific matching line, or NULL.
*/
static inline const char*
driver_policy_default_for(const driver_settings* table,
	const driver_policy_device* device)
{
	if (table == NULL)
		return NULL;
	const char* result = NULL;
	int best = 0;
	for (int i = 0; i < table->parameter_count; i++) {
		const driver_parameter* entry = &table->parameters[i];
		if (strcmp(entry->name, "device") != 0)
			continue;
		driver_policy_device rule;
		if (!driver_policy_parse_device(entry, &rule))
			continue;
		int specificity = driver_policy_match(&rule, device);
		const char* driver = driver_policy_value(entry, "driver");
		if (specificity > best && driver != NULL) {
			best = specificity;
			result = driver;
		}
	}
	return result;
}


static inline const char*
driver_policy_reason_name(driver_policy_reason reason)
{
	switch (reason) {
		case DRIVER_POLICY_REASON_DEFAULT:
			return "default";
		case DRIVER_POLICY_REASON_CHOSEN:
			return "chosen";
		case DRIVER_POLICY_REASON_CHOSEN_MISSING:
			return "default (the chosen driver is not installed)";
		case DRIVER_POLICY_REASON_NOT_CHOSEN:
			return "another driver is chosen";
		case DRIVER_POLICY_REASON_ALTERNATIVE:
			return "alternative, not chosen";
		case DRIVER_POLICY_REASON_DISABLED:
			return "device disabled";
		case DRIVER_POLICY_REASON_NOT_NATIVE:
			return "safe mode: native drivers only";
		case DRIVER_POLICY_REASON_NOT_DEFAULT_TABLE:
			return "the defaults table names another driver";
		case DRIVER_POLICY_REASON_OTHER_MECHANISM:
			return "a driver of the other kind (legacy or new-style) runs it";
	}
	return "?";
}


#ifdef __cplusplus
}
#endif


#endif	// _DRIVER_POLICY_H
