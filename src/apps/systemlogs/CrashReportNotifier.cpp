/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 *
 * crash_report_notifier (roadmap F-51): after login, a notification for
 * each kernel crash report crash_collector saved and nobody has seen yet;
 * clicking it opens the report in System logs. The user's launch script
 * starts it (data/launch/user_crash_reports); it quits when it is done.
 *
 * A background server (B_BACKGROUND_APP, never in Deskbar) that runs once
 * per session (B_EXCLUSIVE_LAUNCH). It used to be System logs started with
 * --notify, a normal application that showed in Deskbar for about a minute
 * after every login while it waited for the notification server (found on
 * the maintainer's PC, 2026-11-13). "SystemLogs --notify" still starts it.
 *
 * Driver choice (docs/design/driver-choice.md section 5): it also shows one
 * notification for each device that was switched off because its driver
 * crashed twice ("drivers strike", run by crash_collector at boot);
 * clicking it opens the Control Panel's "Devices and drivers", where
 * "Change driver..." offers "Try again". Shown entries are remembered in
 * ~/config/settings/Renga/driver_strikes_notified ("<location> <since>").
 */


#include <Application.h>
#include <Catalog.h>
#include <Directory.h>
#include <Entry.h>
#include <Node.h>
#include <Notification.h>
#include <OS.h>
#include <Path.h>
#include <Roster.h>
#include <String.h>

#include <stdio.h>
#include <string.h>
#include <syslog.h>

#include <set>
#include <string>

#include <DriverChoice.h>
#include <FindDirectory.h>

#include <crash_report_format.h>

#include "CrashReportCommon.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "SystemLogs"


static const char* kSignature = "application/x-vnd.Renga-SystemLogs";


static int
notify_new_crashes()
{
	// notification_server is a system service; at login it may still be
	// starting.
	for (int32 i = 0; i < 60
			&& !be_roster->IsRunning("application/x-vnd.Haiku-notification_server");
			i++) {
		snooze(500000);
	}

	int32 shown = 0;
	BDirectory directory(CRASH_REPORT_DIRECTORY);
	BEntry entry;
	while (directory.GetNextEntry(&entry) == B_OK) {
		BPath path;
		if (entry.GetPath(&path) != B_OK
			|| strncmp(path.Leaf(), "kernel-", 7) != 0) {
			continue;
		}
		BNode node(&entry);
		int32 isNew = 0;
		if (node.ReadAttr(CRASH_REPORT_NEW_ATTRIBUTE, B_INT32_TYPE, 0, &isNew,
				sizeof(isNew)) != sizeof(isNew) || isNew == 0) {
			continue;
		}

		std::string text;
		read_file(path.Path(), text);
		text = "\n" + text;
		std::string when = report_field(text, "crash time");
		std::string message = report_field(text, "message");

		BNotification notification(B_IMPORTANT_NOTIFICATION);
		notification.SetGroup(B_TRANSLATE_SYSTEM_NAME("System logs"));
		notification.SetTitle(B_TRANSLATE("The system crashed"));
		BString content;
		content.SetToFormat(B_TRANSLATE("The kernel stopped on %s: %s\n"
			"Click to view the crash report."), when.c_str(),
			message.c_str());
		std::string driver = report_field(text, "driver");
		if (!driver.empty()) {
			BString line;
			line.SetToFormat(B_TRANSLATE("\nIt happened in the driver %s."),
				driver.c_str());
			content << line;
		}
		notification.SetContent(content);
		notification.SetMessageID(path.Path());
		notification.SetOnClickApp(kSignature);
		entry_ref ref;
		if (entry.GetRef(&ref) == B_OK)
			notification.SetOnClickFile(&ref);

		status_t status = B_ERROR;
		for (int32 attempt = 0; attempt < 20; attempt++) {
			status = notification.Send(60 * 1000000LL);
			if (status == B_OK)
				break;
			snooze(500000);
		}
		if (status != B_OK) {
			syslog(LOG_ERR, "SystemLogs: could not show the notification for "
				"%s: %s", path.Path(), strerror(status));
			continue;
		}
		node.RemoveAttr(CRASH_REPORT_NEW_ATTRIBUTE);
		syslog(LOG_NOTICE, "SystemLogs: crash report notification shown for "
			"%s", path.Path());
		printf("SystemLogs: notification shown for %s\n", path.Path());
		shown++;
	}
	return 0;
}


static status_t
send_notification(BNotification& notification)
{
	status_t status = B_ERROR;
	for (int32 attempt = 0; attempt < 20; attempt++) {
		status = notification.Send(60 * 1000000LL);
		if (status == B_OK)
			break;
		snooze(500000);
	}
	return status;
}


//!	A notification per device switched off for crashing, once each.
static void
notify_struck_drivers()
{
	DriverChoice::Policy policy;
	if (policy.Load() != B_OK)
		return;

	BPath shownPath;
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &shownPath, true) != B_OK)
		return;
	shownPath.Append("Renga");
	create_directory(shownPath.Path(), 0755);
	shownPath.Append("driver_strikes_notified");
	std::set<std::string> shown;
	if (FILE* file = fopen(shownPath.Path(), "r")) {
		char line[256];
		while (fgets(line, sizeof(line), file) != NULL) {
			line[strcspn(line, "\n")] = '\0';
			shown.insert(line);
		}
		fclose(file);
	}

	for (const DriverChoice::DeviceEntry& entry : policy.Devices()) {
		size_t crashedAt = entry.reason.find(" crashed twice");
		if (entry.state != "disabled" || crashedAt == std::string::npos)
			continue;
		std::string key = std::string(entry.device.location) + " "
			+ entry.since;
		if (shown.count(key) != 0)
			continue;
		std::string driver = entry.reason.substr(0, crashedAt);

		BNotification notification(B_IMPORTANT_NOTIFICATION);
		notification.SetGroup(B_TRANSLATE_SYSTEM_NAME("System logs"));
		notification.SetTitle(B_TRANSLATE("A driver was switched off"));
		BString content;
		content.SetToFormat(B_TRANSLATE("%s crashed the system twice, so it "
			"no longer runs the device at %s.\nClick to try it again or to "
			"choose another driver."), driver.c_str(),
			entry.device.location);
		notification.SetContent(content);
		notification.SetMessageID(key.c_str());
		notification.SetOnClickApp("application/x-vnd.Renga-ControlPanel");
		notification.AddOnClickArg("--page");
		notification.AddOnClickArg("devices");
		status_t status = send_notification(notification);
		if (status != B_OK) {
			syslog(LOG_ERR, "SystemLogs: could not show the driver "
				"notification for %s: %s", key.c_str(), strerror(status));
			continue;
		}
		if (FILE* file = fopen(shownPath.Path(), "a")) {
			fprintf(file, "%s\n", key.c_str());
			fclose(file);
		}
		syslog(LOG_NOTICE, "SystemLogs: driver notification shown for %s "
			"(%s)", entry.device.location, driver.c_str());
		printf("SystemLogs: driver notification shown for %s (%s)\n",
			entry.device.location, driver.c_str());
	}
}


int
main()
{
	openlog("crash_report_notifier", 0, LOG_USER);
	BApplication app(kNotifierSignature);
	int result = notify_new_crashes();
	notify_struck_drivers();
	return result;
}
