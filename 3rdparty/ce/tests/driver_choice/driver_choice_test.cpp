/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	Driver choice, piece 1 (docs/design/driver-choice.md): the kernel's
	decision at pci_reserve_device() with a policy the boot loader preloaded.

	The harness attaches two QEMU edu devices (1234:11e8): the first one at
	any slot (the LinuxKPI test device), the second at slot 1e. Harness
	images ship ~/config/settings/kernel/drivers/driver_policy choosing
	edu_native (a native test driver declared as an alternative) for
	0000:00:1e.0 only. lkpi_pcitest (LinuxKPI) is the default. So, in one
	boot:
	- lkpi_pcitest runs the first edu device (default) and is refused the
	  second (another driver is chosen);
	- edu_native runs the second (chosen) and is refused the first
	  (alternative, not chosen);
	- both bindings are listed by the generic syscall with their reasons,
	  each decision has its syslog line;
	- a policy file that does not validate is refused as a whole on reload,
	  and the good one is taken back.

	A run with --boot-menu-timeout 3 --boot-menu-script driver_safe_mode
	marks "Default drivers" in the boot menu's safe mode options: then only
	the safe_mode_* checks run (test_safe_mode_default()).
*/


#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <string>

#include <Directory.h>
#include <FindDirectory.h>
#include <OS.h>

#include <driver_choice.h>


// libroot's generic syscall entry (headers/private/system/syscalls.h, which
// needs the architecture's headers)
extern "C" status_t _kern_generic_syscall(const char* subsystem,
	uint32 function, void* buffer, size_t bufferSize);


#define SUITE "driver_choice"

static int sFailures = 0;
static const char* kChosenLocation = "0000:00:1e.0";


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
	if (!pass)
		sFailures++;
}


//! Lists \a path, which makes devfs load the drivers of that class.
static void
scan(const char* path)
{
	DIR* dir = opendir(path);
	if (dir == NULL)
		return;
	while (readdir(dir) != NULL)
		;
	closedir(dir);
}


static bool
syslog_contains(const char* text)
{
	const char* files[] = { "/boot/system/var/log/syslog.old",
		"/boot/system/var/log/syslog" };
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		FILE* file = fopen(files[i], "r");
		if (file == NULL)
			continue;
		char line[1024];
		bool found = false;
		while (!found && fgets(line, sizeof(line), file) != NULL)
			found = strstr(line, text) != NULL;
		fclose(file);
		if (found)
			return true;
	}
	return false;
}


/*!	For lines a step of this test causes: the syslog daemon writes them a
	moment later.
*/
static bool
syslog_wait(const char* text)
{
	for (int i = 0; i < 50; i++) {
		if (syslog_contains(text))
			return true;
		snooze(100000);
	}
	return false;
}


static int32
get_bindings(driver_policy_binding* bindings, uint32 room)
{
	driver_policy_binding_list list;
	list.count = room;
	list.bindings = bindings;
	status_t status = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_GET_BINDINGS, &list, sizeof(list));
	if (status != B_OK)
		return status;
	return list.count < room ? list.count : room;
}


static const driver_policy_binding*
find_binding(const driver_policy_binding* bindings, int32 count,
	const char* driver, const char* location, bool sameLocation)
{
	for (int32 i = 0; i < count; i++) {
		if (strcmp(bindings[i].driver, driver) != 0)
			continue;
		bool here = strcmp(bindings[i].device.location, location) == 0;
		if (here == sameLocation)
			return &bindings[i];
	}
	return NULL;
}


static bool
get_state(driver_policy_state_info* state)
{
	return _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_GET_STATE, state, sizeof(*state)) == B_OK;
}


static void
test_binding()
{
	// the default driver is loaded by net_server's scan of /dev/net; the
	// alternative by a scan of /dev/misc
	scan("/dev/net");
	scan("/dev/misc");

	char text[64] = "";
	int fd = open("/dev/misc/edu_native/0", O_RDONLY);
	if (fd >= 0) {
		ssize_t length = read(fd, text, sizeof(text) - 1);
		text[length > 0 ? length : 0] = '\0';
		close(fd);
	}
	report("alternative_runs_chosen_device", strcmp(text, "00:1e.0\n") == 0,
		"/dev/misc/edu_native/0 reads \"%.*s\" (want 00:1e.0)",
		(int)strcspn(text, "\n"), text);
	struct stat st;
	report("alternative_only_chosen_device",
		stat("/dev/misc/edu_native/1", &st) != 0,
		"edu_native runs no second device");

	driver_policy_binding bindings[32];
	int32 count = get_bindings(bindings, 32);
	report("bindings_listed", count >= 1, "%" B_PRId32 " bindings", count);
	if (count < 0)
		count = 0;

	const driver_policy_binding* chosen = find_binding(bindings, count,
		"edu_native", kChosenLocation, true);
	report("binding_chosen", chosen != NULL
		&& chosen->reason == DRIVER_POLICY_REASON_CHOSEN
		&& strcmp(chosen->kind, "native") == 0
		&& strcmp(chosen->driver_version, "1.0-test") == 0
		&& chosen->device.vendor == 0x1234 && chosen->device.product == 0x11e8,
		"edu_native at %s: %s, kind %s %s", kChosenLocation,
		chosen != NULL ? driver_policy_reason_name(
			(driver_policy_reason)chosen->reason) : "(none)",
		chosen != NULL ? chosen->kind : "-",
		chosen != NULL ? chosen->driver_version : "-");

	// lkpi_pcitest is loaded by net_server's scan and unloaded while
	// nothing uses it, which releases its device: its binding is checked in
	// the syslog (and live, if it is loaded now)
	const driver_policy_binding* fallback = find_binding(bindings, count,
		"lkpi_pcitest", kChosenLocation, false);
	report("binding_default_live", fallback == NULL
		|| fallback->reason == DRIVER_POLICY_REASON_DEFAULT,
		"lkpi_pcitest at %s: %s",
		fallback != NULL ? fallback->device.location : "(not loaded now)",
		fallback != NULL ? driver_policy_reason_name(
			(driver_policy_reason)fallback->reason) : "-");
	report("default_not_on_chosen_device",
		find_binding(bindings, count, "lkpi_pcitest", kChosenLocation, true)
			== NULL, "lkpi_pcitest does not run %s", kChosenLocation);
	report("alternative_not_on_default_device",
		find_binding(bindings, count, "edu_native", kChosenLocation, false)
			== NULL, "edu_native runs nothing else");

	char line[256];
	snprintf(line, sizeof(line),
		"driver_policy: pci %s [1234:11e8]: lkpi_pcitest not allowed: "
		"another driver is chosen", kChosenLocation);
	report("syslog_refused_default", syslog_contains(line), "%s", line);
	// the first edu device's slot is QEMU's choice: any location but ours
	report("syslog_refused_alternative", syslog_contains(
			"[1234:11e8]: edu_native not allowed: alternative, not chosen"),
		"edu_native refused the default's device");
	report("syslog_attach_default", syslog_contains(
			"[1234:11e8]: lkpi_pcitest (linuxkpi 0.1-test), default"),
		"lkpi_pcitest ran the other device, as LinuxKPI 0.1-test");
	snprintf(line, sizeof(line),
		"driver_policy: pci %s [1234:11e8]: edu_native (native 1.0-test), "
		"chosen", kChosenLocation);
	report("syslog_attach_chosen", syslog_contains(line), "%s", line);
	report("syslog_policy_loaded",
		syslog_contains("driver_policy: policy loaded"),
		"the boot loader's preloaded policy was used at boot");
}


