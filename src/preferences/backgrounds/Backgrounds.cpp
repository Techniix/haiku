/*
 * Copyright 2002-2009 Haiku, Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Axel Dörfler, axeld@pinc-software.de
 *		Jerome Duval, jerome.duval@free.fr
 */


#include <Application.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <Locale.h>
#include <TrackerAddOnAppLaunch.h>
#include <Window.h>

#include <control_panel_redirect.h>

#include "BackgroundsView.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "Main Window"


static const char* kSignature = "application/x-vnd.Haiku-Backgrounds";


class BackgroundsWindow : public BWindow {
public:
							BackgroundsWindow();

			void			RefsReceived(BMessage* message);

protected:
	virtual	bool			QuitRequested();
	virtual	void			WorkspaceActivated(int32 oldWorkspaces,
								bool active);

			BackgroundsView*	fBackgroundsView;
};


class BackgroundsApplication : public BApplication {
public:
							BackgroundsApplication(bool legacy);
	virtual	void			ReadyToRun();
	virtual	void			MessageReceived(BMessage* message);
	virtual	void			RefsReceived(BMessage* message);

private:
			void			_ShowWindow();

			bool				fLegacy;
			BackgroundsWindow*	fWindow;
};


//	#pragma mark - BackgroundsApplication


BackgroundsApplication::BackgroundsApplication(bool legacy)
	:
	BApplication(kSignature),
	fLegacy(legacy),
	fWindow(NULL)
{
}


/*!	Control Panel audit (relay A-25): a plain start opens the Control
	Panel's "Desktop background" page. The window opens when started with
	an argument ("--legacy"), with files or folders (the Tracker add-on
	"Set a background for this folder", whose refs arrive before this), or
	when the Control Panel cannot be started.
*/
void
BackgroundsApplication::ReadyToRun()
{
	if (fWindow == NULL && !fLegacy) {
		char name[] = "Backgrounds";
		char* argv[] = { name, NULL };
		if (BPrivate::redirect_to_control_panel(1, argv, "backgrounds")) {
			Quit();
			return;
		}
	}
	_ShowWindow();
}


void
BackgroundsApplication::_ShowWindow()
{
	if (fWindow != NULL)
		return;
	fWindow = new BackgroundsWindow();
	fWindow->Show();
}


void
BackgroundsApplication::MessageReceived(BMessage* message)
{
	const void *data;
	ssize_t size;

	if (fWindow != NULL && message->WasDropped()
		&& message->FindData("RGBColor", B_RGB_COLOR_TYPE, &data, &size)
			== B_OK) {
		// This is the desktop telling us that it was changed by a color drop
		BMessenger(fWindow).SendMessage(message);
		return;
	}
	switch (message->what) {
		case B_SILENT_RELAUNCH:
			_ShowWindow();
			fWindow->Activate();
			break;
		default:
			BApplication::MessageReceived(message);
			break;
	}
}


void
BackgroundsApplication::RefsReceived(BMessage* message)
{
	_ShowWindow();
	fWindow->RefsReceived(message);
}


//	#pragma mark - BackgroundsWindow


BackgroundsWindow::BackgroundsWindow()
	:
	BWindow(BRect(0, 0, 0, 0), B_TRANSLATE_SYSTEM_NAME("Backgrounds"),
		B_TITLED_WINDOW, B_NOT_RESIZABLE | B_NOT_ZOOMABLE
			| B_AUTO_UPDATE_SIZE_LIMITS,
		B_ALL_WORKSPACES)
{
	fBackgroundsView = new BackgroundsView();

	BLayoutBuilder::Group<>(this)
		.AddGroup(B_HORIZONTAL, 0)
			.Add(fBackgroundsView)
			.End()
		.End();

	if (!fBackgroundsView->FoundPositionSetting())
		CenterOnScreen();
}


void
BackgroundsWindow::RefsReceived(BMessage* message)
{
	fBackgroundsView->RefsReceived(message);
	Activate();
}


bool
BackgroundsWindow::QuitRequested()
{
	fBackgroundsView->SaveSettings();
	be_app->PostMessage(B_QUIT_REQUESTED);

	return true;
}


void
BackgroundsWindow::WorkspaceActivated(int32 oldWorkspaces, bool active)
{
	fBackgroundsView->WorkspaceActivated(oldWorkspaces, active);
}


//	#pragma mark - main method


int
main(int argc, char** argv)
{
	BackgroundsApplication app(argc > 1);
	app.Run();
	return 0;
}
