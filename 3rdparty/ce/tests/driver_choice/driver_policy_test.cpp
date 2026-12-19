/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	Driver choice (docs/design/driver-choice.md): the policy file's
	interpretation (headers/private/shared/driver_policy.h), which the kernel
	uses to decide which driver may run a device: validation (a file that
	does not validate is ignored as a whole), the most specific rule, the
	three states, the decision with its reasons (chosen, chosen but not
	installed, alternatives, disabled devices, safe mode, the defaults
	table) and per-driver copies.

	Parsed with libroot's parse_driver_settings_string(), the parser the
	kernel's preloaded settings go through.
*/


#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <driver_settings.h>
#include <driver_policy.h>


#define SUITE "driver_policy"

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
	if (!pass)
		sFailures++;
}


//! Parses \a text; the handle is kept for the test's lifetime.
static const driver_settings*
parse(const char* text)
{
	void* handle = parse_driver_settings_string(text);
	if (handle == NULL)
		return NULL;
	return get_driver_settings(handle);
}


static driver_policy_device
pci(unsigned vendor, unsigned product, const char* location = "")
{
	driver_policy_device device;
	memset(&device, 0, sizeof(device));
	device.bus = DRIVER_POLICY_BUS_PCI;
	device.vendor = vendor;
	device.product = product;
	device.interface = -1;
	strlcpy(device.location, location, sizeof(device.location));
	return device;
}


static int
installed_all(const char*, void*)
{
	return 1;
}


static int
installed_none(const char*, void*)
{
	return 0;
}


static void
test_validate()
{
	struct {
		const char*	name;
		const char*	text;
		int			valid;
	} cases[] = {
		{ "empty_policy", "version 1\n", 1 },
		{ "no_version", "device pci 14c3 7922 { state disabled }\n", 0 },
		{ "wrong_version", "version 2\n", 0 },
		{ "unknown_entry", "version 1\nfrobnicate yes\n", 0 },
		{ "bad_state", "version 1\ndevice pci 14c3 7922 { state maybe }\n",
			0 },
		{ "chosen_without_driver",
			"version 1\ndevice pci 14c3 7922 { state chosen }\n", 0 },
		{ "bad_hex", "version 1\ndevice pci 14z3 7922 { state disabled }\n",
			0 },
		{ "bad_bus", "version 1\ndevice isa 14c3 7922 { state disabled }\n",
			0 },
		{ "trailing_words",
			"version 1\ndevice pci 14c3 7922 at 0000:03:00.0 extra "
			"{ state disabled }\n", 0 },
		{ "duplicate_rule",
			"version 1\ndevice pci 14c3 7922 { state disabled }\n"
			"device pci 14c3 7922 { state chosen\n driver mt7921e }\n", 0 },
		{ "same_ids_other_location",
			"version 1\ndevice pci 14c3 7922 { state disabled }\n"
			"device pci 14c3 7922 at 0000:03:00.0 { state chosen\n"
			" driver mt7921e }\n", 1 },
		{ "bad_copy", "version 1\ndriver mt7921e { copy newest }\n", 0 },
		{ "good_copy", "version 1\ndriver mt7921e { copy non-packaged }\n",
			1 },
		{ "usb_interface",
			"version 1\ndevice usb 0bda 8179 interface 1 at 1.2 "
			"{ state disabled }\n", 1 },
		{ "long_location",
			"version 1\ndevice pci 14c3 7922 at "
			"0000:03:00.0-a-very-long-location-name { state disabled }\n",
			0 },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const driver_settings* settings = parse(cases[i].text);
		int valid = driver_policy_validate(settings);
		char name[64];
		snprintf(name, sizeof(name), "validate_%s", cases[i].name);
		report(name, valid == cases[i].valid, "valid %d, want %d", valid,
			cases[i].valid);
	}
	report("validate_no_file", driver_policy_validate(NULL) == 1,
		"no file is Default everywhere");
}


