/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


#include <DriverChoice.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <FindDirectory.h>
#include <OS.h>
#include <driver_settings.h>

#include <crash_report_format.h>
#include <driver_policy.h>


extern "C" status_t _kern_generic_syscall(const char* subsystem,
	uint32 function, void* buffer, size_t bufferSize);


namespace DriverChoice {


// #pragma mark - helpers


static std::string
settings_directory()
{
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, true, path,
			sizeof(path)) != B_OK) {
		strlcpy(path, "/boot/home/config/settings", sizeof(path));
	}
	return std::string(path) + "/kernel/drivers";
}


static bool
read_file(const std::string& path, std::string& text)
{
	text.clear();
	int fd = open(path.c_str(), O_RDONLY);
	if (fd < 0)
		return false;
	char buffer[4096];
	ssize_t length;
	while ((length = read(fd, buffer, sizeof(buffer))) > 0)
		text.append(buffer, length);
	close(fd);
	return length == 0;
}


//! Writes \a text to \a path through a temporary file and rename().
static status_t
write_file(const std::string& path, const std::string& text)
{
	std::string temporary = path + ".tmp";
	int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return errno;
	ssize_t written = write(fd, text.data(), text.size());
	status_t status = written == (ssize_t)text.size() ? B_OK : B_IO_ERROR;
	if (status == B_OK && fsync(fd) != 0)
		status = errno;
	close(fd);
	if (status == B_OK && rename(temporary.c_str(), path.c_str()) != 0)
		status = errno;
	if (status != B_OK)
		unlink(temporary.c_str());
	return status;
}


static std::string
quoted(const std::string& value)
{
	std::string text = "\"";
	for (char c : value) {
		if (c == '"' || c == '\\')
			text += '\\';
		text += c;
	}
	return text + "\"";
}


static std::string
now_text()
{
	time_t now = time(NULL);
	struct tm utc;
	gmtime_r(&now, &utc);
	char text[32];
	strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &utc);
	return text;
}


static status_t
generic(uint32 op, void* buffer, size_t size)
{
	return _kern_generic_syscall(DRIVER_POLICY_SYSCALLS, op, buffer, size);
}


// #pragma mark - Policy


Policy::Policy()
{
}


status_t
Policy::Load()
{
	fDevices.clear();
	fDrivers.clear();

	std::string text;
	if (!read_file(PolicyPath(), text))
		return errno == ENOENT ? B_OK : errno;

	void* handle = parse_driver_settings_string(text.c_str());
	if (handle == NULL)
		return B_BAD_DATA;
	const driver_settings* settings = get_driver_settings(handle);
	status_t status = settings != NULL && driver_policy_validate(settings)
		? B_OK : B_BAD_DATA;

	for (int i = 0; status == B_OK && i < settings->parameter_count; i++) {
		const driver_parameter& line = settings->parameters[i];
		if (strcmp(line.name, "device") == 0) {
			DeviceEntry entry;
			for (int v = 0; v < line.value_count; v++)
				entry.key.push_back(line.values[v]);
			driver_policy_parse_device(&line, &entry.device);
			const char* value;
			if ((value = driver_policy_value(&line, "state")) != NULL)
				entry.state = value;
			if ((value = driver_policy_value(&line, "driver")) != NULL)
				entry.driver = value;
			if ((value = driver_policy_value(&line, "since")) != NULL)
				entry.since = value;
			if ((value = driver_policy_value(&line, "reason")) != NULL)
				entry.reason = value;
			fDevices.push_back(entry);
		} else if (strcmp(line.name, "driver") == 0) {
			DriverEntry entry;
			entry.name = line.values[0];
			const char* copy = driver_policy_value(&line, "copy");
			entry.copy = copy != NULL ? copy : "system";
			fDrivers.push_back(entry);
		}
	}
	unload_driver_settings(handle);
	return status;
}


std::string
Policy::Text() const
{
	std::string text = "# Driver choice policy (docs/design/driver-choice.md)."
		"\n# Written by libdriverchoice: use the drivers command or the "
		"Control Panel.\nversion 1\n";
	for (const DriverEntry& entry : fDrivers) {
		if (entry.copy == "system")
			continue;
		text += "driver " + entry.name + " {\n\tcopy " + entry.copy
			+ "\n}\n";
	}
	for (const DeviceEntry& entry : fDevices) {
		text += "device";
		for (const std::string& token : entry.key)
			text += " " + token;
		text += " {\n\tstate " + entry.state + "\n";
		if (!entry.driver.empty())
			text += "\tdriver " + entry.driver + "\n";
		if (!entry.since.empty())
			text += "\tsince " + quoted(entry.since) + "\n";
		if (!entry.reason.empty())
			text += "\treason " + quoted(entry.reason) + "\n";
		text += "}\n";
	}
	return text;
}


