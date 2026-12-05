/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */


#include "WaylandSwitch.h"

#include <stdio.h>
#include <string.h>

#include <Alert.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <Directory.h>
#include <File.h>
#include <FindDirectory.h>
#include <Messenger.h>
#include <OS.h>
#include <Path.h>
#include <Roster.h>
#include <String.h>
#include <driver_settings.h>

#include <LaunchRoster.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Wayland switch"


static const char* kCompositorSignature
	= "application/x-vnd.Renga-WaylandCompositor";


static status_t
settings_path(BPath& path, bool create)
{
	status_t status = find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	if (status != B_OK)
		return status;
	path.Append("Renga");
	if (create)
		create_directory(path.Path(), 0755);
	return path.Append("wayland");
}


bool
wayland_compositor_enabled()
{
	BPath path;
	if (settings_path(path, false) != B_OK)
		return true;
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return true;
	bool disabled = get_driver_boolean_parameter(handle, "disabled", false,
		true);
	unload_driver_settings(handle);
	return !disabled;
}


bool
wayland_compositor_running()
{
	return be_roster->IsRunning(kCompositorSignature);
}


bool
xwayland_enabled()
{
	BPath path;
	if (settings_path(path, false) != B_OK)
		return false;
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return false;
	bool enabled = get_driver_boolean_parameter(handle, "xwayland", false,
		true);
	unload_driver_settings(handle);
	return enabled;
}


/*!	The user's own "xwayland" choice: 1 on, 0 off, -1 none in the file
	(the default applies)
*/
static int
xwayland_choice()
{
	BPath path;
	if (settings_path(path, false) != B_OK)
		return -1;
	void* handle = load_driver_settings(path.Path());
	if (handle == NULL)
		return -1;
	int choice = -1;
	if (get_driver_parameter(handle, "xwayland", NULL, "") != NULL) {
		// in the file, with a value or bare (bare is on)
		choice = get_driver_boolean_parameter(handle, "xwayland", false, true)
			? 1 : 0;
	}
	unload_driver_settings(handle);
	return choice;
}


/*!	Writes both settings: the compositor's ("disabled", read by its
	launch job at login, data/launch/user_wayland) and, batch 18 (R12),
	"xwayland" (read by the compositor when it starts, and by
	SetupEnvironment and the linux command for DISPLAY). The xwayland line
	is written only for a choice the user made (\a xwayland 0 or 1), and
	kept when it is in the file already; with none (-1) the default
	applies, also when it changes (review of #132).
*/
static status_t
write_settings(bool compositor, int xwayland)
{
	BPath path;
	status_t status = settings_path(path, true);
	if (status != B_OK)
		return status;
	BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	status = file.InitCheck();
	if (status != B_OK)
		return status;
	BString text("# Renga: the Wayland compositor (Screen preferences)\n");
	if (!compositor)
		text << "disabled true\n";
	if (xwayland >= 0)
		text << (xwayland != 0 ? "xwayland true\n" : "xwayland false\n");
	ssize_t written = file.Write(text.String(), text.Length());
	if (written < 0)
		return (status_t)written;
	return written == text.Length() ? B_OK : B_IO_ERROR;
}


status_t
set_xwayland_enabled(bool enabled)
{
	return write_settings(wayland_compositor_enabled(), enabled ? 1 : 0);
}


status_t
set_wayland_compositor_enabled(bool enabled)
{
	status_t status = write_settings(enabled, xwayland_choice());
	if (status != B_OK)
		return status;

	// Now: through the launch daemon, so that it neither restarts a
	// stopped service nor runs a second one.
	BLaunchRoster roster;
	if (enabled) {
		if (wayland_compositor_running())
			return B_OK;
		status = roster.Start(kCompositorSignature);
		if (status != B_OK)
			status = be_roster->Launch(kCompositorSignature);
	} else {
		status = roster.Stop(kCompositorSignature);
		if (status != B_OK && wayland_compositor_running()) {
			status = BMessenger(kCompositorSignature)
				.SendMessage(B_QUIT_REQUESTED);
		}
	}
	return status;
}


/*!	The "Run X11 programs" check box changed: saves it; when that fails
	(review of #132), the box goes back and an alert says why.
*/
void
xwayland_check_box_changed(BCheckBox* box)
{
	bool enabled = box->Value() == B_CONTROL_ON;
	status_t status = set_xwayland_enabled(enabled);
	if (status == B_OK)
		return;
	box->SetValue(enabled ? B_CONTROL_OFF : B_CONTROL_ON);
	BString text(B_TRANSLATE("The setting for X11 programs could not be "
		"saved: %reason%"));
	text.ReplaceFirst("%reason%", strerror(status));
	BAlert* alert = new BAlert(B_TRANSLATE("Screen"), text.String(),
		B_TRANSLATE("OK"), NULL, NULL, B_WIDTH_AS_USUAL, B_STOP_ALERT);
	alert->SetFlags(alert->Flags() | B_CLOSE_ON_ESCAPE);
	alert->Go(NULL);
}
