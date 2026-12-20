/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */


/*!	drivers: see and change which driver runs a device
	(docs/design/driver-choice.md section 4.6).
*/


#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <DriverChoice.h>
#include <driver_policy.h>


using namespace DriverChoice;


static void
usage(FILE* out)
{
	fprintf(out,
		"Usage: drivers <command> [...]\n"
		"  list                         devices with a driver: driver, kind,"
			" version, why\n"
		"  policy                       the policy entries\n"
		"  use <location> <driver> [--at-boot] [--timeout <s>]\n"
		"                               make <driver> run the device\n"
		"  disable <location>           no driver runs the device\n"
		"  reset <location>             the device runs its default driver\n"
		"  copy <driver> system|non-packaged|user\n"
		"                               which copy of a driver runs\n"
		"  history                      the last changes\n"
		"  settle                       finish switches at boot (run by the"
			" system)\n"
		"  strike <report>              count a kernel crash report against"
			" the\n"
		"                               driver it names (run by"
			" crash_collector)\n"
		"A location is a PCI address, e.g. 0000:03:00.0 (see \"drivers"
			" list\").\n");
}


static int
list_bindings()
{
	std::vector<driver_policy_binding> bindings;
	status_t status = GetBindings(bindings);
	if (status != B_OK) {
		fprintf(stderr, "drivers: cannot read the bindings: %s\n",
			strerror(status));
		return 1;
	}
	printf("%-14s %-9s %-34s %-9s %-12s %s\n", "LOCATION", "ID", "DRIVER",
		"KIND", "VERSION", "WHY");
	for (const driver_policy_binding& binding : bindings) {
		char id[16];
		snprintf(id, sizeof(id), "%04x:%04x", binding.device.vendor,
			binding.device.product);
		// a USB device's location is its port path: say so
		char location[DRIVER_POLICY_MAX_LOCATION + 8];
		snprintf(location, sizeof(location), "%s%s",
			binding.device.bus == DRIVER_POLICY_BUS_USB ? "usb " : "",
			binding.device.location);
		printf("%-14s %-9s %-34s %-9s %-12s %s\n", location, id,
			binding.driver, binding.kind, binding.driver_version,
			driver_policy_reason_name((driver_policy_reason)binding.reason));
	}

	driver_policy_state_info state;
	if (GetState(state) == B_OK) {
		printf("\npolicy: %s%s%s%s\n",
			!state.policy_present ? "none (every device runs its default)"
				: state.policy_valid ? "in effect"
				: "does not validate, ignored",
			state.using_previous ? "; an unfinished switch was undone at boot"
				: "",
			state.default_drivers ? "; default drivers (safe mode, or after "
				"unconfirmed starts)" : "",
			state.native_only ? "; safe mode: native drivers only" : "");
	}
	return 0;
}


static int
list_policy()
{
	Policy policy;
	status_t status = policy.Load();
	if (status != B_OK) {
		fprintf(stderr, "drivers: %s does not validate\n",
			PolicyPath().c_str());
		return 1;
	}
	if (policy.Devices().empty() && policy.Drivers().empty())
		printf("No entries: every device runs its default driver.\n");
	for (const DeviceEntry& entry : policy.Devices()) {
		std::string key;
		for (const std::string& token : entry.key)
			key += (key.empty() ? "" : " ") + token;
		printf("device %s: %s%s%s%s%s\n", key.c_str(), entry.state.c_str(),
			entry.driver.empty() ? "" : " ", entry.driver.c_str(),
			entry.reason.empty() ? "" : " - ", entry.reason.c_str());
	}
	for (const DriverEntry& entry : policy.Drivers())
		printf("driver %s: the %s copy\n", entry.name.c_str(),
			entry.copy.c_str());
	return 0;
}


static int
show_history()
{
	FILE* file = fopen(HistoryPath(), "r");
	if (file == NULL) {
		printf("No changes yet.\n");
		return 0;
	}
	char line[512];
	while (fgets(line, sizeof(line), file) != NULL)
		fputs(line, stdout);
	fclose(file);
	return 0;
}


static int
report(status_t status, const SwitchResult& result)
{
	printf("%s\n", result.message.c_str());
	if (status == B_OK)
		return 0;
	return result.reverted ? 2 : 1;
}


int
main(int argc, char** argv)
{
	if (argc < 2) {
		usage(stderr);
		return 1;
	}
	const char* command = argv[1];
	SwitchResult result;

	if (strcmp(command, "list") == 0)
		return list_bindings();
	if (strcmp(command, "policy") == 0)
		return list_policy();
	if (strcmp(command, "history") == 0)
		return show_history();
	if (strcmp(command, "strike") == 0 && argc == 3) {
		std::string summary;
		status_t status = StrikeFromReport(argv[2], summary);
		fputs(summary.c_str(), stdout);
		if (status != B_OK)
			fprintf(stderr, "drivers: %s: %s\n", argv[2], strerror(status));
		return status == B_OK ? 0 : 1;
	}
	if (strcmp(command, "settle") == 0) {
		std::string summary;
		status_t status = Settle(summary);
		fputs(summary.c_str(), stdout);
		return status == B_OK ? 0 : 1;
	}
	if (strcmp(command, "help") == 0 || strcmp(command, "--help") == 0) {
		usage(stdout);
		return 0;
	}

	if (strcmp(command, "use") == 0 && argc >= 4) {
		bool atBoot = false;
		int32 timeout = 20;
		for (int i = 4; i < argc; i++) {
			if (strcmp(argv[i], "--at-boot") == 0)
				atBoot = true;
			else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc)
				timeout = atoi(argv[++i]);
			else {
				usage(stderr);
				return 1;
			}
		}
		if (timeout <= 0)
			timeout = 20;
		return report(UseDriver(argv[2], argv[3], atBoot, timeout, result),
			result);
	}
	if (strcmp(command, "disable") == 0 && argc == 3)
		return report(DisableDevice(argv[2], result), result);
	if ((strcmp(command, "reset") == 0 || strcmp(command, "enable") == 0)
			&& argc == 3)
		return report(ResetDevice(argv[2], result), result);
	if (strcmp(command, "copy") == 0 && argc == 4) {
		if (strcmp(argv[3], "system") != 0
			&& strcmp(argv[3], "non-packaged") != 0
			&& strcmp(argv[3], "user") != 0) {
			usage(stderr);
			return 1;
		}
		return report(SetCopy(argv[2], argv[3], result), result);
	}

	usage(stderr);
	return 1;
}
