/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	Driver choice (docs/design/driver-choice.md, relay M-12/M-13): the
	kernel's half. One policy decides which driver may run a device:
	~/config/settings/kernel/drivers/driver_policy, which the boot loader
	preloads, so it applies from the first bind. The interpretation is
	shared with the tools (headers/private/shared/driver_policy.h).

	- Loaded once in device_manager_init(), while only preloaded settings
	  are used; the handle is kept, so a decision never opens a file under
	  the device manager's lock. DRIVER_POLICY_RELOAD (the tools, after a
	  change) reads the file again and swaps it in.
	- An interrupted switch (design 4.5): the tools write
	  driver_policy.switching with a deadline and keep the earlier policy as
	  driver_policy.previous. If the marker's deadline has passed at boot,
	  the previous policy applies for this boot (a new driver that panics at
	  attach cannot loop the machine); driver_policy_settle makes it
	  permanent.
	- A file that does not validate is ignored as a whole: Default
	  everywhere.
	- Safe mode: "driver_default_drivers" ignores the policy,
	  "driver_native_only" allows only native drivers.
	- Decision point 1 is pci_reserve_device() (every reserving legacy
	  driver: freebsd_network, so LinuxKPI and the FreeBSD/OpenBSD network
	  drivers, and the audio drivers). Each allowed reservation is logged
	  once ("driver_policy: pci ...: <driver> (<kind> <version>), <reason>")
	  and kept for DRIVER_POLICY_GET_BINDINGS until it is released; each
	  refusal is logged once per driver and device.
*/


#include <driver_choice.h>

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fcntl.h>
#include <unistd.h>

#include <FindDirectory.h>
#include <KernelExport.h>
#include <module.h>
#include <driver_settings.h>

#include <boot_device.h>
#include <find_directory_private.h>
#include <fs/KPath.h>

#include <generic_syscall.h>
#include <lock.h>
#include <safemode.h>
#include <safemode_defs.h>
#include <team.h>
#include <thread.h>
#include <util/AutoLock.h>


//#define TRACE_DRIVER_POLICY
#ifdef TRACE_DRIVER_POLICY
#	define TRACE(x) dprintf x
#else
#	define TRACE(x) ;
#endif


static const int32 kMaxBindings = 128;
static const int32 kMaxRefusals = 64;

struct binding_record {
	bool					used;
	driver_policy_binding	binding;
};

struct refusal_record {
	char					driver[DRIVER_POLICY_NAME_LENGTH];
	char					location[DRIVER_POLICY_MAX_LOCATION];
};

static mutex sLock = MUTEX_INITIALIZER("driver policy");
static void* sPolicyHandle = NULL;
static const driver_settings* sPolicy = NULL;
	// NULL: no file, or the file did not validate (Default everywhere)
static bool sPolicyPresent = false;
static bool sPolicyValid = true;
static bool sUsingPrevious = false;
static bool sNativeOnly = false;
static bool sDefaultDrivers = false;

static void* sDefaultsHandle = NULL;
static const driver_settings* sDefaults = NULL;
static bool sDefaultsLoaded = false;
static const char* kDefaultsPath = "/boot/system/data/drivers/defaults";

static uint32 sFailedStarts = 0;
static binding_record sBindings[kMaxBindings];
static refusal_record sRefusals[kMaxRefusals];
static int32 sRefusalCount = 0;


//! Uses \a handle as the policy, or none if it does not validate.
static void
set_policy_locked(void* handle)
{
	if (sPolicyHandle != NULL)
		unload_driver_settings(sPolicyHandle);
	sPolicyHandle = handle;
	sPolicy = NULL;
	sPolicyPresent = handle != NULL;
	sPolicyValid = true;
	if (handle == NULL)
		return;
	const driver_settings* settings = get_driver_settings(handle);
	if (!driver_policy_validate(settings)) {
		sPolicyValid = false;
		dprintf("driver_policy: %s does not validate: ignored, every device "
			"runs its default driver\n", DRIVER_POLICY_FILE_NAME);
		return;
	}
	sPolicy = settings;
}