static void
test_reload()
{
	driver_policy_state_info state;
	bool gotState = get_state(&state);
	report("state_at_boot", gotState && state.policy_present
		&& state.policy_valid && !state.using_previous && !state.native_only
		&& !state.default_drivers, "present %d valid %d previous %d",
		(int)state.policy_present, (int)state.policy_valid,
		(int)state.using_previous);

	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path,
			sizeof(path)) != B_OK) {
		report("reload_invalid", false, "no settings directory");
		return;
	}
	strlcat(path, "/kernel/drivers/" DRIVER_POLICY_FILE_NAME, sizeof(path));

	// keep the good file
	char good[4096];
	ssize_t goodLength = -1;
	int fd = open(path, O_RDONLY);
	if (fd >= 0) {
		goodLength = read(fd, good, sizeof(good));
		close(fd);
	}
	if (goodLength <= 0) {
		report("reload_invalid", false, "cannot read %s: %s", path,
			strerror(errno));
		return;
	}

	const char* invalid = "version 1\ndevice pci 1234 11e8 { state maybe }\n";
	fd = open(path, O_WRONLY | O_TRUNC);
	if (fd >= 0) {
		write(fd, invalid, strlen(invalid));
		close(fd);
	}
	status_t status = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_RELOAD, NULL, 0);
	gotState = get_state(&state);
	report("reload_invalid", status == B_BAD_DATA && gotState
		&& state.policy_present && !state.policy_valid,
		"reload: %s, valid %d", strerror(status), (int)state.policy_valid);

	fd = open(path, O_WRONLY | O_TRUNC);
	if (fd >= 0) {
		write(fd, good, goodLength);
		close(fd);
	}
	status = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_RELOAD, NULL, 0);
	gotState = get_state(&state);
	report("reload_valid", status == B_OK && gotState && state.policy_valid,
		"reload: %s, valid %d", strerror(status), (int)state.policy_valid);
}


/*!	Decision point 2, new-style drivers (device_node::_FindBestDriver()),
	with the real nvme_disk on three QEMU NVMe controllers: the harness's
	(default), one at slot 1c the policy disables, and one at slot 1d whose
	chosen module is not installed (the default runs after a second look).
*/
static void
test_new_style()
{
	static const char* kModule = "drivers/disk/nvme_disk/driver_v1";
	driver_policy_binding bindings[64];
	int32 count = get_bindings(bindings, 64);

	const driver_policy_binding* disabled = find_binding(bindings, count,
		kModule, "0000:00:1c.0", true);
	report("module_disabled_not_bound", disabled == NULL,
		"nvme_disk %s 0000:00:1c.0", disabled == NULL ? "does not run"
			: "runs");
	report("syslog_module_disabled", syslog_contains(
			"driver_policy: pci 0000:00:1c.0 [1b36:0010]: "
			"drivers/disk/nvme_disk/driver_v1 not allowed: device disabled"),
		"the refusal of the disabled device is logged");

	const driver_policy_binding* missing = find_binding(bindings, count,
		kModule, "0000:00:1d.0", true);
	report("module_chosen_missing_default", missing != NULL
		&& missing->reason == DRIVER_POLICY_REASON_CHOSEN_MISSING,
		"nvme_disk at 0000:00:1d.0: %s", missing != NULL
			? driver_policy_reason_name(
				(driver_policy_reason)missing->reason) : "(not bound)");
	report("syslog_module_chosen_missing", syslog_contains(
			"driver_policy: pci 0000:00:1d.0 [1b36:0010]: "
			"drivers/disk/nvme_disk/driver_v1 (native system), default "
			"(the chosen driver is not installed)"),
		"the fallback to the default is logged");

	// the harness's own controller: neither 1c nor 1d
	int32 others = 0;
	for (int32 i = 0; i < count; i++) {
		if (strcmp(bindings[i].driver, kModule) == 0
			&& strcmp(bindings[i].device.location, "0000:00:1c.0") != 0
			&& strcmp(bindings[i].device.location, "0000:00:1d.0") != 0
			&& bindings[i].reason == DRIVER_POLICY_REASON_DEFAULT
			&& strcmp(bindings[i].kind, "native") == 0)
			others++;
	}
	report("module_default_bound", others == 1,
		"%" B_PRId32 " other NVMe controller(s) run nvme_disk as default",
		others);
}


/*!	Copies are a policy value (design section 3.4): the image has edu_native
	in /boot/system/non-packaged (1.0-test) and in the user's non-packaged
	add-ons (1.0-test-user-copy), which Haiku's order would prefer; the
	policy names the non-packaged copy.
*/
static void
test_copies()
{
	driver_policy_binding bindings[64];
	int32 count = get_bindings(bindings, 64);
	const driver_policy_binding* running = find_binding(bindings, count,
		"edu_native", kChosenLocation, true);
	report("copy_policy_named_runs", running != NULL
		&& strcmp(running->driver_version, "1.0-test") == 0,
		"edu_native runs as %s (want 1.0-test, the non-packaged copy)",
		running != NULL ? running->driver_version : "(nothing)");
	report("syslog_copy_swapped", syslog_contains(
			"driver_policy: edu_native: using the non-packaged copy, not "
			"\"/boot/home/config/non-packaged/add-ons/kernel/drivers/"),
		"the user's copy gave way to the policy's copy");
}