status_t
Policy::Save() const
{
	std::string text = Text();
	void* handle = parse_driver_settings_string(text.c_str());
	if (handle == NULL)
		return B_BAD_DATA;
	const driver_settings* settings = get_driver_settings(handle);
	bool valid = settings != NULL && driver_policy_validate(settings);
	unload_driver_settings(handle);
	if (!valid)
		return B_BAD_DATA;

	mkdir(settings_directory().c_str(), 0755);
	return write_file(PolicyPath(), text);
}


DeviceEntry*
Policy::FindDevice(const char* location)
{
	for (DeviceEntry& entry : fDevices) {
		if (strcmp(entry.device.location, location) == 0)
			return &entry;
	}
	return NULL;
}


const DriverEntry*
Policy::FindDriver(const char* name) const
{
	for (const DriverEntry& entry : fDrivers) {
		if (entry.name == name)
			return &entry;
	}
	return NULL;
}


void
Policy::SetDevice(const std::vector<std::string>& key, const char* state,
	const char* driver, const char* reason)
{
	DeviceEntry entry;
	entry.key = key;
	entry.state = state;
	entry.driver = driver != NULL ? driver : "";
	entry.since = now_text();
	entry.reason = reason != NULL ? reason : "";

	// the key's device, to find an entry for the same rule
	driver_parameter line;
	memset(&line, 0, sizeof(line));
	std::vector<char*> values;
	for (const std::string& token : key)
		values.push_back(const_cast<char*>(token.c_str()));
	line.name = const_cast<char*>("device");
	line.value_count = values.size();
	line.values = values.data();
	driver_policy_parse_device(&line, &entry.device);

	for (DeviceEntry& existing : fDevices) {
		if (driver_policy_same_rule(&existing.device, &entry.device)) {
			existing = entry;
			return;
		}
	}
	fDevices.push_back(entry);
}


bool
Policy::RemoveDevice(const char* location)
{
	for (size_t i = 0; i < fDevices.size(); i++) {
		if (strcmp(fDevices[i].device.location, location) == 0) {
			fDevices.erase(fDevices.begin() + i);
			return true;
		}
	}
	return false;
}


void
Policy::SetCopy(const char* driver, const char* copy)
{
	for (size_t i = 0; i < fDrivers.size(); i++) {
		if (fDrivers[i].name == driver) {
			if (strcmp(copy, "system") == 0)
				fDrivers.erase(fDrivers.begin() + i);
			else
				fDrivers[i].copy = copy;
			return;
		}
	}
	if (strcmp(copy, "system") != 0) {
		DriverEntry entry;
		entry.name = driver;
		entry.copy = copy;
		fDrivers.push_back(entry);
	}
}


// #pragma mark - paths


std::string
PolicyPath()
{
	return settings_directory() + "/" DRIVER_POLICY_FILE_NAME;
}


std::string
PreviousPath()
{
	return PolicyPath() + ".previous";
}


std::string
MarkerPath()
{
	return PolicyPath() + ".switching";
}


const char*
HistoryPath()
{
	return "/boot/system/var/log/drivers.log";
}


// #pragma mark - kernel


status_t
GetBindings(std::vector<driver_policy_binding>& bindings)
{
	uint32 room = 64;
	while (true) {
		bindings.resize(room);
		driver_policy_binding_list list;
		list.count = room;
		list.bindings = bindings.data();
		status_t status = generic(DRIVER_POLICY_GET_BINDINGS, &list,
			sizeof(list));
		if (status != B_OK) {
			bindings.clear();
			return status;
		}
		if (list.count <= room) {
			bindings.resize(list.count);
			return B_OK;
		}
		room = list.count;
	}
}


status_t
GetState(driver_policy_state_info& state)
{
	return generic(DRIVER_POLICY_GET_STATE, &state, sizeof(state));
}


status_t
Reload()
{
	return generic(DRIVER_POLICY_RELOAD, NULL, 0);
}


static status_t
driver_request(uint32 op, const char* driver, const char* location)
{
	driver_policy_driver_request request;
	memset(&request, 0, sizeof(request));
	strlcpy(request.driver, driver, sizeof(request.driver));
	if (location != NULL)
		strlcpy(request.location, location, sizeof(request.location));
	return generic(op, &request, sizeof(request));
}


