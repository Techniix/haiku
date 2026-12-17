/*
 * Copyright 2004-2014 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Jérôme Duval
 *		John Scipione, jscipione@gmail.com
 *		Sandor Vroemisse
 */


#include "KeymapApplication.h"

#include <control_panel_redirect.h>


//	#pragma mark - KeymapApplication


KeymapApplication::KeymapApplication()
	:
	BApplication("application/x-vnd.Haiku-Keymap"),
	fModifierKeysWindow(NULL)
{
	// create the window
	fWindow = new KeymapWindow();
	fWindow->Show();
}


void
KeymapApplication::MessageReceived(BMessage* message)
{
	switch (message->what) {
		case kMsgShowModifierKeysWindow:
			_ShowModifierKeysWindow();
			break;
		case kMsgCloseModifierKeysWindow:
			fModifierKeysWindow = NULL;
			break;
		case kMsgUpdateModifierKeys:
			fWindow->PostMessage(message);
			break;
	}

	BApplication::MessageReceived(message);
}


void
KeymapApplication::_ShowModifierKeysWindow()
{
	if (fModifierKeysWindow != NULL)
		fModifierKeysWindow->Activate();
	else {
		fModifierKeysWindow = new ModifierKeysWindow();
		fModifierKeysWindow->CenterIn(fWindow->Frame());
		fModifierKeysWindow->Show();
	}
}


//	#pragma mark - main method


int
main(int argc, char** argv)
{
	// Control Panel audit piece 11: the layout, the shortcut key and key
	// repeat are on the Control Panel's "Keyboard" page; "--legacy" (any
	// argument) opens this window, which also edits single keys
	if (BPrivate::redirect_to_control_panel(argc, argv, "keyboard"))
		return 0;

	new KeymapApplication;
	be_app->Run();
	delete be_app;
	return B_OK;
}