/*!	The policy to apply at boot: driver_policy, or driver_policy.previous
	when a switch was interrupted (its marker's deadline has passed).
*/
static void*
load_boot_policy()
{
	// the boot loader's count of starts that did not reach the desktop
	void* bootInfo = load_driver_settings("driver_policy_boot");
	if (bootInfo != NULL) {
		const char* failed = get_driver_parameter(bootInfo, "failed_starts",
			"0", "0");
		sFailedStarts = strtoul(failed, NULL, 10);
		unload_driver_settings(bootInfo);
		dprintf("driver_policy: boot: %" B_PRIu32 " unconfirmed start(s) "
			"before this one\n", sFailedStarts);
	}

	void* marker = load_driver_settings(DRIVER_POLICY_FILE_NAME ".switching");
	if (marker != NULL) {
		const char* deadlineText = get_driver_parameter(marker, "deadline",
			NULL, NULL);
		unsigned long deadline = deadlineText != NULL
			? strtoul(deadlineText, NULL, 10) : 0;
		bool atBoot = get_driver_boolean_parameter(marker, "at_boot", false,
			true);
		unsigned long now = real_time_clock();
		unload_driver_settings(marker);

		// A live switch that did not finish: its deadline has passed. A
		// switch "at next restart": the start after it did not reach the
		// desktop (the new driver may stop every start), so this one runs
		// the previous policy (driver_policy_settle makes that permanent).
		bool undo = atBoot ? sFailedStarts >= 1
			: deadline == 0 || now > deadline;
		if (undo) {
			void* previous = load_driver_settings(
				DRIVER_POLICY_FILE_NAME ".previous");
			if (atBoot) {
				dprintf("driver_policy: the start after a driver switch did "
					"not finish: the previous policy applies%s\n",
					previous == NULL ? " (none: defaults)" : "");
			} else {
				dprintf("driver_policy: a driver switch did not finish "
					"(deadline %lu, now %lu): the previous policy applies%s\n",
					deadline, now, previous == NULL ? " (none: defaults)" : "");
			}
			sUsingPrevious = true;
			return previous;
		}
	}
	return load_driver_settings(DRIVER_POLICY_FILE_NAME);
}


static status_t driver_policy_control(const char* subsystem, uint32 function,
	void* buffer, size_t bufferSize);


//! The policy file as it is on disk now (NULL: none).
static void*
read_policy_file()
{
	KPath path;
	if (__find_directory(B_USER_SETTINGS_DIRECTORY, gBootDevice, false,
			path.LockBuffer(), path.BufferSize()) != B_OK) {
		path.UnlockBuffer();
		return NULL;
	}
	path.UnlockBuffer();
	path.Append("kernel/drivers/" DRIVER_POLICY_FILE_NAME);
	int fd = open(path.Path(), O_RDONLY);
	if (fd < 0)
		return NULL;
	void* handle = load_driver_settings_file(fd);
	close(fd);
	return handle;
}


void
driver_policy_init(void)
{
	register_generic_syscall(DRIVER_POLICY_SYSCALLS, driver_policy_control,
		DRIVER_POLICY_SYSCALLS_VERSION, 0);

	MutexLocker locker(sLock);
	set_policy_locked(load_boot_policy());
	sDefaultDrivers = get_safemode_boolean(B_SAFEMODE_DEFAULT_DRIVERS, false);
	if (!sDefaultDrivers && sPolicyPresent && sFailedStarts >= 2) {
		// design 4.5: two starts in a row did not reach the desktop; the
		// chosen drivers may be why, so this start runs the defaults
		sDefaultDrivers = true;
		dprintf("driver_policy: %" B_PRIu32 " unconfirmed starts: the "
			"default drivers run this start\n", sFailedStarts);
	}
	sNativeOnly = get_safemode_boolean(B_SAFEMODE_NATIVE_DRIVERS_ONLY, false);
	dprintf("driver_policy: %s%s%s%s\n",
		!sPolicyPresent ? "no policy file, defaults"
			: sPolicyValid ? "policy loaded" : "policy ignored",
		sUsingPrevious ? " (previous)" : "",
		sDefaultDrivers ? ", safe mode: default drivers" : "",
		sNativeOnly ? ", safe mode: native drivers only" : "");
}