status_t
Unbind(const char* driver, const char* location)
{
	return driver_request(DRIVER_POLICY_UNBIND, driver, location);
}


status_t
Reprobe(const char* driver, const char* location)
{
	return driver_request(DRIVER_POLICY_REPROBE, driver, location);
}


bool
IsModule(const char* driver)
{
	return strchr(driver, '/') != NULL;
}


void
AddHistory(const char* device, const char* oldDriver, const char* newDriver,
	const char* what, const char* result)
{
	static const off_t kRotateSize = 1024 * 1024;
	const char* path = HistoryPath();
	struct stat st;
	if (stat(path, &st) == 0 && st.st_size >= kRotateSize) {
		std::string older = std::string(path) + ".1";
		rename(path, older.c_str());
	}
	mkdir("/boot/system/var/log", 0755);
	FILE* file = fopen(path, "a");
	if (file == NULL)
		return;
	fprintf(file, "%s %s %s: %s -> %s: %s\n", now_text().c_str(), what,
		device, oldDriver != NULL && oldDriver[0] ? oldDriver : "(none)",
		newDriver != NULL && newDriver[0] ? newDriver : "(none)", result);
	fclose(file);
}


// #pragma mark - switching


static bool
find_binding(const char* location, const char* driver,
	driver_policy_binding* _binding)
{
	std::vector<driver_policy_binding> bindings;
	if (GetBindings(bindings) != B_OK)
		return false;
	for (const driver_policy_binding& binding : bindings) {
		if (strcmp(binding.device.location, location) != 0)
			continue;
		if (driver != NULL && strcmp(binding.driver, driver) != 0)
			continue;
		if (_binding != NULL)
			*_binding = binding;
		return true;
	}
	return false;
}


static void
key_of(const driver_policy_binding& binding, const char* location,
	std::vector<std::string>& key)
{
	char vendor[8], product[8];
	snprintf(vendor, sizeof(vendor), "%04x", binding.device.vendor);
	snprintf(product, sizeof(product), "%04x", binding.device.product);
	key = { binding.device.bus == DRIVER_POLICY_BUS_USB ? "usb" : "pci",
		vendor, product, "at", location };
}


/*!	The policy key of the device at \a location: from \a known (a binding
	taken before an earlier switch stopped its driver), its binding now, or
	its entry.
*/
static bool
device_key(const char* location, Policy& policy,
	std::vector<std::string>& key, driver_policy_binding* current,
	const driver_policy_binding* known = NULL)
{
	key.clear();
	if (known != NULL) {
		*current = *known;
		key_of(*known, location, key);
		return true;
	}
	if (find_binding(location, NULL, current)) {
		char vendor[8], product[8];
		snprintf(vendor, sizeof(vendor), "%04x", current->device.vendor);
		snprintf(product, sizeof(product), "%04x", current->device.product);
		key = { current->device.bus == DRIVER_POLICY_BUS_USB ? "usb" : "pci",
			vendor, product, "at", location };
		return true;
	}
	current->driver[0] = '\0';
	if (DeviceEntry* entry = policy.FindDevice(location)) {
		key = entry->key;
		return true;
	}
	return false;
}


//! Waits up to \a timeout seconds for \a driver to hold \a location.
static bool
verify(const char* location, const char* driver, int32 timeout)
{
	bigtime_t end = system_time() + timeout * 1000000LL;
	do {
		if (find_binding(location, driver, NULL)) {
			// still there a moment later (a driver that publishes nothing
			// is unloaded at once)
			snooze(500000);
			if (find_binding(location, driver, NULL))
				return true;
		}
		snooze(200000);
	} while (system_time() < end);
	return false;
}


/*!	The marker of an unfinished switch (design 4.5). A live switch: the
	kernel applies driver_policy.previous at boot once the deadline has
	passed. A switch at the next restart ("at_boot"): it does so when the
	start after the switch did not reach the desktop; driver_policy_settle
	(drivers settle) verifies the switch and removes the marker.
*/
static status_t
write_marker(const char* location, const char* oldDriver,
	const char* newDriver, int32 timeout, bool atBoot)
{
	char text[640];
	snprintf(text, sizeof(text),
		"# An unfinished driver switch (docs/design/driver-choice.md 4.5).\n"
		"device %s\nold %s\nnew %s\ndeadline %lu\nat_boot %s\n",
		quoted(location).c_str(), quoted(oldDriver).c_str(),
		quoted(newDriver).c_str(),
		atBoot ? 0UL : (unsigned long)(real_time_clock() + timeout + 60),
		atBoot ? "true" : "false");
	return write_file(MarkerPath(), text);
}