static void
test_lookup()
{
	const driver_settings* settings = parse(
		"version 1\n"
		"device pci 14c3 7922 {\n state chosen\n driver mediatekwifi\n"
		" since \"2026-12-15T10:02:11Z\"\n}\n"
		"device pci 14c3 7922 at 0000:04:00.0 { state disabled }\n"
		"device pci 10ec 8139 1af4 1100 {\n state chosen\n driver rtl8139\n}\n"
		"device usb 0bda 8179 interface 1 { state disabled }\n");
	report("lookup_valid", driver_policy_validate(settings) == 1, "");

	driver_policy_entry entry;
	driver_policy_device card = pci(0x14c3, 0x7922, "0000:03:00.0");
	driver_policy_lookup(settings, &card, &entry);
	report("lookup_ids", entry.state == DRIVER_POLICY_CHOSEN
		&& entry.driver != NULL && strcmp(entry.driver, "mediatekwifi") == 0
		&& entry.since != NULL && entry.specificity == 1,
		"state %d driver %s specificity %d", entry.state,
		entry.driver != NULL ? entry.driver : "-", entry.specificity);

	driver_policy_device twin = pci(0x14c3, 0x7922, "0000:04:00.0");
	driver_policy_lookup(settings, &twin, &entry);
	report("lookup_location_wins", entry.state == DRIVER_POLICY_DISABLED
		&& entry.specificity == 5, "state %d specificity %d", entry.state,
		entry.specificity);

	driver_policy_device unknownLocation = pci(0x14c3, 0x7922);
	driver_policy_lookup(settings, &unknownLocation, &entry);
	report("lookup_no_location", entry.state == DRIVER_POLICY_CHOSEN,
		"a rule with a location does not match an unknown location");

	driver_policy_device nic = pci(0x10ec, 0x8139);
	driver_policy_lookup(settings, &nic, &entry);
	report("lookup_subsystem_needed", entry.state == DRIVER_POLICY_DEFAULT,
		"a subsystem rule needs the device's subsystem IDs: state %d",
		entry.state);
	nic.has_subsystem = 1;
	nic.subvendor = 0x1af4;
	nic.subdevice = 0x1100;
	driver_policy_lookup(settings, &nic, &entry);
	report("lookup_subsystem", entry.state == DRIVER_POLICY_CHOSEN
		&& entry.specificity == 3, "state %d specificity %d", entry.state,
		entry.specificity);

	driver_policy_device usb;
	memset(&usb, 0, sizeof(usb));
	usb.bus = DRIVER_POLICY_BUS_USB;
	usb.vendor = 0x0bda;
	usb.product = 0x8179;
	usb.interface = 0;
	driver_policy_lookup(settings, &usb, &entry);
	report("lookup_usb_other_interface", entry.state == DRIVER_POLICY_DEFAULT,
		"interface 0 is not the disabled interface 1");
	usb.interface = 1;
	driver_policy_lookup(settings, &usb, &entry);
	report("lookup_usb_interface", entry.state == DRIVER_POLICY_DISABLED, "");

	driver_policy_device other = pci(0x8086, 0x100e);
	driver_policy_lookup(settings, &other, &entry);
	report("lookup_default", entry.state == DRIVER_POLICY_DEFAULT
		&& entry.specificity == 0, "");
}