/*!	One driver per device across both mechanisms (design 4.1): a legacy
	reservation fails while a new-style driver holds the device. edu_native
	(legacy) tries to reserve the NVMe controller at slot 1d, which nvme_disk
	(new-style) runs.
*/
static void
test_mechanisms()
{
	static const uint32 kTryReserve = 0x45445501;
	int fd = open("/dev/misc/edu_native/0", O_RDONLY);
	uint8 location[3] = { 0, 0x1d, 0 };
	status_t status = fd >= 0
		? (ioctl(fd, kTryReserve, location, sizeof(location)) == 0
			? B_OK : errno)
		: errno;
	if (fd >= 0)
		close(fd);
	report("legacy_refused_new_style_device", status == B_NOT_ALLOWED,
		"edu_native reserving 00:1d.0 (nvme_disk's): %s", strerror(status));
	report("syslog_other_mechanism", syslog_wait(
			"driver_policy: pci 0000:00:1d.0 [1b36:0010]: edu_native not "
			"allowed: a driver of the other kind (legacy or new-style) runs "
			"it"),
		"the refusal names the other kind of driver");
}


static status_t
driver_request(uint32 op, const char* driver, const char* location = "")
{
	driver_policy_driver_request request;
	memset(&request, 0, sizeof(request));
	strlcpy(request.driver, driver, sizeof(request.driver));
	strlcpy(request.location, location, sizeof(request.location));
	return _kern_generic_syscall(DRIVER_POLICY_SYSCALLS, op, &request,
		sizeof(request));
}


static bool
write_file(const char* path, const char* data, size_t length)
{
	int fd = open(path, O_WRONLY | O_TRUNC);
	if (fd < 0)
		return false;
	bool ok = write(fd, data, length) == (ssize_t)length;
	close(fd);
	return ok;
}


static bool
read_device(const char* path, char* text, size_t size)
{
	int fd = open(path, O_RDONLY);
	if (fd < 0)
		return false;
	ssize_t length = read(fd, text, size - 1);
	close(fd);
	text[length > 0 ? length : 0] = '\0';
	return length > 0;
}


/*!	A live switch with the kernel's steps (design 4.5; the library and the
	drivers command put them together in piece 2): slot 1e from edu_native
	to lkpi_pcitest and back. RELOAD a new policy, UNBIND the old driver
	(refused while its device is open), REPROBE the new one.
*/
static void
test_switching()
{
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path,
			sizeof(path)) != B_OK) {
		report("switch_unbind_busy", false, "no settings directory");
		return;
	}
	strlcat(path, "/kernel/drivers/" DRIVER_POLICY_FILE_NAME, sizeof(path));
	char good[4096];
	ssize_t goodLength = -1;
	int fd = open(path, O_RDONLY);
	if (fd >= 0) {
		goodLength = read(fd, good, sizeof(good) - 1);
		close(fd);
	}
	if (goodLength <= 0) {
		report("switch_unbind_busy", false, "cannot read the policy");
		return;
	}
	good[goodLength] = '\0';

	// an open device keeps its driver
	fd = open("/dev/misc/edu_native/0", O_RDONLY);
	status_t status = driver_request(DRIVER_POLICY_UNBIND, "edu_native");
	if (fd >= 0)
		close(fd);
	report("switch_unbind_busy", fd >= 0 && status == B_BUSY,
		"unbind edu_native with its device open: %s", strerror(status));

	// the policy now chooses lkpi_pcitest for slot 1e
	std::string switched(good);
	size_t at = switched.find("\tdriver edu_native\n");
	if (at != std::string::npos)
		switched.replace(at, strlen("\tdriver edu_native\n"),
			"\tdriver lkpi_pcitest\n");
	bool written = at != std::string::npos
		&& write_file(path, switched.c_str(), switched.size());
	status_t reloaded = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_RELOAD, NULL, 0);
	status_t unbound = driver_request(DRIVER_POLICY_UNBIND, "edu_native");
	struct stat st;
	bool gone = stat("/dev/misc/edu_native/0", &st) != 0;
	report("switch_old_unbound", written && reloaded == B_OK
		&& unbound == B_OK && gone,
		"policy %s, reload %s, unbind %s, /dev/misc/edu_native/0 %s",
		written ? "written" : "NOT written", strerror(reloaded),
		strerror(unbound), gone ? "gone" : "still there");
	report("syslog_switch_released", syslog_wait(
			"driver_policy: pci 0000:00:1e.0: edu_native released"),
		"edu_native released slot 1e");

	status_t reprobed = driver_request(DRIVER_POLICY_REPROBE,
		"lkpi_pcitest");
	report("switch_new_attached", syslog_wait(
			"driver_policy: pci 0000:00:1e.0 [1234:11e8]: lkpi_pcitest "
			"(linuxkpi 0.1-test), chosen"),
		"reprobe lkpi_pcitest: %s; it runs slot 1e as chosen",
		strerror(reprobed));

	// back: the original policy, edu_native again
	write_file(path, good, goodLength);
	reloaded = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_RELOAD, NULL, 0);
	unbound = driver_request(DRIVER_POLICY_UNBIND, "lkpi_pcitest");
	reprobed = driver_request(DRIVER_POLICY_REPROBE, "edu_native");
	char text[32] = "";
	bool back = read_device("/dev/misc/edu_native/0", text, sizeof(text));
	report("switch_back", reloaded == B_OK && unbound == B_OK
		&& reprobed == B_OK && back && strcmp(text, "00:1e.0\n") == 0,
		"reload %s, unbind %s, reprobe %s, edu_native reads \"%.7s\"",
		strerror(reloaded), strerror(unbound), strerror(reprobed), text);

	// new-style. A disk is held open by the disk device manager, so
	// nvme_disk cannot be unbound live (design 4.5: "at next restart"):
	// slot 1d gives B_BUSY. Slot 1c, disabled at boot, is enabled live: the
	// policy chooses nvme_disk for it and REPROBE binds it. It stays bound
	// after the policy is restored, until the next restart.
	static const char* kModule = "drivers/disk/nvme_disk/driver_v1";
	unbound = driver_request(DRIVER_POLICY_UNBIND, kModule, "0000:00:1d.0");
	report("module_unbind_busy", unbound == B_BUSY,
		"unbind nvme_disk from slot 1d (a disk, held open): %s",
		strerror(unbound));

	std::string enabled(good);
	static const char* kDisabled
		= "device pci 1b36 0010 at 0000:00:1c.0 {\n\tstate disabled\n";
	at = enabled.find(kDisabled);
	if (at != std::string::npos) {
		enabled.replace(at, strlen(kDisabled),
			"device pci 1b36 0010 at 0000:00:1c.0 {\n\tstate chosen\n"
			"\tdriver drivers/disk/nvme_disk/driver_v1\n");
	}
	written = at != std::string::npos
		&& write_file(path, enabled.c_str(), enabled.size());
	reloaded = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_RELOAD, NULL, 0);
	reprobed = driver_request(DRIVER_POLICY_REPROBE, kModule, "0000:00:1c.0");
	driver_policy_binding bindings[64];
	int32 count = get_bindings(bindings, 64);
	const driver_policy_binding* enabledBinding = find_binding(bindings,
		count, kModule, "0000:00:1c.0", true);
	report("module_reprobe_binds", written && reloaded == B_OK
		&& reprobed == B_OK && enabledBinding != NULL
		&& enabledBinding->reason == DRIVER_POLICY_REASON_CHOSEN,
		"policy %s, reload %s, reprobe %s; nvme_disk at slot 1c: %s",
		written ? "written" : "NOT written", strerror(reloaded),
		strerror(reprobed), enabledBinding != NULL
			? driver_policy_reason_name(
				(driver_policy_reason)enabledBinding->reason)
			: "(not bound)");

	write_file(path, good, goodLength);
	reloaded = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_RELOAD, NULL, 0);
	report("module_policy_restored", reloaded == B_OK, "reload %s",
		strerror(reloaded));
}