/*!	The common part of UseDriver() and DisableDevice(): writes \a policy
	(keeping the old file as .previous), stops the old driver and, if
	\a driver is given, starts it and verifies it.
*/
static status_t
switch_device(const char* location, const char* what, Policy& policy,
	const char* oldDriver, const char* driver, bool atBoot, int32 timeout,
	SwitchResult& result)
{
	result.live = false;
	result.reverted = false;

	std::string previous;
	if (!read_file(PolicyPath(), previous))
		previous = "version 1\n";
	status_t status = write_file(PreviousPath(), previous);
	if (status != B_OK) {
		result.message = "cannot keep the previous policy";
		return status;
	}

	bool live = !atBoot;
	write_marker(location, oldDriver, driver != NULL ? driver : "", timeout,
		atBoot);
	status = policy.Save();
	if (status != B_OK) {
		unlink(MarkerPath().c_str());
		result.message = "the new policy does not validate";
		return status;
	}
	status = Reload();
	if (status != B_OK) {
		write_file(PolicyPath(), previous);
		Reload();
		unlink(MarkerPath().c_str());
		result.message = "the kernel refused the new policy";
		return status;
	}

	if (!live) {
		// the marker stays: drivers settle verifies at the next start
		result.message = "takes effect at the next restart";
		AddHistory(location, oldDriver, driver, what, "at next restart");
		return B_OK;
	}

	// stop the old driver
	if (oldDriver[0] != '\0') {
		status = Unbind(oldDriver, location);
		if (status == B_BUSY) {
			write_file(PolicyPath(), previous);
			Reload();
			unlink(MarkerPath().c_str());
			result.message = std::string(oldDriver) + " is in use: switch at "
				"the next restart instead (--at-boot)";
			return B_BUSY;
		}
	}
	result.live = true;

	if (driver == NULL) {
		unlink(MarkerPath().c_str());
		result.message = "done";
		AddHistory(location, oldDriver, NULL, what, "ok");
		return B_OK;
	}

	Reprobe(driver, location);
	if (verify(location, driver, timeout)) {
		unlink(MarkerPath().c_str());
		result.message = "done";
		AddHistory(location, oldDriver, driver, what, "ok");
		return B_OK;
	}

	// revert: the previous policy and driver
	result.reverted = true;
	write_file(PolicyPath(), previous);
	Reload();
	Unbind(driver, location);
	bool oldBack = true;
	if (oldDriver[0] != '\0') {
		Reprobe(oldDriver, location);
		oldBack = verify(location, oldDriver, timeout);
	}
	unlink(MarkerPath().c_str());
	result.message = std::string(driver) + " did not take the device within "
		+ std::to_string(timeout) + " s; reverted"
		+ (oldBack ? "" : ", and the previous driver did not come back either:"
			" restart to recover");
	AddHistory(location, oldDriver, driver, what,
		oldBack ? "reverted: the new driver did not take the device"
			: "reverted, previous driver not back: restart to recover");
	return B_ERROR;
}


static status_t
use_driver(const char* location, const char* driver, bool atBoot,
	int32 timeout, const char* reason, SwitchResult& result,
	const driver_policy_binding* known = NULL)
{
	Policy policy;
	status_t status = policy.Load();
	if (status != B_OK) {
		result.message = "the policy file does not validate";
		return status;
	}
	std::vector<std::string> key;
	driver_policy_binding current;
	if (!device_key(location, policy, key, &current, known)) {
		result.message = "no device known at this location";
		return B_ENTRY_NOT_FOUND;
	}
	if (strcmp(current.driver, driver) == 0) {
		result.live = true;
		result.reverted = false;
		result.message = std::string(driver) + " already runs the device";
		policy.SetDevice(key, "chosen", driver, reason);
		policy.Save();
		Reload();
		return B_OK;
	}
	policy.SetDevice(key, "chosen", driver, reason);
	return switch_device(location, "use", policy, current.driver, driver,
		atBoot, timeout, result);
}


status_t
UseDriver(const char* location, const char* driver, bool atBoot,
	int32 timeout, SwitchResult& result)
{
	return use_driver(location, driver, atBoot, timeout, "drivers use",
		result);
}


