/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Renguin Manager (batch 5): Linux programs on Renga. The window holds
	RenguinView, which the Control Panel's "Linux programs (Renguin)" page
	shows too.

	  RenguinManager              the window
	  RenguinManager --status     "layer", "root", "release", "packages"
	                              and "trace" lines, for scripts and tests
	  RenguinManager --flatpak <operation> [<argument>...]
	                              R5 PR B: what the Flatpak tab does, for
	                              scripts and tests: "list", "search <text>",
	                              "permissions <id>", "install <remote>
	                              <id>", "remove <id>", "add-flathub
	                              [<.flatpakrepo file or URL>]", "sandbox"
*/


#include <Application.h>
#include <Catalog.h>
#include <LayoutBuilder.h>
#include <StringView.h>
#include <TextView.h>
#include <Window.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ScreenFit.h>

#include "FlatpakModel.h"
#include "RenguinView.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "RenguinManager"


static const char* kSignature = "application/x-vnd.Renga-RenguinManager";


class RenguinWindow : public BWindow {
public:
	RenguinWindow()
		:
		BWindow(BRect(120, 100, 760, 560), B_TRANSLATE_SYSTEM_NAME(
			"Renguin Manager"), B_TITLED_WINDOW, B_QUIT_ON_WINDOW_CLOSE
				| B_NOT_ZOOMABLE | B_AUTO_UPDATE_SIZE_LIMITS)
	{
		// batch 12 (large-font audit): scrolls when the screen is smaller
		// than the view needs; sized from its layout, clamped to the screen
		float inset = be_control_look->ComposeSpacing(B_USE_WINDOW_SPACING);
		BSize limit = BPrivate::screen_content_limit();
		limit.width -= 2 * inset;
		limit.height -= 2 * inset;
		BLayoutBuilder::Group<>(this, B_VERTICAL)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(BPrivate::fit_to_screen(new RenguinView(), limit,
				true));
		BPrivate::size_window_to_screen(this);
		CenterOnScreen();
	}
};


static void
print_status()
{
	// the view's own reading, through a window that is never shown
	BWindow* window = new BWindow(BRect(0, 0, 10, 10), "status",
		B_TITLED_WINDOW, 0);
	RenguinView* view = new RenguinView();
	window->Lock();
	window->AddChild(view);
	view->Refresh();
	// batch 17 (R6): and whether Linux Chromium runs sandboxed
	// R5 PR B (review of PR #116, finding 4): and whether Flatpak's do
	const char* names[] = { "layer", "root", "release", "packages",
		"chromiumSandbox", "flatpakSandboxStatus" };
	for (size_t i = 0; i < B_COUNT_OF(names); i++) {
		// a status line is a BStringView, or a note that wraps
		// (BTextView, batch 21)
		BView* found = view->FindView(names[i]);
		const char* text = "";
		if (BStringView* line = dynamic_cast<BStringView*>(found))
			text = line->Text();
		else if (BTextView* note = dynamic_cast<BTextView*>(found))
			text = note->Text();
		printf("%s\t%s\n", names[i], text);
	}
	RenguinView::PrintSwitches();
	window->Quit();
}


