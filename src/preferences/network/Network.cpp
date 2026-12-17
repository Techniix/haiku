/*
 * Copyright 2004-2015 Haiku Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 */


#include <Alert.h>
#include <Application.h>
#include <Catalog.h>
#include <Locale.h>
#include <Window.h>

#include <control_panel_redirect.h>

#include "NetworkWindow.h"


static const char* kSignature = "application/x-vnd.Haiku-Network";


class Application : public BApplication {
public:
								Application();

public:
	virtual	void				ReadyToRun();
};


Application::Application()
	:
	BApplication(kSignature)
{
}


void
Application::ReadyToRun()
{
	NetworkWindow* window = new NetworkWindow();
	window->Show();
}


// #pragma mark -


int
main(int argc, char** argv)
{
	// Control Panel audit piece 11: a plain start opens the Control
	// Panel's "Network" page; "--legacy" (any argument) opens this window
	if (BPrivate::redirect_to_control_panel(argc, argv, "network"))
		return 0;

	Application* app = new Application();
	app->Run();
	delete app;
	return 0;
}