static int
run_command(const char* command, std::string* output = NULL)
{
	FILE* pipe = popen(command, "r");
	if (pipe == NULL)
		return -1;
	char buffer[512];
	while (fgets(buffer, sizeof(buffer), pipe) != NULL) {
		if (output != NULL)
			*output += buffer;
	}
	int status = pclose(pipe);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


static bool
history_contains(const char* text)
{
	FILE* file = fopen("/boot/system/var/log/drivers.log", "r");
	if (file == NULL)
		return false;
	char line[512];
	bool found = false;
	while (!found && fgets(line, sizeof(line), file) != NULL)
		found = strstr(line, text) != NULL;
	fclose(file);
	return found;
}


/*!	The drivers command and libdriverchoice (design 4.5-4.7): a switch that
	fails verification and is reverted, disable, a live switch that holds,
	the history. The original policy is put back at the end.
*/
static void
test_command()
{
	std::string good;
	{
		char path[B_PATH_NAME_LENGTH];
		find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path,
			sizeof(path));
		strlcat(path, "/kernel/drivers/" DRIVER_POLICY_FILE_NAME,
			sizeof(path));
		FILE* file = fopen(path, "r");
		char buffer[4096];
		size_t length = file != NULL
			? fread(buffer, 1, sizeof(buffer), file) : 0;
		if (file != NULL)
			fclose(file);
		good.assign(buffer, length);
	}

	// lkpi_pcitest takes the device but publishes nothing, so it is
	// unloaded at once: verification fails, edu_native comes back
	std::string output;
	int exitCode = run_command("drivers use 0000:00:1e.0 lkpi_pcitest "
		"--timeout 3 2>&1", &output);
	char text[32] = "";
	bool back = read_device("/dev/misc/edu_native/0", text, sizeof(text));
	report("command_use_reverted", exitCode == 2 && back
		&& strcmp(text, "00:1e.0\n") == 0
		&& history_contains("use 0000:00:1e.0: edu_native -> lkpi_pcitest: "
			"reverted"),
		"exit %d, edu_native %s; %s", exitCode,
		back ? "back" : "NOT back", output.c_str());

	output.clear();
	exitCode = run_command("drivers disable 0000:00:1e.0 2>&1", &output);
	struct stat st;
	bool gone = stat("/dev/misc/edu_native/0", &st) != 0;
	std::string policyText;
	run_command("drivers policy", &policyText);
	report("command_disable", exitCode == 0 && gone
		&& policyText.find("at 0000:00:1e.0: disabled") != std::string::npos,
		"exit %d, device %s; %s", exitCode, gone ? "gone" : "still there",
		output.c_str());

	output.clear();
	exitCode = run_command("drivers use 0000:00:1e.0 edu_native 2>&1",
		&output);
	back = read_device("/dev/misc/edu_native/0", text, sizeof(text));
	report("command_use_live", exitCode == 0 && back
		&& strcmp(text, "00:1e.0\n") == 0
		&& history_contains("use 0000:00:1e.0: (none) -> edu_native: ok"),
		"exit %d, edu_native %s; %s", exitCode,
		back ? "runs slot 1e" : "does NOT run slot 1e", output.c_str());

	std::string listing;
	exitCode = run_command("drivers list", &listing);
	report("command_list", exitCode == 0
		&& listing.find("0000:00:1e.0") != std::string::npos
		&& listing.find("edu_native") != std::string::npos
		&& listing.find("policy: in effect") != std::string::npos,
		"exit %d, %zu bytes", exitCode, listing.size());

	// put the harness policy back (the library rewrote the file)
	char path[B_PATH_NAME_LENGTH];
	find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path, sizeof(path));
	strlcat(path, "/kernel/drivers/" DRIVER_POLICY_FILE_NAME, sizeof(path));
	write_file(path, good.data(), good.size());
	_kern_generic_syscall(DRIVER_POLICY_SYSCALLS, DRIVER_POLICY_RELOAD,
		NULL, 0);
}


static bool
file_exists(const char* path)
{
	struct stat st;
	return stat(path, &st) == 0;
}


