/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Screen -> Displays (batch 4): the page (DisplaysView, built from the
	Screen preferences' sources) in a window of its own, in QEMU (one
	display, the VESA or virtio driver):
	  displays.found       one display found, shown in the arrangement
	  displays.modes       the driver's mode list fills the resolution menu
	  displays.gpu_info    the graphics card's name from the driver
	  displays.greyed      rotation, VRR, HDR and colour profile are greyed
	                       (no driver support yet); primary and mirroring
	                       are greyed with one display; the Wayland switch
	                       and workspaces are usable
	  displays.workspaces  the workspaces control shows count_workspaces()
	  displays.revert      a new mode asks to be kept and, with no answer,
	                       the old mode is back after the countdown
	                       (batch 21, Control Panel audit decision 7)
	  displays.keep        "Keep" keeps the new mode (then the test puts
	                       the old one back)
	Screenshot "displays_page". Output format: see 3rdparty/ce/README.md.
*/


#include "DisplaysView.h"

#include <Alert.h>
#include <Application.h>
#include <GroupLayout.h>
#include <MenuField.h>
#include <Screen.h>
#include <Spinner.h>
#include <TextView.h>

#include <ScreenOutputs.h>

#include <stdarg.h>
#include <stdio.h>
#include <string.h>


#define SUITE "displays"


static int sFailures = 0;


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[300];
	va_list args;
	va_start(args, format);
	vsnprintf(detail, sizeof(detail), format, args);
	va_end(args);
	printf("CE-TEST %s.%s %s %s\n", SUITE, name, pass ? "PASS" : "FAIL",
		detail);
	fflush(stdout);
	if (!pass)
		sFailures++;
}


static bool
same_size(const display_mode& a, const display_mode& b)
{
	return a.virtual_width == b.virtual_width
		&& a.virtual_height == b.virtual_height;
}


/*!	What the primary display shows: with several outputs the screen's
	mode (BScreen::GetMode()) is the whole framebuffer, which does not
	change with one output's mode; the output list says what each shows.
*/
static display_mode
shown_mode(BScreen& screen)
{
	display_mode mode;
	screen.GetMode(&mode);
	screen_output_info outputs[8];
	int32 count = 0;
	if (BPrivate::get_screen_outputs(outputs, 8, &count) == B_OK
		&& count > 1) {
		for (int32 i = 0; i < count && i < 8; i++) {
			if (outputs[i].primary) {
				mode.virtual_width = outputs[i].width;
				mode.virtual_height = outputs[i].height;
			}
		}
	}
	return mode;
}


static BAlert*
find_alert()
{
	for (int32 i = 0; BWindow* window = be_app->WindowAt(i); i++) {
		if (BAlert* alert = dynamic_cast<BAlert*>(window))
			return alert;
	}
	return NULL;
}


