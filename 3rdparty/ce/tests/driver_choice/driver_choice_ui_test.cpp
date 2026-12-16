/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	Driver choice, the page (docs/design/driver-choice.md section 6): the
	Control Panel's "Devices and drivers" with the harness's devices.

	  driver_choice_ui.rows            slot 1e (QEMU edu) shows edu_native,
	                                   "Chosen by you", a green light
	  driver_choice_ui.controls        the list, "Show all devices",
	                                   "Change driver...", the history box
	  driver_choice_ui.show_all        "Show all devices" shows more rows
	  driver_choice_ui.disable         the page's "Disable this device" path:
	                                   slot 1e grey, "Disabled", no driver
	  driver_choice_ui.use             "Use this driver" with edu_native:
	                                   back to green
	  driver_choice_ui.screenshots     the page, slot 1e disabled, slot 1e
	                                   switched off after the strikes, and
	                                   the "Change driver" sheet with "Try
	                                   again" (the notification is checked
	                                   by the notifier's output, not seen
	                                   in a screenshot)
	  driver_choice_ui.strike_notify   two crash strikes switch slot 1e off;
	                                   crash_report_notifier shows one
	                                   notification for it, a second run
	                                   none
	  driver_choice_ui.strike_row      the page: slot 1e grey, "crashed
	                                   twice"
	  driver_choice_ui.try_again       its "Change driver" sheet picks
	                                   edu_native and says "Try again";
	                                   trying again restores it
	  driver_choice_ui.ifconfig_driver ifconfig names fbsd_wlantest's
	                                   driver line (design section 6)
	  driver_choice_ui.vendor_short    "Intel Corporation" -> "Intel",
	                                   "[AMD/ATI]" -> "AMD/ATI", ... (M-15)
	  driver_choice_ui.id_names        libdriverchoice's names from the
	                                   installed pci.ids and usb.ids;
	                                   unknown ids give ""
	  driver_choice_ui.row_names       "Show all devices": the harness's
	                                   Intel chipset rows carry the ID
	                                   database's name, not the class
	  driver_choice_ui.details         selecting slot 1e fills the details
	                                   line: name, class, id, location,
	                                   driver and the whole reason
	  driver_choice_ui.sheet_reason    the "Change driver" sheet says what
	                                   runs the device now and why
	  driver_choice_ui.scaled          the page at 18 and 24 points (150
	                                   and 200 %): the rows, slot 1e
	                                   selected, its details line; a
	                                   screenshot of each (20 points is
	                                   largefont's control_panel_devices)

	The test drives the page through the window's test messages
	(DriversPage.h), which run the same code as the buttons.
*/


#include <Application.h>
#include <Font.h>
#include <Menu.h>
#include <Messenger.h>
#include <OS.h>
#include <Roster.h>
#include <String.h>
#include <StringList.h>

#include <dirent.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <string>

#include <DriverChoice.h>


#define SUITE "driver_choice_ui"

static const char* kApp = "/boot/system/apps/ControlPanel";
static const char* kSignature = "application/x-vnd.Renga-ControlPanel";
static const uint32 kMsgShowPage = 'cpPg';
static const uint32 kMsgDriverRows = 'cpDl';
static const uint32 kMsgDriverAction = 'cpDa';
static const char* kSlot = "0000:00:1e.0";

extern void _set_system_font_(const char* which, font_family family,
	font_style style, float size);

static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[1024];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	for (char* c = detail; *c != '\0'; c++) {
		if (*c == '\n' || *c == '\t')
			*c = ' ';
	}
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static void
screenshot(const char* name)
{
	printf("CE-HOST screenshot %s\n", name);
	fflush(stdout);
	snooze(1500000);
}


static bool
has_view(BMessenger& app, const char* view)
{
	BMessage request(B_GET_PROPERTY);
	request.AddSpecifier("Frame");
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", (int32)0);
	BMessage reply;
	BRect frame;
	return app.SendMessage(&request, &reply, 2000000, 2000000) == B_OK
		&& reply.FindRect("result", &frame) == B_OK;
}


static bool
set_value(BMessenger& app, const char* view, int32 value)
{
	BMessage request(B_SET_PROPERTY);
	request.AddSpecifier("Value");
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", (int32)0);
	request.AddInt32("data", value);
	BMessage reply;
	return app.SendMessage(&request, &reply, 2000000, 2000000) == B_OK;
}


//! The page's rows; \a slotRow gets slot 1e's ("location\tdevice\t...").
static int32
rows(BMessenger& app, BString* slotRow)
{
	BMessage request(kMsgDriverRows);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 5000000, 5000000) != B_OK)
		return -1;
	int32 count = 0;
	const char* row;
	if (slotRow != NULL)
		*slotRow = "";
	for (; reply.FindString("row", count, &row) == B_OK; count++) {
		if (slotRow != NULL && strncmp(row, kSlot, strlen(kSlot)) == 0)
			*slotRow = row;
	}
	return count;
}