//! The defaults table, read at the first legacy decision (after the mount).
static const driver_settings*
defaults_locked()
{
	if (!sDefaultsLoaded) {
		sDefaultsLoaded = true;
		sDefaultsHandle = load_driver_settings(kDefaultsPath);
		if (sDefaultsHandle != NULL)
			sDefaults = get_driver_settings(sDefaultsHandle);
	}
	return sDefaults;
}


/*!	Whether the chosen driver is installed. A legacy driver: its binary
	exists. A new-style module (its name has a '/'): the caller's answer in
	\a cookie (a bool*, NULL: true); the device manager first decides with
	the chosen module assumed present, and again with it absent when no
	candidate was allowed (design, "installed" for new-style drivers). No
	module is loaded here: this runs under sLock.
*/
/*!	The driver of the other mechanism that holds the device at
	\a location, if any: new-style modules have a '/' in their names,
	legacy drivers do not. Conflicts within one mechanism are left to it
	(the PCI bus manager's reservations; the device manager's replacement
	of a node's driver at re-probe).
*/
static const char*
other_mechanism_holder_locked(const char* driver, const char* location)
{
	bool module = strchr(driver, '/') != NULL;
	for (int32 i = 0; i < kMaxBindings; i++) {
		const binding_record& record = sBindings[i];
		if (!record.used
			|| strcmp(record.binding.device.location, location) != 0)
			continue;
		if ((strchr(record.binding.driver, '/') != NULL) != module)
			return record.binding.driver;
	}
	return NULL;
}


static int
chosen_installed(const char* chosen, void* cookie)
{
	if (strchr(chosen, '/') != NULL)
		return cookie == NULL || *(bool*)cookie ? 1 : 0;
	return legacy_driver_installed(chosen) ? 1 : 0;
}


static void
format_pci_location(char* buffer, size_t size, uint8 domain, uint8 bus,
	uint8 device, uint8 function)
{
	snprintf(buffer, size, "%04x:%02x:%02x.%x", domain, bus, device,
		function);
}


static bool
refused_before_locked(const char* driver, const char* location)
{
	for (int32 i = 0; i < sRefusalCount; i++) {
		if (strcmp(sRefusals[i].driver, driver) == 0
			&& strcmp(sRefusals[i].location, location) == 0)
			return true;
	}
	if (sRefusalCount < kMaxRefusals) {
		strlcpy(sRefusals[sRefusalCount].driver, driver,
			sizeof(sRefusals[0].driver));
		strlcpy(sRefusals[sRefusalCount].location, location,
			sizeof(sRefusals[0].location));
		sRefusalCount++;
	}
	return false;
}


static void
record_binding_locked(const char* driver, const char* kind,
	const char* version, const driver_policy_device& device,
	driver_policy_reason reason)
{
	binding_record* free = NULL;
	for (int32 i = 0; i < kMaxBindings; i++) {
		binding_record& record = sBindings[i];
		if (!record.used) {
			if (free == NULL)
				free = &record;
			continue;
		}
		if (strcmp(record.binding.driver, driver) == 0
			&& strcmp(record.binding.device.location, device.location) == 0) {
			free = &record;
			break;
		}
	}
	if (free == NULL)
		return;
	free->used = true;
	strlcpy(free->binding.driver, driver, sizeof(free->binding.driver));
	strlcpy(free->binding.kind, kind, sizeof(free->binding.kind));
	strlcpy(free->binding.driver_version, version,
		sizeof(free->binding.driver_version));
	free->binding.device = device;
	free->binding.reason = reason;
}


/*!	How a device appears in the log: "pci 0000:00:1e.0 [1234:11e8]" or
	"usb 1.2 [08e6:4433] interface 0".
*/
static void
format_device(char* buffer, size_t size, const driver_policy_device& device)
{
	if (device.bus == DRIVER_POLICY_BUS_USB) {
		if (device.interface >= 0) {
			snprintf(buffer, size, "usb %s [%04x:%04x] interface %d",
				device.location, device.vendor, device.product,
				device.interface);
		} else {
			snprintf(buffer, size, "usb %s [%04x:%04x]", device.location,
				device.vendor, device.product);
		}
	} else {
		snprintf(buffer, size, "pci %s [%04x:%04x]", device.location,
			device.vendor, device.product);
	}
}