static status_t
disable_device(const char* location, const char* reason,
	SwitchResult& result, const driver_policy_binding* known = NULL)
{
	Policy policy;
	status_t status = policy.Load();
	if (status != B_OK) {
		result.message = "the policy file does not validate";
		return status;
	}
	std::vector<std::string> key;
	driver_policy_binding current;
	if (!device_key(location, policy, key, &current, known)) {
		result.message = "no device known at this location";
		return B_ENTRY_NOT_FOUND;
	}
	policy.SetDevice(key, "disabled", NULL, reason);
	status = switch_device(location, "disable", policy, current.driver, NULL,
		false, 5, result);
	if (status == B_BUSY) {
		// in use: at the next restart
		policy.Load();
		policy.SetDevice(key, "disabled", NULL, reason);
		status = switch_device(location, "disable", policy, current.driver,
			NULL, true, 5, result);
	}
	return status;
}


status_t
DisableDevice(const char* location, SwitchResult& result)
{
	return disable_device(location, "drivers disable", result);
}


/*!	The reason DisableDriver() writes into its entries; EnableDriver()
	removes exactly these.
*/
static std::string
do_not_use_reason(const char* driver)
{
	return std::string("do not use ") + driver;
}


/*!	The reason of a DisableDriver() entry: "do not use <driver>", plus
	"; was <state> <driver>" when it replaced an entry, which EnableDriver()
	puts back (undo, not Default).
*/
static std::string
do_not_use_reason(const char* driver, const DeviceEntry* replaced)
{
	std::string reason = do_not_use_reason(driver);
	if (replaced != NULL) {
		reason += "; was " + replaced->state;
		if (!replaced->driver.empty())
			reason += " " + replaced->driver;
	}
	return reason;
}


//! An entry DisableDriver() wrote for \a driver; \a _was gets what it replaced.
static bool
is_do_not_use(const DeviceEntry& entry, const char* driver,
	std::string* _was = NULL)
{
	std::string reason = do_not_use_reason(driver);
	if (entry.reason == reason) {
		if (_was != NULL)
			_was->clear();
		return true;
	}
	reason += "; was ";
	if (entry.reason.compare(0, reason.size(), reason) != 0)
		return false;
	if (_was != NULL)
		*_was = entry.reason.substr(reason.size());
	return true;
}


std::vector<driver_policy_binding>
DevicesOf(const char* driver)
{
	std::vector<driver_policy_binding> bindings, result;
	GetBindings(bindings);
	for (const driver_policy_binding& binding : bindings) {
		if (strcmp(binding.driver, driver) == 0
			&& binding.device.location[0] != '\0')
			result.push_back(binding);
	}
	return result;
}


status_t
DisableDriver(const char* driver, const char* alternative,
	std::vector<DeviceResult>& results)
{
	results.clear();
	if (driver == NULL || driver[0] == '\0')
		return B_BAD_VALUE;
	Policy current;
	current.Load();
	status_t worst = B_OK;
	for (const driver_policy_binding& binding : DevicesOf(driver)) {
		const DeviceEntry* replaced
			= current.FindDevice(binding.device.location);
		if (replaced != NULL && is_do_not_use(*replaced, driver))
			replaced = NULL;
		std::string reason = do_not_use_reason(driver, replaced);
		DeviceResult entry;
		entry.location = binding.device.location;
		status_t status;
		if (alternative != NULL && alternative[0] != '\0') {
			entry.action = std::string("chosen ") + alternative;
			status = use_driver(binding.device.location, alternative, false,
				10, reason.c_str(), entry.result, &binding);
			if (status == B_BUSY) {
				status = use_driver(binding.device.location, alternative, true,
					10, reason.c_str(), entry.result, &binding);
			}
		} else {
			entry.action = "disabled: the device will have no driver";
			status = disable_device(binding.device.location, reason.c_str(),
				entry.result, &binding);
		}
		entry.status = status;
		if (status != B_OK)
			worst = status;
		results.push_back(entry);
	}
	return worst;
}


bool
IsDriverDisabled(const char* driver)
{
	Policy policy;
	if (policy.Load() != B_OK)
		return false;
	for (const DeviceEntry& entry : policy.Devices()) {
		if (is_do_not_use(entry, driver))
			return true;
	}
	return false;
}