/*!	A new mode is only kept with "Keep": no answer (a black screen nobody
	can see through) brings the old mode back when the 12 s countdown ends.
	Before, the page set the mode and kept it.
*/
static void
test_revert(BWindow* window, DisplaysView* page)
{
	BScreen screen;
	display_mode original;
	if (screen.GetMode(&original) != B_OK) {
		report("revert", false, "no current mode");
		report("keep", false, "no current mode");
		return;
	}
	display_mode originalScreen = original;
	original = shown_mode(screen);
	display_mode other = original;
	int32 index = -1;
	window->Lock();
	// the selected (primary) display's size before, to put back
	BRect primaryFrame = page->DisplayFrame(0);
	for (int32 i = 0; i < page->CountDisplays(); i++) {
		if (page->IsPrimary(i))
			primaryFrame = page->DisplayFrame(i);
	}
	for (int32 i = 0; i < page->CountModes(); i++) {
		display_mode mode;
		if (page->ModeAt(i, &mode) && !same_size(mode, original)
			&& mode.virtual_width >= 800 && mode.virtual_height >= 600) {
			index = i;
			other = mode;
			break;
		}
	}
	// Renga: the UEFI framebuffer driver offers only the mode the firmware
	// set, so there is nothing to keep or revert (sweep merge-group2b,
	// --firmware uefi, 2026-12-19). Several sizes, none of them big
	// enough, still fail.
	bool otherSize = false;
	for (int32 i = 0; i < page->CountModes(); i++) {
		display_mode mode;
		if (page->ModeAt(i, &mode) && !same_size(mode, original))
			otherSize = true;
	}
	// the resolution and refresh menus are usable when there is a choice;
	// with one mode (the UEFI framebuffer) greyed, with the note
	BMenuField* resolution = dynamic_cast<BMenuField*>(
		page->FindView("resolution"));
	BMenuField* refresh = dynamic_cast<BMenuField*>(page->FindView("refresh"));
	BView* note = page->FindView("modes_note");
	int32 sizes = resolution != NULL ? resolution->Menu()->CountItems() : -1;
	int32 rates = refresh != NULL ? refresh->Menu()->CountItems() : -1;
	bool single = sizes == 1 && rates == 1;
	bool resolutionEnabled = resolution != NULL && resolution->IsEnabled();
	bool refreshEnabled = refresh != NULL && refresh->IsEnabled();
	bool noteShown = note != NULL && !note->IsHidden(page);
	BString noteText;
	if (BTextView* text = dynamic_cast<BTextView*>(note))
		noteText = text->Text();
	window->Unlock();
	report("mode_choice", resolution != NULL && refresh != NULL
			&& note != NULL && (single
				? !resolutionEnabled && !refreshEnabled && noteShown
				: resolutionEnabled == (sizes > 1)
					&& refreshEnabled == (rates > 1) && !noteShown),
		"%" B_PRId32 " sizes, %" B_PRId32 " refresh rates; resolution "
		"enabled %d, refresh enabled %d; note shown %d (\"%s\")", sizes,
		rates, resolutionEnabled, refreshEnabled, noteShown,
		noteText.String());
	if (index < 0 && (single || !otherSize)) {
		// nothing to keep or revert: said, not passed (the other sweep
		// configurations have several modes and run both)
		printf("CE-INFO displays: revert and keep not run: the driver "
			"offers one mode (%" B_PRId32 "x%" B_PRId32 ")\n",
			(int32)original.virtual_width, (int32)original.virtual_height);
		fflush(stdout);
		return;
	}
	if (index < 0) {
		report("revert", false, "no other mode of at least 800x600");
		report("keep", false, "no other mode of at least 800x600");
		return;
	}

	// no answer
	window->Lock();
	status_t applied = page->ApplyMode(index);
	window->Unlock();
	snooze(1500000);
	// the whole screen: with several outputs it spans them all, so the
	// new size is not the mode's own; compare with before and after
	display_mode now;
	now = shown_mode(screen);
	display_mode afterApply = now;
	bool changed = !same_size(now, original);
	window->Lock();
	bool asked = page->RevertPending() && find_alert() != NULL;
	window->Unlock();
	snooze(14000000);
	now = shown_mode(screen);
	bool back = same_size(now, original);
	window->Lock();
	bool closed = !page->RevertPending();
	window->Unlock();
	report("revert", applied == B_OK && changed && asked && back && closed,
		"%dx%d -> %dx%d: %s (screen %dx%d), %s, after 15 s %s (%dx%d), %s",
		original.virtual_width, original.virtual_height, other.virtual_width,
		other.virtual_height, applied == B_OK ? "set" : strerror(applied),
		afterApply.virtual_width, afterApply.virtual_height,
		asked ? "asked to keep" : "not asked", back ? "back" : "NOT back",
		now.virtual_width, now.virtual_height,
		closed ? "question gone" : "question still open");

	// "Keep"
	window->Lock();
	applied = page->ApplyMode(index);
	window->Unlock();
	snooze(1500000);
	afterApply = shown_mode(screen);
	BAlert* alert = find_alert();
	if (alert != NULL) {
		BMessage keep('ALTB');
		keep.AddInt32("which", 1);
		alert->PostMessage(&keep);
	}
	snooze(15000000);
	now = shown_mode(screen);
	bool kept = !same_size(now, original) && same_size(now, afterApply);
	report("keep", applied == B_OK && alert != NULL && kept,
		"%s (%dx%d), %s, after 15 s %dx%d (%s)",
		applied == B_OK ? "set" : strerror(applied),
		afterApply.virtual_width, afterApply.virtual_height,
		alert != NULL ? "\"Keep\" pressed" : "no question",
		now.virtual_width, now.virtual_height, kept ? "kept" : "NOT kept");

	// put the old mode back, as the default it was (with several outputs,
	// "Undo" on another change does it through the settings)
	if (page->CountDisplays() > 1) {
		window->Lock();
		int32 back = -1;
		for (int32 i = 0; i < page->CountModes() && back < 0; i++) {
			display_mode mode;
			if (page->ModeAt(i, &mode)
				&& mode.virtual_width == primaryFrame.IntegerWidth() + 1
				&& mode.virtual_height == primaryFrame.IntegerHeight() + 1)
				back = i;
		}
		page->ApplyMode(back);
		window->Unlock();
		snooze(1500000);
		if (BAlert* keepOld = find_alert()) {
			BMessage message('ALTB');
			message.AddInt32("which", 1);
			keepOld->PostMessage(&message);
		}
		snooze(2000000);
	} else
		screen.SetMode(&originalScreen, true);
	snooze(1000000);
}


