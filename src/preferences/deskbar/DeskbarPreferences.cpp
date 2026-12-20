/*
 * Copyright 2009, Haiku Inc.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Jonas Sundström, jonas@kirilla.com
 */


#include "PreferencesWindow.h"

#include <Application.h>
#include <Catalog.h>
#include <Roster.h>

#include <control_panel_redirect.h>


int
main(int argc, char **argv)
{
	B_TRANSLATE_MARK_SYSTEM_NAME_VOID("Deskbar");
	// Control Panel audit piece 11: the Deskbar's options are on the
	// Control Panel's "Deskbar" page; "--legacy" (any argument) opens the
	// Deskbar's own preferences window, as before
	if (BPrivate::redirect_to_control_panel(argc, argv, "deskbar"))
		return 0;

	BApplication app("application/x-vnd.Haiku-DeskbarPreferences");
	be_roster->Launch("application/x-vnd.Be-TSKB", new BMessage(kConfigShow));
	return 0;
}

