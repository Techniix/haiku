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
	  driver_choice_ui.screenshots     the page and the "Change driver"
	                                   sheet are saved by the harness
	  driver_choice_ui.ifconfig_driver ifconfig names fbsd_wlantest's
	                                   driver line (design section 6)

	The test drives the page through the window's test messages
	(DriversPage.h), which run the same code as the buttons.
*/


#include <Application.h>
#include <Messenger.h>
#include <OS.h>
#include <Roster.h>
#include <String.h>

#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <string>


#define SUITE "driver_choice_ui"

static const char* kApp = "/boot/system/apps/ControlPanel";
static const char* kSignature = "application/x-vnd.Renga-ControlPanel";
static const uint32 kMsgShowPage = 'cpPg';
static const uint32 kMsgDriverRows = 'cpDl';
static const uint32 kMsgDriverAction = 'cpDa';
static const char* kSlot = "0000:00:1e.0";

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


/*!	ifconfig's "Driver:" line, with the harness's fbsd_wlantest (slot 07.0),
	which attaches once wlan_reload_test (an earlier phase) enabled it. If
	it is not a configured interface now it is added for the check and
	deleted again.
*/
static void
test_ifconfig()
{
	static const char* kInterface = "/dev/net/fbsd_wlantest/0";
	struct stat st;
	if (stat(kInterface, &st) != 0) {
		report("ifconfig_driver", false, "no %s (wlan_reload_test enables "
			"it; was it selected?)", kInterface);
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


int
main()
{
	BApplication app("application/x-vnd.Renga-driver-choice-ui-test");
	printf("CE-SUITE %s START\n", SUITE);
	test_ifconfig();
	if (access(kApp, X_OK) != 0) {
		printf("CE-INFO no %s on this image, nothing to test\n", kApp);
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	team_id team = -1;
	be_roster->Launch(kSignature, (BMessage*)NULL, &team);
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

	set_value(messenger, "showAllDevices", 1);
	snooze(500000);
	int32 all = rows(messenger, NULL);
	report("show_all", all > shown, "%" B_PRId32 " rows with all devices, %"
		B_PRId32 " without", all, shown);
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
	screenshot("driver_choice_disabled");

	status = action(messenger, "use", "edu_native", &text);
	rows(messenger, &row);
	report("use", status == B_OK && row.FindFirst("\tedu_native\t") >= 0
			&& row.EndsWith("\tgreen"),
		"status %s (%s); slot 1e: \"%s\"", strerror(status), text.String(),
		row.String());

	status = action(messenger, "sheet", "", NULL);
	snooze(800000);
	report("sheet", status == B_OK, "\"Change driver\" for slot 1e: %s",
		strerror(status));
	screenshot("driver_choice_sheet");

	messenger.SendMessage(B_QUIT_REQUESTED);
	snooze(500000);
	if (team >= 0)
		kill(team, SIGKILL);

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
