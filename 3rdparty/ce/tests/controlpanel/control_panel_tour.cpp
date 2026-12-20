/*
 * Copyright 2026, Techniix.
 * Distributed under the terms of the MIT License.
 */

/*!	The Control Panel tour (M-15 item 5e): a screenshot of every page at
	100, 125, 150 and 200 % (the system font at 12, 15, 18 and 24 points,
	which is how Haiku scales), for the audit's look and scaling review and
	for the relay.

	Opt-in: it runs only when picked by name ("renga-test
	control_panel_tour --profile renga-raw"), because a full tour is about
	a hundred screenshots. In a full run it prints one INFO line and no
	checks.

	  control_panel_tour.pages      every page listed by "ControlPanel
	                                --pages" was shown at every size
	                                (screenshots tour_<size>_<page>)

	The fonts and menu font are put back afterwards.
*/


#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <Application.h>
#include <Font.h>
#include <Menu.h>
#include <Messenger.h>
#include <Roster.h>
#include <String.h>
#include <StringList.h>


#define SUITE "control_panel_tour"

static const char* kApp = "/boot/system/apps/ControlPanel";
static const char* kSignature = "application/x-vnd.Renga-ControlPanel";
static const uint32 kMsgShowPage = 'cpPg';
static const char* kSelection
	= "/boot/system/non-packaged/data/ce-harness/only";

extern void _set_system_font_(const char* which, font_family family,
	font_style style, float size);


static bool
selected()
{
	FILE* file = fopen(kSelection, "r");
	if (file == NULL)
		return false;
	char line[256];
	bool found = false;
	while (fgets(line, sizeof(line), file) != NULL) {
		line[strcspn(line, "\r\n")] = '\0';
		if (strcmp(line, "control_panel_tour") == 0)
			found = true;
	}
	fclose(file);
	return found;
}


static BStringList
page_ids()
{
	BStringList ids;
	FILE* pipe = popen("/boot/system/apps/ControlPanel --pages", "r");
	if (pipe == NULL)
		return ids;
	char line[512];
	while (fgets(line, sizeof(line), pipe) != NULL) {
		char* tab = strchr(line, '\t');
		if (tab != NULL) {
			*tab = '\0';
			ids.Add(line);
		}
	}
	pclose(pipe);
	return ids;
}


static BMessenger
launch(team_id* team)
{
	*team = -1;
	be_roster->Launch(kSignature, (BMessage*)NULL, team);
	BMessenger messenger;
	for (int i = 0; i < 100 && !messenger.IsValid(); i++) {
		snooze(100000);
		messenger = BMessenger(kSignature);
	}
	snooze(2000000);
	return messenger;
}


static void
quit(BMessenger& messenger, team_id team)
{
	messenger.SendMessage(B_QUIT_REQUESTED);
	snooze(500000);
	if (team >= 0)
		kill(team, SIGKILL);
	snooze(300000);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	if (!selected() || access(kApp, X_OK) != 0) {
		printf("CE-INFO %s: opt-in, run it by name (renga-test "
			"control_panel_tour --profile renga-raw)\n", SUITE);
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	BApplication app("application/x-vnd.Renga-control-panel-tour");
	BStringList ids = page_ids();

	font_family plainFamily, boldFamily;
	font_style plainStyle, boldStyle;
	be_plain_font->GetFamilyAndStyle(&plainFamily, &plainStyle);
	be_bold_font->GetFamilyAndStyle(&boldFamily, &boldStyle);
	float plainSize = be_plain_font->Size();
	float boldSize = be_bold_font->Size();
	menu_info menu;
	get_menu_info(&menu);
	menu_info savedMenu = menu;

	struct { float size; const char* percent; } kSizes[] = {
		{ 12.0f, "100" }, { 15.0f, "125" }, { 18.0f, "150" },
		{ 24.0f, "200" }
	};
	int shown = 0, wanted = 0;
	BString missed;
	for (size_t s = 0; s < sizeof(kSizes) / sizeof(kSizes[0]); s++) {
		_set_system_font_("plain", plainFamily, plainStyle, kSizes[s].size);
		_set_system_font_("bold", boldFamily, boldStyle, kSizes[s].size);
		menu.font_size = kSizes[s].size;
		set_menu_info(&menu);
		snooze(1000000);

		team_id team;
		BMessenger messenger = launch(&team);
		for (int32 i = 0; i < ids.CountStrings(); i++) {
			wanted++;
			BMessage show(kMsgShowPage);
			show.AddString("id", ids.StringAt(i));
			BMessage reply;
			if (messenger.SendMessage(&show, &reply, 5000000, 5000000)
					!= B_OK) {
				missed << " " << kSizes[s].percent << "/" << ids.StringAt(i);
				continue;
			}
			snooze(700000);
			printf("CE-HOST screenshot tour_%s_%s\n", kSizes[s].percent,
				ids.StringAt(i).String());
			fflush(stdout);
			snooze(900000);
			shown++;
		}
		quit(messenger, team);
	}

	_set_system_font_("plain", plainFamily, plainStyle, plainSize);
	_set_system_font_("bold", boldFamily, boldStyle, boldSize);
	set_menu_info(&savedMenu);
	snooze(1000000);

	bool pass = ids.CountStrings() > 0 && shown == wanted;
	printf("CE-TEST %s.pages %s %d of %d page views shown (%" B_PRId32
		" pages at 4 sizes)%s%s\n", SUITE, pass ? "PASS" : "FAIL", shown,
		wanted, ids.CountStrings(), missed.IsEmpty() ? "" : "; missed:",
		missed.String());
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, pass ? 0 : 1);
	return pass ? 0 : 1;
}