/*!	The decision for \a driver (with its declaration \a info, NULL: none) on
	\a device. Logs and records it.
*/
static status_t
check_device(const char* driver, const driver_choice_info* info,
	const driver_policy_device& device, bool record,
	bool chosenModulePresent)
{
	if (driver == NULL)
		return B_OK;

	const char* kind = info != NULL && info->kind != NULL ? info->kind
		: "native";
	const char* version = info != NULL && info->driver_version != NULL
		? info->driver_version : "system";
	bool alternative = info != NULL && info->alternative;
	bool native = strcmp(kind, "native") == 0;

	char name[96];
	format_device(name, sizeof(name), device);

	MutexLocker locker(sLock);
	driver_policy_reason reason;
	int allowed;
	if (device.bus == DRIVER_POLICY_BUS_PCI
		&& other_mechanism_holder_locked(driver, device.location) != NULL) {
		// design 4.1, one driver per device across both mechanisms: a
		// reservation fails while a new-style driver holds the device, and
		// a new-style driver is not registered while a reservation does
		reason = DRIVER_POLICY_REASON_OTHER_MECHANISM;
		allowed = 0;
	} else {
		const char* defaultDriver = driver_policy_default_for(
			defaults_locked(), &device);
		allowed = driver_policy_allows(sPolicy, driver, alternative, native,
			&device, chosen_installed, &chosenModulePresent, defaultDriver,
			sNativeOnly, sDefaultDrivers, &reason);
	}

	if (!allowed) {
		if (!refused_before_locked(driver, device.location)) {
			dprintf("driver_policy: %s: %s not allowed: %s\n", name, driver,
				driver_policy_reason_name(reason));
		}
		return B_NOT_ALLOWED;
	}
	if (!record)
		return B_OK;

	record_binding_locked(driver, kind, version, device, reason);
	dprintf("driver_policy: %s: %s (%s %s), %s%s\n", name, driver, kind,
		version, driver_policy_reason_name(reason),
		sDefaultDrivers ? " (safe mode: default drivers)" : "");
	return B_OK;
}


/*!	check_device() for the PCI device at the given location. */
static status_t
check_pci(const char* driver, const driver_choice_info* info, uint8 domain,
	uint8 bus, uint8 deviceNumber, uint8 function, uint16 vendorID,
	uint16 deviceID, uint16 subsystemVendorID, uint16 subsystemID,
	bool hasSubsystem, bool record, bool chosenModulePresent)
{
	if (driver == NULL)
		return B_OK;

	driver_policy_device device;
	memset(&device, 0, sizeof(device));
	device.bus = DRIVER_POLICY_BUS_PCI;
	device.vendor = vendorID;
	device.product = deviceID;
	device.subvendor = subsystemVendorID;
	device.subdevice = subsystemID;
	device.has_subsystem = hasSubsystem ? 1 : 0;
	device.interface = -1;
	format_pci_location(device.location, sizeof(device.location), domain,
		bus, deviceNumber, function);
	return check_device(driver, info, device, record, chosenModulePresent);
}


status_t
driver_policy_check_pci(const char* driver, uint8 domain, uint8 bus,
	uint8 deviceNumber, uint8 function, uint16 vendorID, uint16 deviceID,
	uint16 subsystemVendorID, uint16 subsystemID)
{
	if (driver == NULL)
		return B_OK;
	return check_pci(driver, legacy_driver_choice_info(driver), domain, bus,
		deviceNumber, function, vendorID, deviceID, subsystemVendorID,
		subsystemID, true, true, true);
}


status_t
driver_policy_check_module(const char* module, uint8 domain, uint8 bus,
	uint8 deviceNumber, uint8 function, uint16 vendorID, uint16 deviceID,
	uint16 subsystemVendorID, uint16 subsystemID, bool hasSubsystem,
	bool record, bool chosenModulePresent)
{
	if (module == NULL)
		return B_OK;
	driver_choice_info* info = NULL;
	if (module_get_image_symbol(module, DRIVER_CHOICE_SYMBOL, (void**)&info)
			!= B_OK
		|| info->version < DRIVER_CHOICE_INFO_VERSION)
		info = NULL;
	return check_pci(module, info, domain, bus, deviceNumber, function,
		vendorID, deviceID, subsystemVendorID, subsystemID, hasSubsystem,
		record, chosenModulePresent);
}


