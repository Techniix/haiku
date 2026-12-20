/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */
#ifndef _CONTROL_PANEL_REDIRECT_H
#define _CONTROL_PANEL_REDIRECT_H


/*!	Control Panel audit decision 6: a preference app whose settings a
	Control Panel page fully holds opens that page when it is started
	plainly (from the Deskbar, Tracker or by its signature), and runs as
	itself when it is started with arguments: "--legacy" (the page's "Open
	the legacy app" button, tests and scripts) or its own options. Nothing
	is removed; the app keeps its path and signature.

	Call it first in main():

		int main(int argc, char** argv)
		{
			if (BPrivate::redirect_to_control_panel(argc, argv, "audio"))
				return 0;
			...
		}

	It returns false (the app runs) when the Control Panel is not
	installed or cannot be started.
*/


#include <Entry.h>
#include <Roster.h>

#include <string.h>
#include <unistd.h>


namespace BPrivate {


static const char* const kControlPanelPath = "/boot/system/apps/ControlPanel";


static inline bool
redirect_to_control_panel(int argc, char** argv, const char* page)
{
	(void)argv;
	if (argc != 1 || page == NULL)
		return false;
	entry_ref ref;
	if (access(kControlPanelPath, X_OK) != 0
		|| get_ref_for_path(kControlPanelPath, &ref) != B_OK) {
		return false;
	}
	// the Control Panel is single-launch: when it runs already, it gets
	// the arguments in ArgvReceived() and shows the page
	const char* arguments[] = { "--page", page, NULL };
	status_t status = be_roster->Launch(&ref, 2, arguments);
	return status == B_OK || status == B_ALREADY_RUNNING;
}


}	// namespace BPrivate


#endif	// _CONTROL_PANEL_REDIRECT_H