/*!	The page's shown rows' device names and the classes behind them, and
	its details line.
*/
static BString
names(BMessenger& app, BStringList* names, BStringList* classes)
{
	BMessage request(kMsgDriverRows);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 5000000, 5000000) != B_OK)
		return "";
	const char* row;
	for (int32 i = 0; reply.FindString("row", i, &row) == B_OK; i++) {
		BString name(row);
		int32 tab = name.FindFirst('\t');
		name.Remove(0, tab + 1);
		name.Truncate(name.FindFirst('\t'));
		names->Add(name);
		classes->Add(reply.GetString("class", i, ""));
	}
	return reply.GetString("details", "");
}


//! The page's history box: whether it is shown, and its text.
static bool
history(BMessenger& app, BString* text)
{
	BMessage request(kMsgDriverRows);
	BMessage reply;
	*text = "";
	if (app.SendMessage(&request, &reply, 5000000, 5000000) != B_OK)
		return false;
	*text = reply.GetString("history", "");
	return reply.GetBool("history_shown", false);
}


static status_t
action(BMessenger& app, const char* what, const char* driver, BString* text)
{
	BMessage request(kMsgDriverAction);
	request.AddString("location", kSlot);
	request.AddString("action", what);
	request.AddString("driver", driver);
	BMessage reply;
	status_t status = app.SendMessage(&request, &reply, 60000000, 60000000);
	if (status != B_OK)
		return status;
	if (text != NULL)
		*text = reply.GetString("message", "");
	return reply.GetInt32("status", B_ERROR);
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


//! A made-up kernel crash report blaming edu_native's init hook.
static std::string
write_report(const char* name, long when, long uptime)
{
	std::string path = std::string("/tmp/driver_choice_ui_") + name + ".txt";
	FILE* file = fopen(path.c_str(), "w");
	if (file == NULL)
		return path;
	fprintf(file, "Renga kernel crash report\n\n"
		"==== Renga crash report begin ====\nformat: 1\nreason: panic\n"
		"message: driver choice UI test\ntime: %ld\n"
		"uptime_us: %ld, cpu_count: 1, debugger_cpu: 0\n"
		"driver: /boot/system/non-packaged/add-ons/kernel/drivers/bin/"
			"edu_native (init_driver)\n"
		"--- cpu 0: thread 1 \"test\"\n"
		" 0 ffffffff80000000 (+  16) ffffffff80000010   <kernel_x86_64> "
			"panic + 0x10\n"
		"--- loaded kernel images\n==== Renga crash report end ====\n",
		when, uptime);
	fclose(file);
	return path;
}


static BString
label_of(BMessenger& app, const char* window, const char* view,
	const char* property = "Label")
{
	BMessage request(B_GET_PROPERTY);
	if (strcmp(property, "Text") == 0) {
		// a text view gives its text for a range only (a direct
		// specifier gives its length)
		BMessage range(B_RANGE_SPECIFIER);
		range.AddString("property", "Text");
		range.AddInt32("index", 0);
		range.AddInt32("range", 4096);
		request.AddSpecifier(&range);
	} else
		request.AddSpecifier(property);
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", window);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 2000000, 2000000) != B_OK)
		return "";
	return reply.GetString("result", "");
}


/*!	Crash strikes (design 5) from the user's side: the notification after
	login (crash_report_notifier, run here directly) and "Try again".
*/
static void
test_strike(BMessenger& messenger)
{
	static const char* kStrikes = "/boot/system/var/driver_policy/strikes";
	static const char* kNotifier = "/boot/system/servers/crash_report_notifier";
	// edu_native must run slot 1e for the strikes to find the device
	if (DIR* dir = opendir("/dev/misc")) {
		while (readdir(dir) != NULL)
			;
		closedir(dir);
	}
	unlink(kStrikes);
	long now = (long)time(NULL);
	std::string first = write_report("first", now - 200, 2000);
	std::string second = write_report("second", now - 100, 3000);
	std::string output;
	run_command(("drivers strike " + first + " 2>&1").c_str(), &output);
	run_command(("drivers strike " + second + " 2>&1").c_str(), &output);

	std::string shown, again;
	run_command((std::string(kNotifier) + " 2>&1").c_str(), &shown);
	screenshot("driver_choice_struck");
	run_command((std::string(kNotifier) + " 2>&1").c_str(), &again);
	const char* line = "driver notification shown for 0000:00:1e.0 "
		"(edu_native)";
	report("strike_notify", shown.find(line) != std::string::npos
			&& again.find(line) == std::string::npos,
		"strikes: %s; first run: %s; second run: %s", output.c_str(),
		shown.find(line) != std::string::npos ? "shown" : shown.c_str(),
		again.find(line) == std::string::npos ? "nothing" : "shown again");

	BString row;
	rows(messenger, &row);
	report("strike_row", row.EndsWith("\tgrey")
			&& row.FindFirst("edu_native crashed twice") >= 0,
		"slot 1e: \"%s\"", row.String());

	status_t status = action(messenger, "sheet", "", NULL);
	snooze(800000);
	BString label = label_of(messenger, "Change driver", "useDriver");
	BString reason = label_of(messenger, "Change driver", "sheetReason",
		"Text");
	screenshot("driver_choice_sheet");
	report("sheet_reason", reason.StartsWith("Now: no driver.")
			&& reason.FindFirst("edu_native crashed twice") >= 0,
		"\"%s\"", reason.String());
	BString text;
	status_t used = action(messenger, "use", "edu_native", &text);
	rows(messenger, &row);
	report("try_again", status == B_OK && label == "Try again"
			&& used == B_OK && row.EndsWith("\tgreen"),
		"sheet %s, button \"%s\"; try again: %s (%s); slot 1e: \"%s\"",
		strerror(status), label.String(), strerror(used), text.String(),
		row.String());

	unlink(kStrikes);
	unlink(first.c_str());
	unlink(second.c_str());
}


/*!	ifconfig's "Driver:" line, with the harness's fbsd_wlantest (slot 07.0).
	It attaches only once its enable file exists: wlan_reload_test (an
	earlier phase) makes it; without that test in the run this test makes
	it (the wlan tests have run by now). If it is not a configured interface
	now it is added for the check and deleted again.
*/
static void
test_ifconfig()
{
	static const char* kInterface = "/dev/net/fbsd_wlantest/0";
	static const char* kEnable
		= "/boot/system/non-packaged/data/ce-harness/fbsd_wlantest";
	static const char* kDrivers[] = {
		"/boot/system/non-packaged/add-ons/kernel/drivers/bin/fbsd_wlantest",
		"/boot/system/add-ons/kernel/drivers/bin/fbsd_wlantest"
	};
	struct stat st;
	if (stat(kInterface, &st) != 0 && stat(kEnable, &st) != 0) {
		if (FILE* enable = fopen(kEnable, "w"))
			fclose(enable);
		for (size_t i = 0; i < sizeof(kDrivers) / sizeof(kDrivers[0]); i++)
			utimes(kDrivers[i], NULL);
			// the devfs reloads a touched driver, which then attaches
	}
	bool published = false;
	for (int i = 0; i < 100 && !published; i++) {
		published = stat(kInterface, &st) == 0;
		if (!published)
			snooze(200000);
	}
	if (!published) {
		report("ifconfig_driver", false, "no %s", kInterface);
		return;
	}
	std::string output;
	int status = run_command("ifconfig /dev/net/fbsd_wlantest/0 2>&1",
		&output);
	bool added = false;
	if (status != 0 || output.find("Interface not found") != std::string::npos) {
		added = run_command("ifconfig /dev/net/fbsd_wlantest/0 up 2>&1") == 0;
		output = "";
		status = run_command("ifconfig /dev/net/fbsd_wlantest/0 2>&1",
			&output);
	}
	if (added)
		run_command("ifconfig --delete /dev/net/fbsd_wlantest/0 2>&1");

	const char* want = "\tDriver: fbsd_wlantest (native system), default, "
		"PCI 0000:00:07.0\n";
	size_t line = output.find("\tDriver:");
	std::string got = line == std::string::npos ? std::string("(none)")
		: output.substr(line + 1, output.find('\n', line) - line - 1);
	report("ifconfig_driver", status == 0
			&& output.find(want) != std::string::npos,
		"list exit %d%s; %s", status, added ? " (added for the check)" : "",
		got.c_str());
}


/*!	libdriverchoice's ID database names (M-15 item 1), from the files the
	Haiku package installs in /boot/system/data/ids.
*/
static void
test_id_names()
{
	struct { const char* full; const char* expected; } kVendors[] = {
		{ "Intel Corporation", "Intel" },
		{ "Red Hat, Inc.", "Red Hat" },
		{ "Advanced Micro Devices, Inc. [AMD/ATI]", "AMD/ATI" },
		{ "Realtek Semiconductor Co., Ltd.", "Realtek Semiconductor" },
		{ "Broadcom Inc. and subsidiaries", "Broadcom" },
		{ "NVIDIA Corporation", "NVIDIA" },
		{ "VMware", "VMware" },
	};
	BString wrong;
	for (size_t i = 0; i < sizeof(kVendors) / sizeof(kVendors[0]); i++) {
		std::string got = DriverChoice::ShortVendorName(kVendors[i].full);
		if (got != kVendors[i].expected) {
			wrong << "\"" << kVendors[i].full << "\" -> \"" << got.c_str()
				<< "\"; ";
		}
	}
	report("vendor_short", wrong.IsEmpty(), "%s",
		wrong.IsEmpty() ? "7 names" : wrong.String());

	std::string e1000 = DriverChoice::DeviceName("pci", 0x8086, 0x100e);
	std::string virtio = DriverChoice::DeviceName("pci", 0x1af4, 0x1000);
	std::string usbVendor = DriverChoice::VendorName("usb", 0x046d);
	std::string unknown = DriverChoice::DeviceName("pci", 0x8086, 0xfffe);
	std::string noVendor = DriverChoice::VendorName("pci", 0x1234);
	std::string noBus = DriverChoice::DeviceName("isa", 0x8086, 0x100e);
	report("id_names", e1000 == "Intel 82540EM Gigabit Ethernet Controller"
			&& virtio == "Red Hat Virtio network device"
			&& usbVendor == "Logitech" && unknown.empty() && noVendor.empty()
			&& noBus.empty(),
		"8086:100e \"%s\", 1af4:1000 \"%s\", usb 046d \"%s\", "
		"8086:fffe \"%s\", 1234 \"%s\", isa \"%s\"", e1000.c_str(),
		virtio.c_str(), usbVendor.c_str(), unknown.c_str(),
		noVendor.c_str(), noBus.c_str());
}


//! Starts Control Panel and shows "Devices and drivers".
static BMessenger
launch_page(team_id* team)
{
	*team = -1;
	be_roster->Launch(kSignature, (BMessage*)NULL, team);
	BMessenger messenger;
	for (int i = 0; i < 100 && !messenger.IsValid(); i++) {
		snooze(100000);
		messenger = BMessenger(kSignature);
	}
	snooze(2000000);

	BMessage show(kMsgShowPage);
	show.AddString("id", "devices");
	BMessage reply;
	messenger.SendMessage(&show, &reply, 5000000, 5000000);
	snooze(800000);
	return messenger;
}


static void
quit_page(BMessenger& messenger, team_id team)
{
	messenger.SendMessage(B_QUIT_REQUESTED);
	snooze(500000);
	if (team >= 0)
		kill(team, SIGKILL);
	snooze(300000);
}


/*!	The page at 150 and 200 % (M-15 item 1): Control Panel reads the
	system font at start, so it is started again for each size. The fonts
	are put back afterwards.
*/
static void
test_scaled()
{
	font_family plainFamily, boldFamily;
	font_style plainStyle, boldStyle;
	be_plain_font->GetFamilyAndStyle(&plainFamily, &plainStyle);
	be_bold_font->GetFamilyAndStyle(&boldFamily, &boldStyle);
	float plainSize = be_plain_font->Size();
	float boldSize = be_bold_font->Size();
	menu_info menu;
	get_menu_info(&menu);
	menu_info savedMenu = menu;

	struct { float size; const char* percent; } kSizes[] = {
		{ 18.0f, "150" }, { 24.0f, "200" }
	};
	BString result;
	bool pass = true;
	for (size_t i = 0; i < sizeof(kSizes) / sizeof(kSizes[0]); i++) {
		_set_system_font_("plain", plainFamily, plainStyle, kSizes[i].size);
		_set_system_font_("bold", boldFamily, boldStyle, kSizes[i].size);
		menu.font_size = kSizes[i].size;
		set_menu_info(&menu);
		snooze(1000000);

		team_id team;
		BMessenger messenger = launch_page(&team);
		int32 shown = rows(messenger, NULL);
		status_t selected = action(messenger, "select", "", NULL);
		snooze(300000);
		BStringList ignored, ignoredClasses;
		BString details = names(messenger, &ignored, &ignoredClasses);
		BString name("driver_choice_details_");
		name << kSizes[i].percent;
		screenshot(name.String());
		quit_page(messenger, team);

		bool ok = shown > 0 && selected == B_OK
			&& details.FindFirst(kSlot) >= 0;
		pass = pass && ok;
		result << kSizes[i].percent << " %: " << shown << " rows, select "
			<< strerror(selected) << ", details " << (ok ? "shown" : "\"")
			<< (ok ? "" : details.String()) << (ok ? "" : "\"") << "; ";
	}
	_set_system_font_("plain", plainFamily, plainStyle, plainSize);
	_set_system_font_("bold", boldFamily, boldStyle, boldSize);
	set_menu_info(&savedMenu);
	snooze(1000000);
	report("scaled", pass, "%s", result.String());
}


int
main()
{
	BApplication app("application/x-vnd.Renga-driver-choice-ui-test");
	printf("CE-SUITE %s START\n", SUITE);
	test_ifconfig();
	test_id_names();
	if (access(kApp, X_OK) != 0) {
		printf("CE-INFO no %s on this image, nothing to test\n", kApp);
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	team_id team;
	BMessenger messenger = launch_page(&team);

	report("controls", has_view(messenger, "deviceList")
			&& has_view(messenger, "showAllDevices")
			&& has_view(messenger, "changeDriver")
			&& has_view(messenger, "showHistory")
			&& has_view(messenger, "devicesSummary"),
		"list, show all, change driver, history, summary");

	BString row;
	int32 shown = rows(messenger, &row);
	report("rows", shown > 0 && row.FindFirst("\tedu_native\t") >= 0
			&& row.FindFirst("Chosen by you") >= 0 && row.EndsWith("\tgreen"),
		"%" B_PRId32 " rows; slot 1e: \"%s\"", shown, row.String());
	screenshot("driver_choice_page");

	// the details line: what the columns may cut short
	{
		BStringList ignored, ignoredClasses;
		BString before = names(messenger, &ignored, &ignoredClasses);
		status_t selected = action(messenger, "select", "", NULL);
		snooze(300000);
		BString details = names(messenger, &ignored, &ignoredClasses);
		report("details", selected == B_OK
				&& before.FindFirst("Select a device") >= 0
				&& details.FindFirst(kSlot) >= 0
				&& details.FindFirst("1234:11e8") >= 0
				&& details.FindFirst("edu_native") >= 0
				&& details.FindFirst("Chosen by you") >= 0,
			"select %s; before \"%s\"; after \"%s\"", strerror(selected),
			before.String(), details.String());
		screenshot("driver_choice_details");
	}

	set_value(messenger, "showAllDevices", 1);
	snooze(500000);
	int32 all = rows(messenger, NULL);
	report("show_all", all > shown, "%" B_PRId32 " rows with all devices, %"
		B_PRId32 " without", all, shown);

	// every QEMU machine has Intel chipset devices (440FX or Q35)
	BStringList rowNames, rowClasses;
	names(messenger, &rowNames, &rowClasses);
	int32 named = 0, intel = 0;
	BString sample;
	for (int32 i = 0; i < rowNames.CountStrings(); i++) {
		if (rowNames.StringAt(i) != rowClasses.StringAt(i))
			named++;
		if (rowNames.StringAt(i).StartsWith("Intel ")
			&& rowNames.StringAt(i).FindFirst("Corporation") < 0) {
			intel++;
			if (sample.IsEmpty())
				sample = rowNames.StringAt(i);
		}
	}
	report("row_names", named > 0 && intel > 0, "%" B_PRId32 " of %" B_PRId32
		" rows named from the database, %" B_PRId32 " Intel (\"%s\")",
		named, rowNames.CountStrings(), intel, sample.String());
	screenshot("driver_choice_names");
	set_value(messenger, "showAllDevices", 0);
	set_value(messenger, "showHistory", 1);
	snooze(500000);

	BString text;
	status_t status = action(messenger, "disable", "", &text);
	rows(messenger, &row);
	report("disable", status == B_OK && row.EndsWith("\tgrey")
			&& row.FindFirst("Disabled") >= 0
			&& row.FindFirst("\tedu_native\t") < 0,
		"status %s (%s); slot 1e: \"%s\"", strerror(status), text.String(),
		row.String());
	BString historyText;
	bool historyShown = history(messenger, &historyText);
	BString firstLine = historyText;
	if (firstLine.FindFirst('\n') >= 0)
		firstLine.Truncate(firstLine.FindFirst('\n'));
	report("history_box", historyShown
			&& historyText.FindFirst(kSlot) >= 0,
		"shown %s; newest line: \"%s\"", historyShown ? "yes" : "no",
		firstLine.String());
	screenshot("driver_choice_disabled");

	status = action(messenger, "use", "edu_native", &text);
	rows(messenger, &row);
	report("use", status == B_OK && row.FindFirst("\tedu_native\t") >= 0
			&& row.EndsWith("\tgreen"),
		"status %s (%s); slot 1e: \"%s\"", strerror(status), text.String(),
		row.String());

	test_strike(messenger);
	quit_page(messenger, team);

	test_scaled();

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