int32
driver_policy_copy_for(const char* driver)
{
	MutexLocker locker(sLock);
	if (sPolicy == NULL || sDefaultDrivers)
		return DRIVER_POLICY_COPY_SYSTEM;
	return driver_policy_copy_of(sPolicy, driver);
}


bool
driver_policy_pci_chosen_is_module(uint8 domain, uint8 bus,
	uint8 deviceNumber, uint8 function, uint16 vendorID, uint16 deviceID,
	uint16 subsystemVendorID, uint16 subsystemID, bool hasSubsystem)
{
	driver_policy_device device;
	memset(&device, 0, sizeof(device));
	device.bus = DRIVER_POLICY_BUS_PCI;
	device.vendor = vendorID;
	device.product = deviceID;
	device.subvendor = subsystemVendorID;
	device.subdevice = subsystemID;
	device.has_subsystem = hasSubsystem ? 1 : 0;
	device.interface = -1;
	format_pci_location(device.location, sizeof(device.location), domain,
		bus, deviceNumber, function);

	MutexLocker locker(sLock);
	if (sPolicy == NULL || sDefaultDrivers)
		return false;
	driver_policy_entry entry;
	driver_policy_lookup(sPolicy, &device, &entry);
	return entry.state == DRIVER_POLICY_CHOSEN && entry.driver != NULL
		&& strchr(entry.driver, '/') != NULL;
}


void
driver_policy_released_pci(const char* driver, uint8 domain, uint8 bus,
	uint8 deviceNumber, uint8 function)
{
	if (driver == NULL)
		return;
	char location[DRIVER_POLICY_MAX_LOCATION];
	format_pci_location(location, sizeof(location), domain, bus,
		deviceNumber, function);

	MutexLocker locker(sLock);
	for (int32 i = 0; i < kMaxBindings; i++) {
		binding_record& record = sBindings[i];
		if (record.used && strcmp(record.binding.driver, driver) == 0
			&& strcmp(record.binding.device.location, location) == 0) {
			record.used = false;
			dprintf("driver_policy: pci %s: %s released\n", location, driver);
			return;
		}
	}
}


// #pragma mark - USB (decision points 3 and 4)


static driver_policy_usb_describer sUSBDescriber = NULL;
static rw_lock sUSBDescriberLock = RW_LOCK_INITIALIZER("driver policy usb");


status_t
driver_policy_check_usb(const char* driver,
	const driver_policy_device* device, bool record)
{
	if (driver == NULL || device == NULL
		|| device->bus != DRIVER_POLICY_BUS_USB)
		return B_OK;
	return check_device(driver, legacy_driver_choice_info(driver), *device,
		record, true);
}


void
driver_policy_released_usb(const char* driver, const char* location)
{
	if (driver == NULL || location == NULL)
		return;

	MutexLocker locker(sLock);
	for (int32 i = 0; i < kMaxBindings; i++) {
		binding_record& record = sBindings[i];
		if (record.used
			&& record.binding.device.bus == DRIVER_POLICY_BUS_USB
			&& strcmp(record.binding.driver, driver) == 0
			&& strcmp(record.binding.device.location, location) == 0) {
			record.used = false;
			dprintf("driver_policy: usb %s: %s released\n", location,
				driver);
			return;
		}
	}
}


void
driver_policy_set_usb_describer(driver_policy_usb_describer describer)
{
	WriteLocker locker(sUSBDescriberLock);
	sUSBDescriber = describer;
}


status_t
driver_policy_check_usb_id(const char* driver, uint32 usbID, int interface)
{
	if (driver == NULL)
		return B_OK;

	driver_policy_device device;
	memset(&device, 0, sizeof(device));
	{
		// the reader lock keeps the bus manager (and so the describer)
		// loaded while it runs
		ReadLocker locker(sUSBDescriberLock);
		if (sUSBDescriber == NULL
			|| sUSBDescriber(usbID, interface, &device) != B_OK)
			return B_OK;
	}
	device.bus = DRIVER_POLICY_BUS_USB;
	return check_device(driver, legacy_driver_choice_info(driver), device,
		true, true);
}