/*!	driver_policy_settle ("drivers settle", design 4.5 and 5). At boot its
	launch job already removed slot 1d's entry: the chosen module is not
	installed (the wait is in main()). Then two starts are simulated by
	running it again with a marker in place: a switch "at next restart" that
	the new driver did not take (the previous policy comes back), and one
	it did (the marker goes).
*/
static void
test_settle(const std::string& atBoot)
{
	std::string policyText;
	run_command("drivers policy", &policyText);
	report("settle_fallback_at_boot",
		history_contains("fallback 0000:00:1d.0: "
			"drivers/disk/renga_not_installed/driver_v1 -> "
			"drivers/disk/nvme_disk/driver_v1")
		&& policyText.find("0000:00:1d.0") == std::string::npos,
		"slot 1d's entry %s; the history %s it",
		policyText.find("0000:00:1d.0") == std::string::npos
			? "is gone" : "is still there",
		atBoot.empty() ? "does not show" : "shows");

	report("kernel_failed_starts", syslog_contains(
			" unconfirmed start(s) before this one"),
		"the boot loader passed its count of unconfirmed starts");
	driver_policy_state_info state;
	report("state_failed_starts", get_state(&state)
		&& state.failed_starts == 0 && !state.default_drivers,
		"failed_starts %d (a fresh image: 0)", (int)state.failed_starts);

	// add-only ABI: a caller built before failed_starts passes the older
	// struct and gets its part; the bytes after it stay untouched
	driver_policy_state_info older;
	memset(&older, 0x5a, sizeof(older));
	status_t olderStatus = _kern_generic_syscall(DRIVER_POLICY_SYSCALLS,
		DRIVER_POLICY_GET_STATE, &older,
		offsetof(driver_policy_state_info, failed_starts));
	report("state_older_size", olderStatus == B_OK
		&& older.policy_present == state.policy_present
		&& older.failed_starts == (int32)0x5a5a5a5a,
		"GET_STATE with the pre-failed_starts size: %s, tail %s",
		strerror(olderStatus), older.failed_starts == (int32)0x5a5a5a5a
			? "untouched" : "OVERWRITTEN");

	char path[B_PATH_NAME_LENGTH];
	find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path, sizeof(path));
	std::string base = std::string(path) + "/kernel/drivers/"
		DRIVER_POLICY_FILE_NAME;
	std::string marker = base + ".switching";

	// a switch at the next restart that the new driver does not take:
	// lkpi_pcitest cannot reserve slot 1e while edu_native holds it
	std::string output;
	int exitCode = run_command("drivers use 0000:00:1e.0 lkpi_pcitest "
		"--at-boot 2>&1", &output);
	bool markerWritten = file_exists(marker.c_str());
	std::string settled;
	run_command("drivers settle 2>&1", &settled);
	std::string after;
	run_command("drivers policy", &after);
	report("settle_at_boot_failed", exitCode == 0 && markerWritten
		&& !file_exists(marker.c_str())
		&& after.find("0000:00:1e.0: chosen edu_native") != std::string::npos
		&& history_contains("settle 0000:00:1e.0: edu_native -> lkpi_pcitest:"
			" the new driver did not take the device"),
		"use --at-boot exit %d, marker %s; settle: %s", exitCode,
		markerWritten ? "written" : "NOT written", settled.c_str());

	// a switch at the next restart that worked: edu_native holds 1e
	FILE* file = fopen(marker.c_str(), "w");
	if (file != NULL) {
		fputs("device \"0000:00:1e.0\"\nold \"lkpi_pcitest\"\n"
			"new \"edu_native\"\ndeadline 0\nat_boot true\n", file);
		fclose(file);
	}
	settled.clear();
	run_command("drivers settle 2>&1", &settled);
	report("settle_at_boot_ok", !file_exists(marker.c_str())
		&& history_contains("settle 0000:00:1e.0: lkpi_pcitest -> edu_native:"
			" ok (at restart)"),
		"settle: %s", settled.c_str());
}


//! A driver (any, if \a driver is NULL) holds the device at \a location.
static bool
bound_at(const char* location, const char* driver)
{
	driver_policy_binding bindings[64];
	int32 count = get_bindings(bindings, 64);
	for (int32 i = 0; i < count; i++) {
		if (strcmp(bindings[i].device.location, location) == 0
			&& (driver == NULL || strcmp(bindings[i].driver, driver) == 0))
			return true;
	}
	return false;
}


static std::string
write_report(const char* name, const char* reason, long when, long uptime,
	const char* driverLine, const char* frameImage)
{
	std::string path = std::string("/tmp/driver_choice_") + name + ".txt";
	FILE* file = fopen(path.c_str(), "w");
	if (file == NULL)
		return path;
	fprintf(file, "Renga kernel crash report\n\n"
		"==== Renga crash report begin ====\nformat: 1\nreason: %s\n"
		"message: driver choice test\ntime: %ld\n"
		"uptime_us: %ld, cpu_count: 1, debugger_cpu: 0\n", reason, when,
		uptime);
	if (driverLine != NULL)
		fprintf(file, "driver: %s\n", driverLine);
	fprintf(file, "--- cpu 0: thread 1 \"test\"\n"
		" 0 ffffffff80000000 (+  16) ffffffff80000010   <kernel_x86_64> "
			"panic + 0x10\n"
		" 1 ffffffff80000020 (+  16) ffffffff80000030   <%s> "
			"test_function + 0x20\n"
		"--- loaded kernel images\n==== Renga crash report end ====\n",
		frameImage);
	fclose(file);
	return path;
}