status_t
EnableDriver(const char* driver, std::vector<DeviceResult>& results)
{
	results.clear();
	Policy policy;
	status_t status = policy.Load();
	if (status != B_OK)
		return status;
	std::vector<DeviceEntry> removed;
	std::vector<std::string> was;
	for (const DeviceEntry& entry : policy.Devices()) {
		std::string replaced;
		if (is_do_not_use(entry, driver, &replaced)) {
			removed.push_back(entry);
			was.push_back(replaced);
		}
	}
	if (removed.empty())
		return B_OK;

	std::string previous;
	if (read_file(PolicyPath(), previous))
		write_file(PreviousPath(), previous);
	for (size_t i = 0; i < removed.size(); i++) {
		// undo: the entry disable replaced comes back ("chosen <driver>",
		// "disabled"); without one the device runs its default
		const std::string& replaced = was[i];
		if (replaced.empty()) {
			policy.RemoveDevice(removed[i].device.location);
			continue;
		}
		size_t space = replaced.find(' ');
		std::string state = replaced.substr(0, space);
		std::string oldDriver = space == std::string::npos ? ""
			: replaced.substr(space + 1);
		policy.SetDevice(removed[i].key, state.c_str(),
			oldDriver.empty() ? NULL : oldDriver.c_str(), "restored by enable");
	}
	status = policy.Save();
	if (status == B_OK)
		status = Reload();
	if (status != B_OK)
		return status;

	for (const DeviceEntry& entry : removed) {
		DeviceResult item;
		item.location = entry.device.location;
		item.action = was[&entry - &removed[0]].empty()
			? "entry removed (Default)"
			: "entry restored (" + was[&entry - &removed[0]] + ")";
		item.status = B_OK;
		item.result.reverted = false;
		item.result.live = false;
		if (entry.state == "disabled") {
			// nothing runs the device: give the driver the device now
			Reprobe(driver, entry.device.location);
			item.result.live = verify(entry.device.location, driver, 10);
		}
		item.result.message = item.result.live ? "done"
			: "takes effect at the next restart";
		AddHistory(entry.device.location,
			entry.state == "disabled" ? "" : entry.driver.c_str(),
			driver, "enable", item.result.live ? "ok" : "at next restart");
		results.push_back(item);
	}
	return B_OK;
}


status_t
ResetDevice(const char* location, SwitchResult& result)
{
	Policy policy;
	status_t status = policy.Load();
	if (status != B_OK) {
		result.message = "the policy file does not validate";
		return status;
	}
	result.live = false;
	result.reverted = false;
	if (!policy.RemoveDevice(location)) {
		result.message = "the device has no entry: it already runs its default";
		return B_OK;
	}
	status = policy.Save();
	if (status == B_OK)
		status = Reload();
	result.message = status == B_OK
		? "default restored; it takes effect at the next restart"
		: "cannot write the policy";
	AddHistory(location, NULL, NULL, "reset",
		status == B_OK ? "at next restart" : strerror(status));
	return status;
}


status_t
SetCopy(const char* driver, const char* copy, SwitchResult& result)
{
	Policy policy;
	status_t status = policy.Load();
	if (status != B_OK) {
		result.message = "the policy file does not validate";
		return status;
	}
	policy.SetCopy(driver, copy);
	status = policy.Save();
	if (status == B_OK)
		status = Reload();
	result.live = false;
	result.reverted = false;
	result.message = status == B_OK
		? std::string("the ") + copy + " copy of " + driver
			+ " is used from the next restart"
		: "cannot write the policy";
	AddHistory(driver, NULL, NULL, (std::string("copy ") + copy).c_str(),
		status == B_OK ? "at next restart" : strerror(status));
	return status;
}


// #pragma mark - crash strikes (design 5)


static const char* const kStrikesPath
	= "/boot/system/var/driver_policy/strikes";
static const time_t kStrikeWindow = 7 * 24 * 60 * 60;
static const int kStrikesToDisable = 2;


//! A report field ("time: 123" or "..., debugger_cpu: 0, ...").
static std::string
report_field(const std::string& text, const char* name)
{
	std::string key = std::string(name) + ": ";
	size_t at = 0;
	while ((at = text.find(key, at)) != std::string::npos) {
		if (at == 0 || text[at - 1] == '\n' || text[at - 1] == ' ') {
			size_t start = at + key.length();
			size_t end = text.find_first_of(",\n", start);
			return text.substr(start, end == std::string::npos
				? std::string::npos : end - start);
		}
		at += key.length();
	}
	return "";
}


