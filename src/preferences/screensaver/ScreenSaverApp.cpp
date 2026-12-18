/*
 * Copyright 2003-2014 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Jérôme Duval, jerome.duval@free.fr
 *		Michael Phipps
 */


#include <Application.h>
#include <Entry.h>
#include <Path.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <control_panel_redirect.h>

#include "ScreenSaverWindow.h"


class ScreenSaverApp : public BApplication {
public:
	ScreenSaverApp();

private:
	BWindow* fScreenSaverWindow;
};


//	#pragma mark - ScreenSaverApp


ScreenSaverApp::ScreenSaverApp()
	:
	BApplication("application/x-vnd.Haiku-ScreenSaver")
{
	fScreenSaverWindow = new ScreenSaverWindow();
	fScreenSaverWindow->Show();
}


//	#pragma mark - main()


int
main(int argc, char** argv)
{
	// Control Panel audit (relay A-25): a plain start opens the Control
	// Panel's "Screen saver" page; "--legacy" (any argument) opens this
	// window
	if (BPrivate::redirect_to_control_panel(argc, argv, "screensaver"))
		return 0;

	ScreenSaverApp app;
	app.Run();
	return 0;
}