/*!	Crash strikes (design 5): "drivers strike <report>", which
	crash_collector runs for each kernel report it saves. Made-up reports
	blame edu_native, which runs slot 1e.
*/
static void
test_strikes()
{
	unlink("/boot/system/var/driver_policy/strikes");
	long now = (long)time(NULL);

	// a debugger entry on purpose is no crash
	std::string output;
	std::string user = write_report("user", "user request", now - 300, 1000,
		"/boot/system/add-ons/kernel/drivers/bin/edu_native (init_driver)",
		"edu_native");
	int exitCode = run_command(("drivers strike " + user + " 2>&1").c_str(),
		&output);
	report("strike_user_request_ignored", exitCode == 0
		&& output.find("not a crash") != std::string::npos,
		"exit %d: %s", exitCode, output.c_str());

	// a panic in edu_native's init hook: strike 1, still running
	std::string first = write_report("first", "panic", now - 200, 2000,
		"/boot/system/non-packaged/add-ons/kernel/drivers/bin/edu_native "
			"(init_driver)", "kernel_x86_64");
	output.clear();
	exitCode = run_command(("drivers strike " + first + " 2>&1").c_str(),
		&output);
	report("strike_first", exitCode == 0
		&& output.find("strike 1 for edu_native at 0000:00:1e.0")
			!= std::string::npos
		&& bound_at("0000:00:1e.0", "edu_native")
		&& history_contains("strike 0000:00:1e.0: edu_native -> (none): "
			"crashed (panic), strike 1"),
		"exit %d: %s", exitCode, output.c_str());

	// the same report again (crash_collector run twice) counts once
	output.clear();
	run_command(("drivers strike " + first + " 2>&1").c_str(), &output);
	report("strike_counted_once",
		output.find("already counted") != std::string::npos,
		"%s", output.c_str());

	// a panic elsewhere whose backtrace runs through edu_native: strike 2,
	// the device is disabled
	std::string second = write_report("second", "panic", now - 100, 3000,
		NULL, "edu_native");
	output.clear();
	exitCode = run_command(("drivers strike " + second + " 2>&1").c_str(),
		&output);
	std::string policyText;
	run_command("drivers policy", &policyText);
	report("strike_second_disables", exitCode == 0
		&& output.find("strike 2 for edu_native") != std::string::npos
		&& policyText.find("0000:00:1e.0: disabled") != std::string::npos
		&& policyText.find("edu_native crashed twice") != std::string::npos
		&& !bound_at("0000:00:1e.0", NULL),
		"exit %d: %s; policy %s", exitCode, output.c_str(),
		policyText.find("edu_native crashed twice") != std::string::npos
			? "disabled (crashed twice)" : "NOT disabled");

	// back to the image's entry for the tests after this one
	unlink("/boot/system/var/driver_policy/strikes");
	unlink(user.c_str());
	unlink(first.c_str());
	unlink(second.c_str());
	output.clear();
	exitCode = run_command("drivers use 0000:00:1e.0 edu_native 2>&1",
		&output);
	report("strike_restore", exitCode == 0
		&& bound_at("0000:00:1e.0", "edu_native"),
		"exit %d: %s", exitCode, output.c_str());
}


/*!	lkpictl disable/enable write the driver policy through libdriverchoice
	(design 4.6), no longer the dev/ boot link. edu_native, which runs slot
	1e, gets a LinuxKPI manifest for the test, so lkpictl knows it.
*/
static void
test_lkpictl()
{
	char path[B_PATH_NAME_LENGTH];
	find_directory(B_USER_NONPACKAGED_DATA_DIRECTORY, -1, true, path,
		sizeof(path));
	std::string dir = std::string(path) + "/linuxkpi/drivers";
	create_directory(dir.c_str(), 0755);
	std::string manifest = dir + "/edu_native";
	FILE* file = fopen(manifest.c_str(), "w");
	if (file != NULL) {
		fputs("name edu_native\ndescription \"driver choice test\"\n"
			"version \"1.0-test\"\nclass misc\npublish misc/edu_native\n"
			"device 1234 11e8 \"QEMU edu\"\n", file);
		fclose(file);
	}
	find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path, sizeof(path));
	std::string linkPath;
	{
		char addons[B_PATH_NAME_LENGTH];
		find_directory(B_USER_NONPACKAGED_ADDONS_DIRECTORY, -1, false, addons,
			sizeof(addons));
		linkPath = std::string(addons) + "/kernel/drivers/dev/misc/edu_native";
	}
	struct stat st;
	bool linkBefore = lstat(linkPath.c_str(), &st) == 0;

	// ACTIVE FOR
	std::string table;
	int exitCode = run_command("/bin/lkpictl drivers 2>&1", &table);
	size_t line = table.find("\nedu_native");
	std::string row = line == std::string::npos ? ""
		: table.substr(line + 1, table.find('\n', line + 1) - line - 1);
	report("lkpictl_active_for", exitCode == 0
		&& table.find("ACTIVE FOR") != std::string::npos
		&& row.find("0000:00:1e.0") != std::string::npos,
		"exit %d, row \"%s\"", exitCode, row.c_str());

	// disable with an alternative that cannot take the device: reverted,
	// the old entry back
	std::string output;
	exitCode = run_command("/bin/lkpictl disable edu_native --use lkpi_pcitest"
		" 2>&1", &output);
	std::string policyText;
	run_command("drivers policy", &policyText);
	report("lkpictl_disable_use_reverted", exitCode != 0
		&& output.find("reverted") != std::string::npos
		&& policyText.find("0000:00:1e.0: chosen edu_native")
			!= std::string::npos
		&& bound_at("0000:00:1e.0", "edu_native"),
		"exit %d: %s", exitCode, output.c_str());

	// disable: the device gets no driver, live; the boot link stays
	output.clear();
	exitCode = run_command("/bin/lkpictl disable edu_native 2>&1", &output);
	policyText.clear();
	run_command("drivers policy", &policyText);
	bool unbound = !bound_at("0000:00:1e.0", NULL);
	report("lkpictl_disable_policy", exitCode == 0
		&& policyText.find("0000:00:1e.0: disabled") != std::string::npos
		&& unbound && (lstat(linkPath.c_str(), &st) == 0) == linkBefore,
		"exit %d, %s; policy %s; boot link %s: %s", exitCode,
		unbound ? "no driver" : "STILL BOUND",
		policyText.find("0000:00:1e.0: disabled") != std::string::npos
			? "disabled" : "NOT disabled",
		(lstat(linkPath.c_str(), &st) == 0) == linkBefore
			? "untouched" : "CHANGED", output.c_str());
	table.clear();
	run_command("/bin/lkpictl drivers 2>&1", &table);
	line = table.find("\nedu_native");
	row = line == std::string::npos ? ""
		: table.substr(line + 1, table.find('\n', line + 1) - line - 1);
	report("lkpictl_disabled_row", row.find(" no ") != std::string::npos
		&& row.find("0000:00:1e.0") == std::string::npos,
		"row \"%s\"", row.c_str());

	// enable undoes disable: the entry disable replaced (the image's
	// "chosen edu_native") comes back, not Default (which is lkpi_pcitest
	// here), and edu_native gets the device back at once
	output.clear();
	exitCode = run_command("/bin/lkpictl enable edu_native 2>&1", &output);
	policyText.clear();
	run_command("drivers policy", &policyText);
	bool restored = policyText.find("0000:00:1e.0: chosen edu_native")
		!= std::string::npos;
	report("lkpictl_enable", exitCode == 0 && restored
		&& history_contains("enable 0000:00:1e.0")
		&& bound_at("0000:00:1e.0", "edu_native"),
		"exit %d, entry %s, edu_native %s: %s", exitCode,
		restored ? "restored" : "NOT restored",
		bound_at("0000:00:1e.0", "edu_native") ? "back" : "NOT back",
		output.c_str());

	unlink(manifest.c_str());
}