/*!	R5 PR B: "--flatpak <operation> [<argument>...]", the Flatpak tab's
	operations (FlatpakModel.h). Lists print one tab-separated line per
	application (ID, name, origin); the others flatpak's output. Exit
	status 0 on success.
*/
static int
flatpak_command(int argc, char** argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: RenguinManager --flatpak list | search "
			"<text> | permissions <id> | install <remote> <id> | remove "
			"<id> | preview <remote> <id> | add-flathub [<source>] | sandbox "
			"| not-confined [<id>]\n");
		return 2;
	}
	const char* operation = argv[2];
	if (strcmp(operation, "sandbox") == 0) {
		printf("sandbox\t%s\n", RenguinFlatpak::SandboxEnforced()
			? "enforced" : "not enforced");
		return 0;
	}
	if (strcmp(operation, "not-confined") == 0 && argc <= 4) {
		// the permissions as flatpak info --show-permissions prints them,
		// on standard input (the tests check the rules with it); the
		// application's ID for its own ~/.var/app/<id>
		BString text;
		char buffer[1024];
		size_t length;
		while ((length = fread(buffer, 1, sizeof(buffer), stdin)) > 0)
			text.Append(buffer, length);
		std::vector<BString> codes;
		RenguinFlatpak::NotConfined(text, codes, argc == 4 ? argv[3] : NULL);
		for (size_t i = 0; i < codes.size(); i++)
			printf("not-confined\t%s\n", codes[i].String());
		return 0;
	}
	if (!RenguinFlatpak::Available()) {
		fprintf(stderr, "no flatpak in the Linux system\n");
		return 1;
	}
	std::vector<RenguinFlatpak::App> apps;
	BString output;
	status_t status = B_BAD_VALUE;
	if (strcmp(operation, "list") == 0 && argc == 3)
		status = RenguinFlatpak::List(apps, &output);
	else if (strcmp(operation, "search") == 0 && argc == 4)
		status = RenguinFlatpak::Search(argv[3], apps, &output);
	else if (strcmp(operation, "permissions") == 0 && argc == 4) {
		status = RenguinFlatpak::Permissions(argv[3], output);
		printf("enforced\t%s\n", RenguinFlatpak::SandboxEnforced()
			? "yes" : "no");
		std::vector<BString> codes;
		if (status == B_OK)
			RenguinFlatpak::NotConfined(output, codes, argv[3]);
		for (size_t i = 0; i < codes.size(); i++)
			printf("not-confined\t%s\n", codes[i].String());
	} else if (strcmp(operation, "preview") == 0 && argc == 5) {
		// review of PR #116, finding 3: what the tab shows before an
		// install
		status = RenguinFlatpak::Preview(argv[3], argv[4], output);
		std::vector<BString> codes;
		if (status == B_OK)
			RenguinFlatpak::NotConfined(output, codes, argv[4]);
		for (size_t i = 0; i < codes.size(); i++)
			printf("not-confined\t%s\n", codes[i].String());
	} else if (strcmp(operation, "install") == 0 && argc == 5)
		status = RenguinFlatpak::Install(argv[3], argv[4], output);
	else if (strcmp(operation, "remove") == 0 && argc == 4)
		status = RenguinFlatpak::Remove(argv[3], output);
	else if (strcmp(operation, "add-flathub") == 0 && argc <= 4) {
		status = RenguinFlatpak::AddFlathub(argc == 4 ? argv[3] : NULL,
			output);
	} else {
		fprintf(stderr, "RenguinManager --flatpak: unknown operation or "
			"arguments\n");
		return 2;
	}
	for (size_t i = 0; i < apps.size(); i++) {
		printf("%s\t%s\t%s\n", apps[i].id.String(), apps[i].name.String(),
			apps[i].origin.String());
	}
	if (apps.empty() || status != B_OK)
		fputs(output.String(), stdout);
	return status == B_OK ? 0 : 1;
}


int
main(int argc, char** argv)
{
	// R5 PR B: no BApplication, as for --display-scale (below)
	if (argc >= 2 && strcmp(argv[1], "--flatpak") == 0)
		return flatpak_command(argc, argv);
	if (argc == 2 && strcmp(argv[1], "--status") == 0) {
		BApplication app("application/x-vnd.Renga-RenguinManager-cli");
		print_status();
		return 0;
	}
	// batch 12: the display scale for Linux programs, from scripts and the
	// harness: "--display-scale" prints it, "--display-scale <S>
	// [<program>]" sets it (a program's own with 0 removed) and tells the
	// Wayland compositor, as the Settings and Programs tabs do. No
	// BApplication: a second one with this program's resources but
	// another signature stops in its constructor ("Signature in rsrc
	// doesn't match constructor arg"), and none is needed: the settings
	// file and a BMessenger with a synchronous reply work without one.
	if (argc >= 2 && strcmp(argv[1], "--display-scale") == 0) {
		if (argc == 2) {
			printf("scale\t%.3f\n", RenguinView::DisplayScale());
			return 0;
		}
		float scale = atof(argv[2]);
		if (argc == 4)
			return RenguinView::SetProgramDisplayScale(argv[3], scale)
				? 0 : 1;
		return RenguinView::SetDisplayScale(scale) ? 0 : 1;
	}
	BApplication app(kSignature);
	(new RenguinWindow())->Show();
	app.Run();
	return 0;
}
