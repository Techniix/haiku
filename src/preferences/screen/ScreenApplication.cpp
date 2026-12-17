/*
 * Copyright 2001-2009, Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Rafael Romo
 *		Stefano Ceccherini (burton666@libero.it)
 *		Andrew Bachmann
 *		Sergei Panteleev
 */


#include "ScreenApplication.h"

#include <stdio.h>
#include <string.h>

#include "WaylandSwitch.h"
#include <control_panel_redirect.h>
#include "ScreenWindow.h"
#include "ScreenSettings.h"
#include "Constants.h"

#include <Alert.h>
#include <Catalog.h>


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Screen"


static const char* kAppSignature = "application/x-vnd.Haiku-Screen";


ScreenApplication::ScreenApplication()
	:	BApplication(kAppSignature),
	fScreenWindow(new ScreenWindow(new ScreenSettings()))
{
	fScreenWindow->Show();
}


void
ScreenApplication::AboutRequested()
{
	BAlert *aboutAlert = new BAlert(B_TRANSLATE("About"),
		B_TRANSLATE("Screen preferences by the Haiku team"), B_TRANSLATE("OK"),
		NULL, NULL, B_WIDTH_AS_USUAL, B_OFFSET_SPACING, B_INFO_ALERT);
	aboutAlert->SetFlags(aboutAlert->Flags() | B_CLOSE_ON_ESCAPE);
	aboutAlert->Go();
}


void
ScreenApplication::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case SET_CUSTOM_REFRESH_MSG:
		case MAKE_INITIAL_MSG:
		case UPDATE_DESKTOP_COLOR_MSG:
			fScreenWindow->PostMessage(message);
			break;

		default:
			BApplication::MessageReceived(message);
			break;
	}
}


//	#pragma mark -


int
main(int argc, char** argv)
{
	// Control Panel audit piece 9: started plainly, the Control Panel's
	// Displays page, which has every setting of this window but the old
	// dual-head ones (a button there opens them here); "--legacy" or any
	// other argument runs Screen itself
	if (BPrivate::redirect_to_control_panel(argc, argv, "displays"))
		return 0;

	// Renga: "Screen --wayland on|off" switches the Wayland compositor as
	// the window's check box does, without a window (scripts, the harness).
	if (argc == 3 && strcmp(argv[1], "--wayland") == 0
		&& (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0)) {
		BApplication app("application/x-vnd.Haiku-Screen-switch");
		status_t status = set_wayland_compositor_enabled(
			strcmp(argv[2], "on") == 0);
		if (status != B_OK) {
			fprintf(stderr, "Screen: %s\n", strerror(status));
			return 1;
		}
		return 0;
	}

	// batch 18 (R12): "Screen --xwayland on|off", the X11 programs switch
	// (from the next login)
	if (argc == 3 && strcmp(argv[1], "--xwayland") == 0
		&& (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0)) {
		status_t status = set_xwayland_enabled(strcmp(argv[2], "on") == 0);
		if (status != B_OK) {
			fprintf(stderr, "Screen: %s\n", strerror(status));
			return 1;
		}
		return 0;
	}

	ScreenApplication app;
	app.Run();

	return 0;
}