// #pragma mark - generic syscall


static status_t
driver_policy_control(const char* /*subsystem*/, uint32 function,
	void* buffer, size_t bufferSize)
{
	// Renguin and other foreign personalities have no business here. Native
	// teams all run as root, so this is not a permission boundary (design
	// 4.4): the tools guard switching.
	if (thread_get_current_thread()->team->personality != NULL)
		return B_NOT_ALLOWED;

	switch (function) {
		case DRIVER_POLICY_GET_BINDINGS:
		{
			driver_policy_binding_list list;
			if (bufferSize != sizeof(list) || !IS_USER_ADDRESS(buffer)
				|| user_memcpy(&list, buffer, sizeof(list)) != B_OK)
				return B_BAD_ADDRESS;
			if (list.count > 0 && !IS_USER_ADDRESS(list.bindings))
				return B_BAD_ADDRESS;

			MutexLocker locker(sLock);
			uint32 total = 0;
			for (int32 i = 0; i < kMaxBindings; i++) {
				if (!sBindings[i].used)
					continue;
				if (total < list.count) {
					driver_policy_binding binding = sBindings[i].binding;
					locker.Unlock();
					if (user_memcpy(list.bindings + total, &binding,
							sizeof(binding)) != B_OK)
						return B_BAD_ADDRESS;
					locker.Lock();
				}
				total++;
			}
			locker.Unlock();
			list.count = total;
			if (user_memcpy(buffer, &list, sizeof(list)) != B_OK)
				return B_BAD_ADDRESS;
			return B_OK;
		}

		case DRIVER_POLICY_RELOAD:
		{
			// read outside the lock (file I/O), swap under it; the file
			// itself, since load_driver_settings() would return the copy
			// this component still holds
			void* handle = read_policy_file();
			MutexLocker locker(sLock);
			set_policy_locked(handle);
			sUsingPrevious = false;
			sRefusalCount = 0;
			dprintf("driver_policy: reloaded: %s\n", !sPolicyPresent
				? "no policy file" : sPolicyValid ? "ok" : "ignored (invalid)");
			return sPolicyValid ? B_OK : B_BAD_DATA;
		}

		case DRIVER_POLICY_GET_STATE:
		{
			driver_policy_state_info state;
			{
				MutexLocker locker(sLock);
				state.policy_valid = sPolicyValid;
				state.policy_present = sPolicyPresent;
				state.using_previous = sUsingPrevious;
				state.native_only = sNativeOnly;
				state.default_drivers = sDefaultDrivers;
				state.failed_starts = sFailedStarts;
			}
			// add-only: callers built before failed_starts pass the older,
			// smaller struct and get its part
			if (bufferSize > sizeof(state))
				bufferSize = sizeof(state);
			if (bufferSize < offsetof(driver_policy_state_info, failed_starts)
				|| !IS_USER_ADDRESS(buffer)
				|| user_memcpy(buffer, &state, bufferSize) != B_OK)
				return B_BAD_ADDRESS;
			return B_OK;
		}
		case DRIVER_POLICY_UNBIND:
		case DRIVER_POLICY_REPROBE:
		{
			driver_policy_driver_request request;
			if (bufferSize != sizeof(request) || !IS_USER_ADDRESS(buffer)
				|| user_memcpy(&request, buffer, sizeof(request)) != B_OK)
				return B_BAD_ADDRESS;
			request.driver[sizeof(request.driver) - 1] = '\0';
			request.location[sizeof(request.location) - 1] = '\0';
			if (request.driver[0] == '\0')
				return B_BAD_VALUE;
			if (strchr(request.driver, '/') != NULL) {
				if (request.location[0] == '\0')
					return B_BAD_VALUE;
				return function == DRIVER_POLICY_UNBIND
					? device_manager_policy_unbind(request.driver,
						request.location)
					: device_manager_policy_reprobe(request.location);
			}
			return function == DRIVER_POLICY_UNBIND
				? legacy_driver_unbind(request.driver)
				: legacy_driver_reprobe(request.driver);
		}
	}
	return B_BAD_HANDLER;
}