/*!	"Default drivers" from the boot menu (design section 5): the policy is
	present but not used, slot 1e gets the default driver, and the user's
	choice survives the start (the settle job leaves it alone).
*/
static void
test_safe_mode_default(const driver_policy_state_info& state)
{
	report("safe_mode_state", state.default_drivers && state.policy_present
		&& !state.native_only, "default_drivers %d, policy present %d",
		(int)state.default_drivers, (int)state.policy_present);

	scan("/dev/net");
	scan("/dev/misc");
	char line[160];
	snprintf(line, sizeof(line), "driver_policy: pci %s [1234:11e8]: "
		"lkpi_pcitest (", kChosenLocation);
	bool defaultRan = false;
	for (int i = 0; i < 20 && !defaultRan; i++) {
		defaultRan = syslog_contains(line)
			&& syslog_contains("(safe mode: default drivers)");
		if (!defaultRan)
			snooze(500000);
	}
	report("safe_mode_default_driver", defaultRan,
		"syslog: \"%s...\" with \"(safe mode: default drivers)\"", line);
	struct stat st;
	report("safe_mode_chosen_not_run",
		!bound_at(kChosenLocation, "edu_native")
			&& stat("/dev/misc/edu_native/0", &st) != 0,
		"edu_native does not run %s", kChosenLocation);

	// the boot's settle job has run (or would have by now): the choice is
	// still in the policy file
	snooze(5000000);
	std::string policy;
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path,
			sizeof(path)) == B_OK) {
		strlcat(path, "/kernel/drivers/driver_policy", sizeof(path));
		FILE* file = fopen(path, "r");
		if (file != NULL) {
			char text[256];
			while (fgets(text, sizeof(text), file) != NULL)
				policy += text;
			fclose(file);
		}
	}
	report("safe_mode_choice_kept",
		policy.find(std::string(kChosenLocation)) != std::string::npos
			&& policy.find("edu_native") != std::string::npos,
		"the policy still chooses edu_native for %s", kChosenLocation);
}


// #pragma mark - USB (piece 4)


static void
host(const char* request)
{
	printf("CE-HOST %s\n", request);
	fflush(stdout);
}


//! Whether /dev/misc/<driver>/0 opens, within \a seconds.
static bool
usb_device_wait(const char* driver, bool present, int seconds)
{
	char path[64];
	snprintf(path, sizeof(path), "/dev/misc/%s/0", driver);
	for (int i = 0; ; i++) {
		scan("/dev/misc");
		int fd = open(path, O_RDONLY);
		if (fd >= 0)
			close(fd);
		if ((fd >= 0) == present)
			return true;
		if (i >= seconds * 5)
			return false;
		snooze(200000);
	}
}


//! The USB binding of \a driver, if any (its port path in \a location).
static bool
usb_bound(const char* driver, std::string* location = NULL,
	int32* reason = NULL)
{
	driver_policy_binding bindings[64];
	int32 count = get_bindings(bindings, 64);
	for (int32 i = 0; i < count; i++) {
		if (bindings[i].device.bus != DRIVER_POLICY_BUS_USB
			|| strcmp(bindings[i].driver, driver) != 0)
			continue;
		if (location != NULL)
			*location = bindings[i].device.location;
		if (reason != NULL)
			*reason = bindings[i].reason;
		return true;
	}
	return false;
}


/*!	Pulls the reader out and waits until neither test driver runs it any
	more (published device and binding gone).
*/
static bool
usb_unplug()
{
	host("usb_ccid remove");
	for (int i = 0; i < 100; i++) {
		if (!usb_bound("usb_ccidtest") && !usb_bound("usb_ccidtest_alt")
			&& usb_device_wait("usb_ccidtest", false, 0)
			&& usb_device_wait("usb_ccidtest_alt", false, 0))
			return true;
		snooze(200000);
	}
	return false;
}


static bool
is_port_path(const std::string& path)
{
	// "<bus>.<port>[.<port>...]"
	if (path.empty() || path[0] < '0' || path[0] > '9'
		|| path.find('.') == std::string::npos)
		return false;
	for (size_t i = 0; i < path.size(); i++) {
		char c = path[i];
		if (!((c >= '0' && c <= '9') || (c == '.' && i + 1 < path.size()
				&& path[i + 1] != '.')))
			return false;
	}
	return true;
}


static status_t
reload_with(const char* path, const std::string& text)
{
	int fd = open(path, O_WRONLY | O_TRUNC);
	if (fd < 0)
		return errno;
	write(fd, text.c_str(), text.size());
	close(fd);
	return _kern_generic_syscall(DRIVER_POLICY_SYSCALLS, DRIVER_POLICY_RELOAD,
		NULL, 0);
}


