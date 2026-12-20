/*
 * Copyright 2009, Haiku Inc.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Alexandre Deckner, alex@zappotek.com
 */

#include <Application.h>
#include <Catalog.h>
#include <Roster.h>

#include <control_panel_redirect.h>


int
main(int argc, char **argv)
{
	B_TRANSLATE_MARK_SYSTEM_NAME_VOID("Tracker");
	// Control Panel audit piece 11: Tracker's options are on the Control
	// Panel's "Files and desktop" page; "--legacy" (any argument) opens
	// Tracker's own settings window, as before
	if (BPrivate::redirect_to_control_panel(argc, argv, "tracker"))
		return 0;

	BApplication app("application/x-vnd.Haiku-TrackerPreferences");

	// launch Tracker if it's not running
	be_roster->Launch("application/x-vnd.Be-TRAK");

	BMessage message;
	message.what = B_EXECUTE_PROPERTY;
	message.AddSpecifier("Preferences");

	BMessenger("application/x-vnd.Be-TRAK").SendMessage(&message);

	return 0;
}