int
main()
{
	printf("CE-SUITE %s START\n", SUITE);
	fflush(stdout);
	BApplication application("application/x-vnd.Renga-DisplaysUITest");

	DisplaysView* page = new DisplaysView();
	BWindow* window = new BWindow(BRect(60, 60, 600, 700), "Displays",
		B_TITLED_WINDOW, B_AUTO_UPDATE_SIZE_LIMITS);
	window->SetLayout(new BGroupLayout(B_VERTICAL, 0));
	window->AddChild(page);
	window->Show();
	snooze(1500000);

	if (window->Lock()) {
		// batch 6: as many displays as the screen has outputs (two with
		// ce-test.py --displays 2)
		screen_output_info outputs[8];
		int32 outputCount = 0;
		BPrivate::get_screen_outputs(outputs, 8, &outputCount);
		bool several = outputCount > 1;
		report("found", page->CountDisplays() == (several ? outputCount : 1),
			"%d display(s), %d output(s)", (int)page->CountDisplays(),
			(int)outputCount);
		report("modes", page->CountModes() > 0, "%d modes",
			(int)page->CountModes());
		report("gpu_info", strstr(page->GpuName(), "Name:") != NULL,
			"%s", page->GpuName());
		bool greyed = !page->FeatureEnabled("rotation")
			&& !page->FeatureEnabled("vrr") && !page->FeatureEnabled("hdr")
			&& !page->FeatureEnabled("color")
			&& page->FeatureEnabled("primary") == several
			&& !page->FeatureEnabled("mirror");
			// (mirroring is for the other displays; the primary is shown)
		// the resolution menu is usable when it has more than one size (a
		// driver with one mode greys it: mode_choice)
		BMenuField* sizes = dynamic_cast<BMenuField*>(
			page->FindView("resolution"));
		bool choice = sizes != NULL && sizes->Menu()->CountItems() > 1;
		bool usable = page->FeatureEnabled("wayland")
			&& page->FeatureEnabled("workspaces")
			&& page->FeatureEnabled("resolution") == choice;
		report("greyed", greyed && usable, "not possible greyed %d, usable"
			" %d (resolution: %s)", greyed, usable, choice
			? "several sizes, enabled" : "one size, greyed");
		BSpinner* spinner = dynamic_cast<BSpinner*>(
			page->FindView("workspaces"));
		report("workspaces", spinner != NULL
				&& spinner->Value() == count_workspaces(),
			"control %d, count_workspaces() %d",
			spinner != NULL ? (int)spinner->Value() : -1,
			(int)count_workspaces());
		window->Unlock();
	}
	printf("CE-HOST screenshot displays_page\n");
	fflush(stdout);
	snooze(1000000);

	test_revert(window, page);

	window->Lock();
	window->Quit();
	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