static void
test_allows()
{
	const driver_settings* settings = parse(
		"version 1\n"
		"device pci 14c3 7922 { state chosen\n driver mediatekwifi }\n"
		"device pci 1234 11e8 { state disabled }\n");
	driver_policy_device mt = pci(0x14c3, 0x7922);
	driver_policy_device edu = pci(0x1234, 0x11e8);
	driver_policy_device mt7961 = pci(0x14c3, 0x7961);
	driver_policy_reason reason;

	int allowed = driver_policy_allows(settings, "mediatekwifi", 1, 0, &mt,
		installed_all, NULL, NULL, 0, 0, &reason);
	report("allows_chosen", allowed && reason == DRIVER_POLICY_REASON_CHOSEN,
		"%d %s", allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "mt7921e", 0, 0, &mt,
		installed_all, NULL, NULL, 0, 0, &reason);
	report("refuses_default_when_other_chosen",
		!allowed && reason == DRIVER_POLICY_REASON_NOT_CHOSEN, "%d %s",
		allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "mt7921e", 0, 0, &mt,
		installed_none, NULL, NULL, 0, 0, &reason);
	report("chosen_missing_is_default",
		allowed && reason == DRIVER_POLICY_REASON_CHOSEN_MISSING, "%d %s",
		allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "mediatekwifi", 1, 0, &mt7961,
		installed_all, NULL, NULL, 0, 0, &reason);
	report("refuses_unchosen_alternative",
		!allowed && reason == DRIVER_POLICY_REASON_ALTERNATIVE, "%d %s",
		allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "mt7921e", 0, 0, &mt7961,
		installed_all, NULL, NULL, 0, 0, &reason);
	report("allows_default", allowed && reason == DRIVER_POLICY_REASON_DEFAULT,
		"%d %s", allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "lkpi_pcitest", 0, 0, &edu,
		installed_all, NULL, NULL, 0, 0, &reason);
	report("refuses_disabled",
		!allowed && reason == DRIVER_POLICY_REASON_DISABLED, "%d %s",
		allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "mt7921e", 0, 0, &mt7961,
		installed_all, NULL, NULL, 1, 0, &reason);
	report("safemode_native_only",
		!allowed && reason == DRIVER_POLICY_REASON_NOT_NATIVE, "%d %s",
		allowed, driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "ipro1000", 0, 1, &mt7961,
		installed_all, NULL, NULL, 1, 0, &reason);
	report("safemode_native_allowed", allowed, "%d %s", allowed,
		driver_policy_reason_name(reason));

	allowed = driver_policy_allows(settings, "mt7921e", 0, 0, &mt,
		installed_all, NULL, NULL, 0, 1, &reason);
	report("safemode_default_drivers",
		allowed && reason == DRIVER_POLICY_REASON_DEFAULT,
		"the policy is ignored: %d %s", allowed,
		driver_policy_reason_name(reason));
	allowed = driver_policy_allows(settings, "lkpi_pcitest", 0, 0, &edu,
		installed_all, NULL, NULL, 0, 1, &reason);
	report("safemode_default_drivers_disabled", allowed,
		"a disabled device runs its default: %d", allowed);

	driver_policy_device nic = pci(0x10ec, 0x8139);
	allowed = driver_policy_allows(NULL, "rtl8139", 0, 0, &nic,
		installed_all, NULL, "rtl81xx", 0, 0, &reason);
	report("defaults_table_refuses",
		!allowed && reason == DRIVER_POLICY_REASON_NOT_DEFAULT_TABLE,
		"%d %s", allowed, driver_policy_reason_name(reason));
	allowed = driver_policy_allows(NULL, "rtl81xx", 0, 0, &nic,
		installed_all, NULL, "rtl81xx", 0, 0, &reason);
	report("defaults_table_allows", allowed, "%d", allowed);
}


static void
test_copy()
{
	const driver_settings* settings = parse(
		"version 1\n"
		"driver mt7921e { copy non-packaged }\n"
		"driver edu_native { copy user }\n"
		"driver lkpi_pcitest { }\n");
	report("copy_non_packaged", driver_policy_copy_of(settings, "mt7921e")
		== DRIVER_POLICY_COPY_NON_PACKAGED, "");
	report("copy_user", driver_policy_copy_of(settings, "edu_native")
		== DRIVER_POLICY_COPY_USER, "");
	report("copy_default_system",
		driver_policy_copy_of(settings, "lkpi_pcitest")
			== DRIVER_POLICY_COPY_SYSTEM
		&& driver_policy_copy_of(settings, "hda") == DRIVER_POLICY_COPY_SYSTEM
		&& driver_policy_copy_of(NULL, "mt7921e") == DRIVER_POLICY_COPY_SYSTEM,
		"no line or no file: the system's copy");
}


static void
test_defaults_table()
{
	const driver_settings* table = parse(
		"device pci 10ec 8139 { driver rtl81xx }\n"
		"device pci 10ec 8139 1af4 1100 { driver rtl8139 }\n"
		"device pci 1234 11e8\n");
	driver_policy_device nic = pci(0x10ec, 0x8139);
	const char* driver = driver_policy_default_for(table, &nic);
	report("defaults_ids", driver != NULL && strcmp(driver, "rtl81xx") == 0,
		"%s", driver != NULL ? driver : "-");
	nic.has_subsystem = 1;
	nic.subvendor = 0x1af4;
	nic.subdevice = 0x1100;
	driver = driver_policy_default_for(table, &nic);
	report("defaults_subsystem",
		driver != NULL && strcmp(driver, "rtl8139") == 0, "%s",
		driver != NULL ? driver : "-");
	driver_policy_device edu = pci(0x1234, 0x11e8);
	report("defaults_line_without_driver",
		driver_policy_default_for(table, &edu) == NULL, "");
	report("defaults_no_table", driver_policy_default_for(NULL, &edu) == NULL,
		"");
}


int
main()
{
	test_validate();
	test_lookup();
	test_allows();
	test_copy();
	test_defaults_table();
	printf("CE-SUITE %s %s\n", SUITE, sFailures == 0 ? "PASS" : "FAIL");
	return sFailures == 0 ? 0 : 1;
}
