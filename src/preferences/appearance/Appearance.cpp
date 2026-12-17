/*
 * Copyright 2002-2006, Haiku. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		DarkWyrm (darkwyrm@earthlink.net)
 */
#include "Appearance.h"
#include "AppearanceWindow.h"
#include <stdio.h>

#include <Catalog.h>
#include <Locale.h>

#include <control_panel_redirect.h>

AppearanceApplication::AppearanceApplication(void)
 :	BApplication("application/x-vnd.Haiku-Appearance")
{
	fWindow = new AppearanceWindow(BRect(100, 100, 550, 420));
	fWindow->Show();
}

int
main(int argc, char** argv)
{
	// Control Panel audit (Q-23, working answer A): a plain start opens the
	// Control Panel's "Appearance" page; "--legacy" (any argument) opens
	// this window
	if (BPrivate::redirect_to_control_panel(argc, argv, "appearance"))
		return 0;

	AppearanceApplication myApplication;
	myApplication.Run();

	return(0);
}