/*!	Decision point 3 (the USB stack's offers), port paths, interface rules
	and hot-plug, with QEMU's usb-ccid reader (08e6:4433, interface 0 of
	class 0x0b), which the harness plugs into its xHCI controller on
	request. usb_ccidtest (default) matches the device by its IDs,
	usb_ccidtest_alt (alternative) by the interface class.
*/
static void
test_usb()
{
	// Default: the default driver runs it, the alternative is not offered
	host("usb_ccid add");
	bool appeared = usb_device_wait("usb_ccidtest", true, 20);
	std::string location;
	int32 reason = -1;
	bool bound = usb_bound("usb_ccidtest", &location, &reason);
	report("usb_default_binds", appeared && bound
		&& reason == DRIVER_POLICY_REASON_DEFAULT,
		"/dev/misc/usb_ccidtest/0 %s; binding %s, reason %d",
		appeared ? "published" : "MISSING", bound ? location.c_str() : "none",
		(int)reason);
	report("usb_port_path", is_port_path(location),
		"\"%s\"", location.c_str());
	std::string line = "usb " + location
		+ " [08e6:4433] interface 0: usb_ccidtest_alt not allowed: "
		"alternative, not chosen";
	bool altAbsent = !usb_device_wait("usb_ccidtest_alt", true, 1)
		&& !usb_bound("usb_ccidtest_alt");
	report("usb_alternative_refused", altAbsent
		&& syslog_wait(line.c_str()), "%s; \"%s\" %s",
		altAbsent ? "not bound" : "BOUND", line.c_str(),
		syslog_contains(line.c_str()) ? "logged" : "NOT logged");
	line = "usb " + location + " [08e6:4433]: usb_ccidtest (native 1.0-test), "
		"default";
	report("usb_attach_line", syslog_wait(line.c_str()), "\"%s\"",
		line.c_str());
	std::string table;
	int exitCode = run_command("drivers list 2>&1", &table);
	size_t row = table.find("usb " + location + " ");
	std::string rowText = row == std::string::npos ? ""
		: table.substr(row, table.find('\n', row) - row);
	report("usb_list", exitCode == 0
		&& rowText.find("usb_ccidtest") != std::string::npos
		&& rowText.find("08e6:4433") != std::string::npos,
		"exit %d, row \"%s\"", exitCode, rowText.c_str());

	// Unplugged: the driver lets it go and the binding is released
	bool gone = usb_unplug();
	line = "usb " + location + ": usb_ccidtest released";
	report("usb_unplug_released", gone && !usb_bound("usb_ccidtest")
		&& syslog_wait(line.c_str()), "device %s, binding %s, \"%s\" %s",
		gone ? "gone" : "STILL THERE",
		usb_bound("usb_ccidtest") ? "KEPT" : "released", line.c_str(),
		syslog_contains(line.c_str()) ? "logged" : "NOT logged");

	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path,
			sizeof(path)) != B_OK) {
		report("usb_chosen", false, "no settings directory");
		return;
	}
	strlcat(path, "/kernel/drivers/" DRIVER_POLICY_FILE_NAME, sizeof(path));
	std::string good;
	{
		FILE* file = fopen(path, "r");
		char buffer[1024];
		size_t length;
		while (file != NULL
			&& (length = fread(buffer, 1, sizeof(buffer), file)) > 0)
			good.append(buffer, length);
		if (file != NULL)
			fclose(file);
	}

	// Chosen at that port: the alternative runs it, the default is refused
	std::string chosen = good + "device usb 08e6 4433 at " + location
		+ " {\n\tstate chosen\n\tdriver usb_ccidtest_alt\n"
		"\tsince \"2026-12-15T00:00:00Z\"\n"
		"\treason \"harness: driver choice test, USB\"\n}\n";
	status_t status = reload_with(path, chosen);
	host("usb_ccid add");
	appeared = usb_device_wait("usb_ccidtest_alt", true, 20);
	std::string altLocation;
	reason = -1;
	bound = usb_bound("usb_ccidtest_alt", &altLocation, &reason);
	report("usb_chosen", status == B_OK && appeared && bound
		&& reason == DRIVER_POLICY_REASON_CHOSEN && altLocation == location,
		"reload %s; /dev/misc/usb_ccidtest_alt/0 %s; binding %s, reason %d",
		strerror(status), appeared ? "published" : "MISSING",
		bound ? altLocation.c_str() : "none", (int)reason);
	line = "usb " + location + " [08e6:4433]: usb_ccidtest not allowed: "
		"another driver is chosen";
	bool defaultAbsent = !usb_device_wait("usb_ccidtest", true, 1)
		&& !usb_bound("usb_ccidtest");
	report("usb_default_refused", defaultAbsent
		&& syslog_wait(line.c_str()), "%s; \"%s\" %s",
		defaultAbsent ? "not bound" : "BOUND", line.c_str(),
		syslog_contains(line.c_str()) ? "logged" : "NOT logged");
	usb_unplug();

	// An interface rule: interface 0 disabled. The alternative, which is
	// offered interface 0, is refused; the default, which takes the device
	// as a whole, is not concerned by an interface rule.
	std::string disabled = good + "device usb 08e6 4433 interface 0 {\n"
		"\tstate disabled\n\tsince \"2026-12-15T00:00:00Z\"\n"
		"\treason \"harness: driver choice test, USB interface\"\n}\n";
	status = reload_with(path, disabled);
	host("usb_ccid add");
	appeared = usb_device_wait("usb_ccidtest", true, 20);
	std::string ruleLocation;
	bool defaultBound = usb_bound("usb_ccidtest", &ruleLocation);
	line = "usb " + location + " [08e6:4433] interface 0: usb_ccidtest_alt "
		"not allowed: device disabled";
	bool refusedLogged = syslog_wait(line.c_str());
	bool altBound = usb_device_wait("usb_ccidtest_alt", true, 1)
		|| usb_bound("usb_ccidtest_alt");
	report("usb_interface_rule", status == B_OK && appeared && defaultBound
		&& ruleLocation == location && !altBound && refusedLogged,
		"reload %s; usb_ccidtest %s at %s, usb_ccidtest_alt %s; \"%s\" %s",
		strerror(status), appeared ? "runs it" : "MISSING",
		ruleLocation.c_str(), altBound ? "BOUND" : "not bound", line.c_str(),
		refusedLogged ? "logged" : "NOT logged");
	usb_unplug();

	status = reload_with(path, good);
	report("usb_policy_restored", status == B_OK, "reload %s",
		strerror(status));
}


int
main()
{
	driver_policy_state_info bootState;
	if (get_state(&bootState) && bootState.default_drivers) {
		test_safe_mode_default(bootState);
		printf("CE-SUITE %s %s\n", SUITE, sFailures == 0 ? "PASS" : "FAIL");
		return sFailures == 0 ? 0 : 1;
	}

	// the boot's "drivers settle" job rewrites the policy (slot 1d's
	// entry goes, design 5): wait for it before reading anything
	std::string atBootHistory;
	for (int i = 0; i < 120; i++) {
		if (history_contains("fallback 0000:00:1d.0")) {
			atBootHistory = "yes";
			break;
		}
		snooze(500000);
	}

	test_binding();
	test_new_style();
	test_copies();
	test_mechanisms();
	test_switching();
	test_command();
	test_settle(atBootHistory);
	test_strikes();
	test_lkpictl();
	test_usb();
	test_reload();
	printf("CE-SUITE %s %s\n", SUITE, sFailures == 0 ? "PASS" : "FAIL");
	return sFailures == 0 ? 0 : 1;
}