//! The file name (image) \a driver runs from: "nvme_disk" for a module.
static bool
driver_matches_image(const char* driver, const std::string& image)
{
	if (image.empty())
		return false;
	if (!IsModule(driver))
		return image == driver;
	// "drivers/disk/nvme_disk/driver_v1": the image is one of the parts
	std::string name = driver;
	size_t start = 0;
	while (start <= name.length()) {
		size_t end = name.find('/', start);
		if (name.substr(start, end == std::string::npos
				? std::string::npos : end - start) == image)
			return true;
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return false;
}


/*!	The driver a kernel crash report blames: the legacy driver whose init or
	uninit hook ran ("driver:" line), else the first frame of the debugger
	CPU's backtrace whose image is a driver running a device now.
*/
static std::string
blamed_image(const std::string& report,
	const std::vector<driver_policy_binding>& bindings)
{
	size_t at = report.find(std::string("\n") + CRASH_REPORT_DRIVER " ");
	if (at != std::string::npos) {
		size_t start = at + 1 + strlen(CRASH_REPORT_DRIVER) + 1;
		size_t end = report.find_first_of(" \n", start);
		std::string path = report.substr(start, end - start);
		size_t slash = path.rfind('/');
		return slash == std::string::npos ? path : path.substr(slash + 1);
	}

	std::string cpu = report_field(report, "debugger_cpu");
	std::string header = std::string(CRASH_REPORT_CPU " ") + cpu + ":";
	size_t section = cpu.empty() ? report.find(CRASH_REPORT_CPU)
		: report.find(header);
	if (section == std::string::npos)
		return "";
	size_t sectionEnd = report.find("\n---", section + 1);
	std::string trace = report.substr(section, sectionEnd == std::string::npos
		? std::string::npos : sectionEnd - section);
	size_t open = 0;
	while ((open = trace.find('<', open)) != std::string::npos) {
		size_t close = trace.find('>', open);
		if (close == std::string::npos)
			break;
		std::string image = trace.substr(open + 1, close - open - 1);
		open = close;
		for (const driver_policy_binding& binding : bindings) {
			if (driver_matches_image(binding.driver, image))
				return image;
		}
	}
	return "";
}


status_t
StrikeFromReport(const char* reportPath, std::string& summary)
{
	summary.clear();
	std::string report;
	if (!read_file(reportPath, report))
		return B_ENTRY_NOT_FOUND;

	// the debugger entered on purpose is no crash
	std::string reason = report_field(report, "reason");
	if (reason != CRASH_REPORT_REASON_PANIC
		&& reason != CRASH_REPORT_REASON_DOUBLE_FAULT) {
		summary = "not a crash (" + reason + ")\n";
		return B_OK;
	}
	time_t crashTime = strtoul(report_field(report, "time").c_str(), NULL, 10);
	if (crashTime == 0)
		crashTime = time(NULL);
	std::string reportId = report_field(report, "time") + "/"
		+ report_field(report, "uptime_us");

	std::string strikes;
	read_file(kStrikesPath, strikes);
	if (strikes.find("report " + reportId + "\n") != std::string::npos) {
		summary = "already counted\n";
		return B_OK;
	}

	std::vector<driver_policy_binding> bindings;
	GetBindings(bindings);
	std::string image = blamed_image(report, bindings);

	// keep the last seven days; lines "<time> <location> <driver>" and
	// "report <id>"
	time_t now = time(NULL);
	std::string kept;
	size_t start = 0;
	while (start < strikes.length()) {
		size_t end = strikes.find('\n', start);
		std::string line = strikes.substr(start, end == std::string::npos
			? std::string::npos : end - start);
		start = end == std::string::npos ? strikes.length() : end + 1;
		if (line.compare(0, 7, "report ") == 0) {
			time_t when = strtoul(line.c_str() + 7, NULL, 10);
			if (now - when < kStrikeWindow)
				kept += line + "\n";
			continue;
		}
		time_t when = strtoul(line.c_str(), NULL, 10);
		if (when != 0 && now - when < kStrikeWindow)
			kept += line + "\n";
	}
	kept += "report " + reportId + "\n";

	std::vector<std::pair<std::string, std::string> > disable;
	if (!image.empty()) {
		for (const driver_policy_binding& binding : bindings) {
			if (!driver_matches_image(binding.driver, image)
				|| binding.device.location[0] == '\0')
				continue;
			std::string device = binding.device.location;
			std::string strikeLine = std::to_string((long)crashTime) + " "
				+ device + " " + binding.driver;
			kept += strikeLine + "\n";
			// count this device's strikes for this driver
			int count = 0;
			std::string suffix = " " + device + " " + binding.driver + "\n";
			for (size_t at = 0; (at = kept.find(suffix, at))
					!= std::string::npos; at += suffix.length()) {
				count++;
			}
			AddHistory(device.c_str(), binding.driver, NULL, "strike",
				(std::string("crashed (") + reason + "), strike "
					+ std::to_string(count)).c_str());
			summary += "strike " + std::to_string(count) + " for "
				+ binding.driver + " at " + device + "\n";
			if (count >= kStrikesToDisable)
				disable.push_back(std::make_pair(device, binding.driver));
		}
		if (summary.empty())
			summary = image + " runs no device now: no strike\n";
	} else
		summary = "no driver is named in the report\n";

	mkdir("/boot/system/var/driver_policy", 0755);
	status_t status = write_file(kStrikesPath, kept);

	for (const auto& item : disable) {
		std::string why = item.second + " crashed twice";
		SwitchResult result;
		disable_device(item.first.c_str(), why.c_str(), result);
		summary += item.first + ": disabled, " + why + " (" + result.message
			+ ")\n";
	}
	return status;
}


/*!	driver_policy_settle (design 4.5, 5): run once per start, after the
	devices are up. Finishes a pending switch, makes an undone one
	permanent, and repairs entries whose chosen driver is not there.
*/
status_t
Settle(std::string& summary)
{
	summary.clear();
	driver_policy_state_info state;
	memset(&state, 0, sizeof(state));
	status_t status = GetState(state);
	if (status != B_OK)
		return status;

	std::string previous;
	bool havePrevious = read_file(PreviousPath(), previous);

	// a pending or interrupted switch
	std::string markerText;
	if (read_file(MarkerPath(), markerText)) {
		void* handle = parse_driver_settings_string(markerText.c_str());
		std::string location, oldDriver, newDriver;
		bool atBoot = false;
		if (handle != NULL) {
			const char* value;
			if ((value = get_driver_parameter(handle, "device", NULL, NULL))
					!= NULL)
				location = value;
			if ((value = get_driver_parameter(handle, "old", NULL, NULL))
					!= NULL)
				oldDriver = value;
			if ((value = get_driver_parameter(handle, "new", NULL, NULL))
					!= NULL)
				newDriver = value;
			atBoot = get_driver_boolean_parameter(handle, "at_boot", false,
				true);
			unload_driver_settings(handle);
		}

		bool done = false;
		const char* why = NULL;
		if (state.using_previous) {
			why = atBoot ? "undone at boot: the start after the switch did "
					"not reach the desktop"
				: "undone at boot: the switch did not finish";
		} else if (!atBoot) {
			why = "interrupted (restarted during the switch): previous policy "
				"restored";
		} else if (newDriver.empty()) {
			// a device disabled at the restart: nothing may run it
			done = !find_binding(location.c_str(), NULL, NULL);
			if (!done)
				why = "the device still has a driver: previous policy restored";
		} else {
			done = verify(location.c_str(), newDriver.c_str(), 20);
			if (!done) {
				Reprobe(newDriver.c_str(), location.c_str());
				done = verify(location.c_str(), newDriver.c_str(), 10);
			}
			if (!done) {
				why = "the new driver did not take the device at the restart: "
					"previous policy restored, restart to apply it";
			}
		}

		if (!done && havePrevious) {
			write_file(PolicyPath(), previous);
			Reload();
		}
		unlink(MarkerPath().c_str());
		AddHistory(location.c_str(), oldDriver.c_str(), newDriver.c_str(),
			"settle", done ? "ok (at restart)" : why);
		summary += std::string("switch at ") + location + ": "
			+ (done ? "ok" : why) + "\n";
	}

	// in safe mode the bindings do not show what the policy does
	if (state.default_drivers || state.native_only || !state.policy_valid)
		return B_OK;

	// entries whose chosen driver is not installed (the kernel ran the
	// default, reason "chosen missing"): removed, so the page shows the
	// truth (design 5)
	Policy policy;
	if (policy.Load() != B_OK)
		return B_OK;
	std::vector<driver_policy_binding> bindings;
	GetBindings(bindings);
	bool changed = false;
	for (const driver_policy_binding& binding : bindings) {
		if (binding.reason != DRIVER_POLICY_REASON_CHOSEN_MISSING)
			continue;
		DeviceEntry* entry = policy.FindDevice(binding.device.location);
		if (entry == NULL || entry->state != "chosen")
			continue;
		std::string missing = entry->driver;
		policy.RemoveDevice(binding.device.location);
		changed = true;
		AddHistory(binding.device.location, missing.c_str(), binding.driver,
			"fallback", "the chosen driver is not installed: the default "
				"runs, entry removed");
		summary += std::string("fallback at ") + binding.device.location
			+ ": " + missing + " is not installed\n";
	}
	if (changed && policy.Save() == B_OK)
		Reload();
	return B_OK;
}


}	// namespace DriverChoice
