/*
 * Copyright 2017 Haiku Inc. All rights reserved.
 * Distributed under the terms of the MIT License.
 *
 * Authors:
 *		Brian Hill
 */


#include "Repositories.h"

#include <Catalog.h>

#include <control_panel_redirect.h>

#include "constants.h"

#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "RepositoriesApplication"

const char* kAppSignature = "application/x-vnd.Haiku-Repositories";


RepositoriesApplication::RepositoriesApplication()
	:
	BApplication(kAppSignature)
{
	fWindow = new RepositoriesWindow();
}


int
main(int argc, char** argv)
{
	// Control Panel audit piece 11: a plain start opens the Control
	// Panel's "Software and updates" page; "--legacy" (any argument) opens
	// this window
	if (BPrivate::redirect_to_control_panel(argc, argv, "software"))
		return 0;

	RepositoriesApplication myApp;
	myApp.Run();
	return 0;
}
