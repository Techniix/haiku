/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	The Control Panel (roadmap F-28, batch 5): pages and the search.

	  control_panel.pages            every page is listed, in its category
	  control_panel.search_*         the search finds a setting by its name
	                                 and by a synonym, on the right page
	  control_panel.search_none      nothing for nonsense
	  control_panel.pages_order      the audit's tree: pages in order, with
	                                 their categories and plain titles
	  control_panel.page_aliases     former ids (input, keymap, memory) open
	                                 the pages they became
	  control_panel.search_newcomer_* a newcomer's words find the page
	                                 ("change wallpaper", "dark mode",
	                                 batch 21)
	  control_panel.search_ranked    "keyboard layout": Keymap first
	  control_panel.search_word_start "date" finds no "update"
	  control_panel.fit_<screen>     no page scrolls sideways at 12 to
	                                 24 pt on 1024x600 and 1280x800
	                                 (batch 21, Control Panel audit)
	  control_panel.keys_*           the search has the focus at start;
	                                 Down, Escape and Return in it; arrow
	                                 keys in the results only select
	                                 (batch 21, Control Panel audit)
	  control_panel.sidebar_*        the sidebar shows the open page (and
	                                 its first heading at start) and steps
	                                 over category headings
	  control_panel.window_search    the window's search lists the results
	  control_panel.window_page_*    the window shows a page, built in
	                                 (Displays, Audio, Streaming and privacy,
	                                 Boot and recovery, Devices and drivers)
	                                 or a preference's;
	                                 the built-in pages' controls are there
	  control_panel.streamer_mode    the Streaming page shows the streamer
	                                 mode file's state
	  control_panel.screenshots      search results and a page are saved by
	                                 the harness
	  control_panel.devices_columns  the Devices columns grow with the font
	                                 and each fits its title (12-24 pt)
	  control_panel.frame_remembered the window reopens at the size and place
	                                 it was left at
	  control_panel.frame_fitted     a saved frame too large for the screen
	                                 is fitted to it
	  control_panel.frame_grown_on_screen a window that grows after it
	                                 is shown (a frame saved at 12 pt,
	                                 opened at 24 pt) stays on the screen
	  control_panel.actions_*        a page that opens other programs has
	                                 one button per listed setting,
	                                 labelled with the setting; the four
	                                 empty pages have theirs; Key repeat is
	                                 on Keyboard (Control Panel audit
	                                 piece 6)
	  control_panel.displays_*       Screen started plainly opens Displays;
	                                 video decoding writes the setting;
	                                 brightness follows the driver; links
	                                 to the moved settings (audit piece 9)
	  control_panel.power_screen_off the screen-off time is written where
	                                 screen_blanker reads it (or the menu
	                                 is off without power saving modes)
	  control_panel.appearance_*     text size, window borders, scroll bar
	                                 arrows and LCD smoothing on
	                                 "Appearance"; Appearance opens it
	  control_panel.backgrounds_*    picture, placement, colour and
	                                 outlined labels on "Desktop
	                                 background"; Backgrounds opens it, and
	                                 its window for a folder
	  control_panel.screensaver_*    when the screen saver starts and which
	                                 one runs on "Screen saver", keeping
	                                 the screen-off time; ScreenSaver
	                                 opens it
	  control_panel.software_*       updates, HaikuDepot, protecting Renga's
	                                 packages and the repositories on
	                                 "Software and updates"; Repositories
	                                 opens it
	  control_panel.network_*        connections and their switches on
	                                 "Network" (the switch only with a
	                                 network device); Network opens it
	  control_panel.time_*           the hardware clock, internet time and
	                                 the Deskbar's clock on "Date and
	                                 time"; Time opens it, --update kept
	  control_panel.tracker_*        Tracker's options through Tracker on
	                                 "Files and desktop"; its preferences
	                                 open it
	  control_panel.deskbar_*        the running Deskbar's options and place
	                                 on "Deskbar"; its preferences open it
	  control_panel.notifications_*  on/off, duration, position and D-Bus on
	                                 "Notifications"; the app opens it
	  control_panel.mouse_*          speeds, primary button and focus mode on
	                                 "Mouse and touchpad"; Input opens it
	  control_panel.keyboard_*       layout, shortcut key and key repeat on
	                                 "Keyboard"; Keymap opens it (piece 11)
	  control_panel.storage_*        the swap file and mounting on "Storage
	                                 and memory"; VirtualMemory opens it
	                                 (piece 10b)
	  control_panel.new_pages_buttons E-mail accounts and File types and
	                                 translators open their apps (piece 10)
	  control_panel.workspace_grid   columns and rows on "Windows and
	                                 workspaces"
	  control_panel.boot_*           BootMenu started plainly opens the
	                                 "Startup and recovery" page, which has
	                                 every Boot menu setting; "--legacy"
	                                 opens the app (audit piece 8)
	  control_panel.legacy_*         Audio started plainly opens the Audio
	                                 page; "--legacy" starts the app; the
	                                 page's button and "Legacy settings"
	                                 open it (audit piece 7)
	  control_panel.buttons_*        each such button is in the window with
	                                 its label and program, and pressing
	                                 one starts that program

	The old preferences are unchanged; their own tests still run.
*/


#include <Application.h>
#include <Bitmap.h>
#include <ByteOrder.h>
#include <DataIO.h>
#include <Deskbar.h>
#include <Entry.h>
#include <File.h>
#include <FindDirectory.h>
#include <Directory.h>
#include <Font.h>
#include <MediaFiles.h>
#include <FormattingConventions.h>
#include <Input.h>
#include <InterfaceDefs.h>
#include <Menu.h>
#include <Messenger.h>
#include <Node.h>
#include <OS.h>
#include <NetworkInterface.h>
#include <NetworkRoster.h>
#include <Path.h>
#include <fs_attr.h>
#include <be_apps/Tracker/Background.h>
#include <ScrollBar.h>
#include <StringList.h>
#include <package/PackageRoster.h>
#include <Roster.h>
#include <Screen.h>
#include <Window.h>
#include <String.h>
#include <View.h>

#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <FindDirectory.h>

#include <algorithm>
#include <string>
#include <vector>

#include <ShortcutKeyStyle.h>
#include <streamer_mode.h>
#include <laptop_input_settings.h>
#include <synaptics_intertouch.h>
#include <net/if.h>
#include <syscalls.h>
#include <MutableLocaleRoster.h>

// libbe (input_globals.h)
status_t _restore_key_map_();


// libbe (headers/private/interface/InterfacePrivate.h)
namespace BPrivate {
void get_workspaces_layout(uint32* _columns, uint32* _rows);
void set_workspaces_layout(uint32 columns, uint32 rows);
}


#define SUITE "control_panel"

static const char* kApp = "/boot/system/apps/ControlPanel";
static const char* kSignature = "application/x-vnd.Renga-ControlPanel";
static const uint32 kMsgSearch = 'cpSr';
static const uint32 kMsgShowPage = 'cpPg';
static const uint32 kMsgTestState = 'cpSt';
static const uint32 kMsgTestKey = 'cpKy';
static const uint32 kMsgTestButton = 'cpBt';
static const uint32 kMsgTestColours = 'cpCl';
static int sFailures = 0;

extern void _set_system_font_(const char* which, font_family family,
	font_style style, float size);


static void
report(const char* name, bool pass, const char* format, ...)
{
	char detail[400];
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


static BString
run(const char* command, int* _status = NULL)
{
	BString output;
	FILE* pipe = popen(command, "r");
	if (pipe == NULL)
		return output;
	char buffer[1024];
	size_t bytes;
	while ((bytes = fread(buffer, 1, sizeof(buffer), pipe)) > 0)
		output.Append(buffer, bytes);
	int status = pclose(pipe);
	if (_status != NULL)
		*_status = status;
	return output;
}


//! The first result of \a text is on \a page.
static void
first_check(const char* name, const char* text, const char* page)
{
	BString command;
	command << kApp << " --search '" << text << "'";
	int status;
	BString output = run(command.String(), &status);
	BString wanted;
	wanted << page << "\t";
	bool first = output.StartsWith(wanted);
	output.ReplaceAll("\n", "; ");
	report(name, status == 0 && first, "\"%s\" first on %s: %s", text, page,
		output.String());
}


//! \a text finds something, and no result starts with \a bad1 or \a bad2.
static void
not_check(const char* name, const char* text, const char* bad1,
	const char* bad2)
{
	BString command;
	command << kApp << " --search '" << text << "'";
	int status;
	BString output = run(command.String(), &status);
	bool clean = !output.IsEmpty();
	int32 start = 0;
	while (start < output.Length()) {
		int32 end = output.FindFirst('\n', start);
		if (end < 0)
			end = output.Length();
		BString line;
		output.CopyInto(line, start, end - start);
		if (line.StartsWith(bad1) || line.StartsWith(bad2))
			clean = false;
		start = end + 1;
	}
	output.ReplaceAll("\n", "; ");
	report(name, status == 0 && clean, "\"%s\": %s", text, output.String());
}


static void
search_check(const char* name, const char* text, const char* page,
	const char* setting)
{
	BString command;
	command << kApp << " --search '" << text << "'";
	int status;
	BString output = run(command.String(), &status);
	BString wanted;
	wanted << page << "\t";
	bool found = false;
	int32 start = 0;
	while (start < output.Length()) {
		int32 end = output.FindFirst('\n', start);
		if (end < 0)
			end = output.Length();
		BString line;
		output.CopyInto(line, start, end - start);
		if (line.StartsWith(wanted) && line.FindFirst(setting) >= 0)
			found = true;
		start = end + 1;
	}
	output.ReplaceAll("\n", "; ");
	report(name, status == 0 && found, "\"%s\": %s", text,
		output.String());
}


/*!	Control Panel audit piece 4 (review 3, fix 1): no page scrolls
	sideways at 100 to 200 % (12 to 24 pt) on a 1024x600 or 1280x800
	screen. "ControlPanel --fit WxH" lays the window out for that screen
	at the current system font and prints "fits" or "hscroll" per page.
*/
static void
fit_checks()
{
	font_family plainFamily, boldFamily;
	font_style plainStyle, boldStyle;
	be_plain_font->GetFamilyAndStyle(&plainFamily, &plainStyle);
	be_bold_font->GetFamilyAndStyle(&boldFamily, &boldStyle);
	float plainSize = be_plain_font->Size();
	float boldSize = be_bold_font->Size();
	menu_info menu;
	get_menu_info(&menu);
	menu_info savedMenu = menu;

	const float kSizes[] = { 12.0f, 15.0f, 18.0f, 24.0f };
	const char* kScreens[] = { "1024x600", "1280x800" };
	// piece 4: the Devices columns from the font (each at least its title
	// plus margins; the Device column twice as wide at 24 pt as at 12)
	BString narrow;
	int columns = 0;
	float device12 = 0, device24 = 0;
	BString firstOutput;
	for (size_t screen = 0; screen < 2; screen++) {
		BString wide;
		int pages = 0;
		for (size_t s = 0; s < 4; s++) {
			_set_system_font_("plain", plainFamily, plainStyle, kSizes[s]);
			_set_system_font_("bold", boldFamily, boldStyle, kSizes[s]);
			menu.font_size = kSizes[s];
			set_menu_info(&menu);
			snooze(500000);
			BString command;
			command << kApp << " --fit " << kScreens[screen] << " 2>&1";
			BString output = run(command.String());
			if (screen == 0 && s == 0)
				firstOutput = output;
			int32 start = 0;
			while (start < output.Length()) {
				int32 end = output.FindFirst('\n', start);
				if (end < 0)
					end = output.Length();
				BString line;
				output.CopyInto(line, start, end - start);
				start = end + 1;
				char id[64];
				float width, max;
				int column;
				if (screen == 0 && sscanf(line.String(),
						"ControlPanel: column %d %f %f", &column, &width,
						&max) == 3) {
					columns++;
					if (width < max + kSizes[s])
						narrow << " " << column << "@" << (int)kSizes[s]
							<< "pt(" << (int)width << "<" << (int)max
							<< "+margins)";
					if (column == 0 && s == 0)
						device12 = width;
					if (column == 0 && s == 3)
						device24 = width;
				} else if (sscanf(line.String(), "ControlPanel: fits %63s %f %f",
						id, &width, &max) == 3) {
					pages++;
				} else if (sscanf(line.String(),
						"ControlPanel: hscroll %63s %f %f", id, &width,
						&max) == 3) {
					pages++;
					wide << " " << id << "@" << (int)kSizes[s] << "pt("
						<< (int)width << ">" << (int)max << ")";
				}
			}
		}
		BString name;
		name << "fit_" << kScreens[screen];
		report(name.String(), pages > 0 && wide.IsEmpty(),
			"%d page layouts at 12/15/18/24 pt; %s%s", pages,
			wide.IsEmpty() ? "none scrolls sideways" : "sideways:",
			wide.String());
	}

	report("devices_columns", columns > 0 && narrow.IsEmpty()
			&& device24 >= 1.8f * device12,
		"%d column layouts; Device %.0f at 12 pt, %.0f at 24 pt; %s%s",
		columns, device12, device24,
		narrow.IsEmpty() ? "every title fits" : "narrow:", narrow.String());
	if (columns == 0) {
		firstOutput.ReplaceAll("\n", " | ");
		printf("CE-INFO control_panel devices_columns: %s\n",
			firstOutput.String() + std::max((int32)0,
				firstOutput.Length() - 600));
	}

	_set_system_font_("plain", plainFamily, plainStyle, plainSize);
	_set_system_font_("bold", boldFamily, boldStyle, boldSize);
	set_menu_info(&savedMenu);
	snooze(1000000);
}


/*!	The Control Panel's window frame, by BWindow scripting. */
static BRect
window_frame(BMessenger& app)
{
	BMessage get(B_GET_PROPERTY);
	get.AddSpecifier("Frame");
	get.AddSpecifier("Window", (int32)0);
	BMessage reply;
	BRect frame;
	if (app.SendMessage(&get, &reply, 5000000, 5000000) != B_OK
		|| reply.FindRect("result", &frame) != B_OK)
		return BRect();
	return frame;
}


static BMessenger
launch_control_panel(team_id* _team)
{
	be_roster->Launch(kSignature, (BMessage*)NULL, _team);
	BMessenger messenger;
	for (int i = 0; i < 100 && !messenger.IsValid(); i++) {
		snooze(100000);
		messenger = BMessenger(kSignature);
	}
	snooze(2000000);
	return messenger;
}


static void
quit_control_panel(BMessenger& messenger, team_id team)
{
	messenger.SendMessage(B_QUIT_REQUESTED);
	for (int i = 0; i < 50 && BMessenger(kSignature).IsValid(); i++)
		snooze(100000);
	if (BMessenger(kSignature).IsValid() && team >= 0)
		kill(team, SIGKILL);
	snooze(300000);
}


static bool
same_frame(BRect a, BRect b)
{
	return fabsf(a.left - b.left) <= 1 && fabsf(a.top - b.top) <= 1
		&& fabsf(a.Width() - b.Width()) <= 1
		&& fabsf(a.Height() - b.Height()) <= 1;
}


/*!	Control Panel audit piece 4: the window comes back at the size and
	place it was left at, and a saved frame that no longer fits the screen
	is fitted to it. The settings file is restored afterwards.
*/
static void
frame_checks()
{
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Renga/ControlPanel");
	unlink(path.Path());

	team_id team = -1;
	BMessenger messenger = launch_control_panel(&team);
	BRect first = window_frame(messenger);
	BRect wanted(30, 60, 30 + first.Width(), 60 + first.Height() - 40);
	BMessage set(B_SET_PROPERTY);
	set.AddSpecifier("Frame");
	set.AddSpecifier("Window", (int32)0);
	set.AddRect("data", wanted);
	BMessage reply;
	messenger.SendMessage(&set, &reply, 5000000, 5000000);
	snooze(500000);
	BRect left = window_frame(messenger);
	quit_control_panel(messenger, team);

	messenger = launch_control_panel(&team);
	BRect again = window_frame(messenger);
	quit_control_panel(messenger, team);
	report("frame_remembered", first.IsValid() && same_frame(left, wanted)
			&& same_frame(again, wanted),
		"first %.0fx%.0f at %.0f,%.0f; left at %.0fx%.0f at %.0f,%.0f; "
		"reopened %.0fx%.0f at %.0f,%.0f", first.Width() + 1,
		first.Height() + 1, first.left, first.top, left.Width() + 1,
		left.Height() + 1, left.left, left.top, again.Width() + 1,
		again.Height() + 1, again.left, again.top);

	// a frame from a larger screen
	BMessage settings;
	settings.AddRect("frame", BRect(-500, -400, 4000, 3000));
	BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	settings.Flatten(&file);
	file.Unset();
	messenger = launch_control_panel(&team);
	BRect fitted = window_frame(messenger);
	quit_control_panel(messenger, team);
	BRect screen = BScreen().Frame();
	report("frame_fitted", fitted.IsValid() && screen.Contains(fitted)
			&& fitted.top > 0,
		"saved 4501x3401 at -500,-400; opened %.0fx%.0f at %.0f,%.0f on "
		"%.0fx%.0f", fitted.Width() + 1, fitted.Height() + 1, fitted.left,
		fitted.top, screen.Width() + 1, screen.Height() + 1);

	// piece 6 (found by the tour, then largefont): a small frame saved at
	// 12 pt, opened at 24 pt; the window grows after it is shown and must
	// stay on the screen
	font_family plainFamily, boldFamily;
	font_style plainStyle, boldStyle;
	be_plain_font->GetFamilyAndStyle(&plainFamily, &plainStyle);
	be_bold_font->GetFamilyAndStyle(&boldFamily, &boldStyle);
	float plainSize = be_plain_font->Size();
	float boldSize = be_bold_font->Size();
	BRect small(0, 0, 399, 299);
	small.OffsetTo(floorf((screen.Width() - small.Width()) / 2), 100);
	settings.MakeEmpty();
	settings.AddRect("frame", small);
	file.SetTo(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	settings.Flatten(&file);
	file.Unset();
	_set_system_font_("plain", plainFamily, plainStyle, 24);
	_set_system_font_("bold", boldFamily, boldStyle, 24);
	snooze(1000000);
	messenger = launch_control_panel(&team);
	snooze(2000000);
	BRect grown = window_frame(messenger);
	quit_control_panel(messenger, team);
	_set_system_font_("plain", plainFamily, plainStyle, plainSize);
	_set_system_font_("bold", boldFamily, boldStyle, boldSize);
	snooze(1000000);
	report("frame_grown_on_screen", grown.IsValid()
			&& screen.Contains(grown),
		"saved 400x300 at %.0f,%.0f (12 pt); at 24 pt %.0fx%.0f at "
		"%.0f,%.0f on %.0fx%.0f", small.left, small.top, grown.Width() + 1,
		grown.Height() + 1, grown.left, grown.top, screen.Width() + 1,
		screen.Height() + 1);
	unlink(path.Path());
}


static int32
control_value(BMessenger& app, const char* view)
{
	BMessage request(B_GET_PROPERTY);
	request.AddSpecifier("Value");
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", (int32)0);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 2000000, 2000000) != B_OK)
		return -1000;
	int32 value;
	return reply.FindInt32("result", &value) == B_OK ? value : -1000;
}


static bool
has_view(BMessenger& app, const char* view)
{
	BMessage request(B_GET_PROPERTY);
	request.AddSpecifier("Frame");
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", (int32)0);
	BMessage reply;
	BRect frame;
	return app.SendMessage(&request, &reply, 2000000, 2000000) == B_OK
		&& reply.FindRect("result", &frame) == B_OK;
}


static BString
show_page(BMessenger& app, const char* id)
{
	BMessage request(kMsgShowPage);
	request.AddString("id", id);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 5000000, 5000000) != B_OK)
		return "";
	return reply.GetString("page", "");
}


static BString
driver_settings_path(const char* name)
{
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, path,
			sizeof(path)) != B_OK)
		return "";
	BString result(path);
	result << "/kernel/drivers/" << name;
	return result;
}


static BString
file_text(const char* path)
{
	BString text;
	FILE* file = fopen(path, "r");
	if (file == NULL)
		return text;
	char buffer[512];
	size_t bytes;
	while ((bytes = fread(buffer, 1, sizeof(buffer), file)) > 0)
		text.Append(buffer, bytes);
	fclose(file);
	return text;
}


static void
write_text(const char* path, const char* text)
{
	FILE* file = fopen(path, "w");
	if (file != NULL) {
		fputs(text, file);
		fclose(file);
	}
}


/*!	M-22 item c: sets a laptop input check box through scripting and sends
	the message a click sends (scripting does not invoke a control).
*/
static void
click_switch(BMessenger& app, const char* view, uint32 what, int32 value)
{
	BMessage set(B_SET_PROPERTY);
	set.AddSpecifier("Value");
	set.AddSpecifier("View", view);
	set.AddSpecifier("Window", (int32)0);
	set.AddInt32("data", value);
	BMessage reply;
	app.SendMessage(&set, &reply, 2000000, 2000000);

	BMessage click(what);
	click.AddSpecifier("View", "laptopInput");
	click.AddSpecifier("Window", (int32)0);
	app.SendMessage(&click, &reply, 2000000, 2000000);
}


static void
choose_intertouch(BMessenger& app, int32 mode)
{
	BMessage click('lpIT');
	click.AddInt32("mode", mode);
	click.AddSpecifier("View", "laptopInput");
	click.AddSpecifier("Window", (int32)0);
	BMessage reply;
	app.SendMessage(&click, &reply, 2000000, 2000000);
}


/*!	M-22 item c: the laptop input switches on the "Mouse, keyboard and
	touchpad" page write the driver settings lines that the drivers read
	(through the same <laptop_input_settings.h> and <synaptics_intertouch.h>
	functions), keep the other lines of the file, and remove their line
	again when set back to the default. The drivers themselves need the
	hardware; this checks everything up to the file they read.
*/
static void
laptop_input_checks(BMessenger& app)
{
	struct {
		const char*	name;
		BString		path;
		BString		text;
		bool		existed;
	} files[] = {
		{ LAPTOP_INPUT_PTP_SETTINGS }, { LAPTOP_INPUT_ELAN_SETTINGS },
		{ LAPTOP_INPUT_HKEY_SETTINGS }, { SYNAPTICS_INTERTOUCH_SETTINGS }
	};
	for (size_t i = 0; i < B_COUNT_OF(files); i++) {
		files[i].path = driver_settings_path(files[i].name);
		files[i].existed = access(files[i].path.String(), F_OK) == 0;
		files[i].text = file_text(files[i].path.String());
		unlink(files[i].path.String());
	}
	BString kernelDrivers = driver_settings_path("");
	BString parent = driver_settings_path("..");
	mkdir(parent.String(), 0755);
	mkdir(kernelDrivers.String(), 0755);
	// a line of another option, which the switch must keep
	write_text(files[0].path.String(), "other_option 7\n");

	// the Mouse page since the audit's tree ("input" is an alias of it)
	BString shown = show_page(app, "mouse");
	snooze(800000);
	report("laptop_input_page", shown == "mouse"
			&& has_view(app, "laptopInput") && has_view(app, "interTouch")
			&& control_value(app, "precisionTouchpad") == 1
			&& control_value(app, "elanTouchpad") == 1
			&& control_value(app, "thinkpadKeys") == 1,
		"page \"%s\", box %s, switches %" B_PRId32 "/%" B_PRId32 "/%"
		B_PRId32 " (want 1/1/1: no settings lines)", shown.String(),
		has_view(app, "laptopInput") ? "present" : "missing",
		control_value(app, "precisionTouchpad"),
		control_value(app, "elanTouchpad"),
		control_value(app, "thinkpadKeys"));
	printf("CE-HOST screenshot control_panel_input\n");
	fflush(stdout);
	snooze(1500000);

	click_switch(app, "precisionTouchpad", 'lpPT', 0);
	click_switch(app, "elanTouchpad", 'lpEL', 0);
	click_switch(app, "thinkpadKeys", 'lpTP', 0);
	choose_intertouch(app, 2);
	snooze(300000);
	BString ptp = file_text(files[0].path.String());
	bool off = !laptop_input_setting(LAPTOP_INPUT_PTP_SETTINGS,
			LAPTOP_INPUT_PTP_PARAMETER, true)
		&& !laptop_input_setting(LAPTOP_INPUT_ELAN_SETTINGS,
			LAPTOP_INPUT_ELAN_PARAMETER, true)
		&& !laptop_input_setting(LAPTOP_INPUT_HKEY_SETTINGS,
			LAPTOP_INPUT_HKEY_PARAMETER, true)
		&& !synaptics_intertouch_wanted(true);
	BString shownPtp(ptp);
	shownPtp.ReplaceAll("\n", "; ");
	report("laptop_input_off", off
			&& ptp.FindFirst("other_option 7") >= 0
			&& ptp.FindFirst(LAPTOP_INPUT_PTP_PARAMETER " false") >= 0,
		"drivers would read %s; i2c_hid file: %s", off ? "off" : "on",
		shownPtp.String());

	choose_intertouch(app, 1);
	snooze(300000);
	bool always = synaptics_intertouch_wanted(false);
	choose_intertouch(app, 0);
	snooze(300000);
	bool automatic = access(files[3].path.String(), F_OK) != 0
		&& synaptics_intertouch_wanted(true)
		&& !synaptics_intertouch_wanted(false);
	report("laptop_input_intertouch", always && automatic,
		"On: %s; Automatic: %s", always ? "always" : "not always",
		automatic ? "file removed, the driver's default" : "not the default");

	click_switch(app, "precisionTouchpad", 'lpPT', 1);
	click_switch(app, "elanTouchpad", 'lpEL', 1);
	click_switch(app, "thinkpadKeys", 'lpTP', 1);
	snooze(300000);
	ptp = file_text(files[0].path.String());
	// on is the default: the line goes, the other option stays
	bool on = laptop_input_setting(LAPTOP_INPUT_PTP_SETTINGS,
			LAPTOP_INPUT_PTP_PARAMETER, true)
		&& ptp.FindFirst(LAPTOP_INPUT_PTP_PARAMETER) < 0
		&& access(files[1].path.String(), F_OK) != 0
		&& access(files[2].path.String(), F_OK) != 0;
	shownPtp = ptp;
	shownPtp.ReplaceAll("\n", "; ");
	report("laptop_input_on_again", on && ptp == "other_option 7\n",
		"lines %s; i2c_hid file: %s", on ? "removed" : "left",
		shownPtp.String());

	for (size_t i = 0; i < B_COUNT_OF(files); i++) {
		if (files[i].existed)
			write_text(files[i].path.String(), files[i].text.String());
		else
			unlink(files[i].path.String());
	}
}


//! The window's focus, page, sidebar selection and results.
static BMessage
window_state(BMessenger& app)
{
	BMessage request(kMsgTestState);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 5000000, 5000000) != B_OK)
		reply.MakeEmpty();
	return reply;
}


//! A key, as typed into the focused view (or into \a view first).
static void
press(BMessenger& app, char byte, const char* view = NULL)
{
	BMessage key(kMsgTestKey);
	key.AddInt8("byte", byte);
	if (view != NULL)
		key.AddString("view", view);
	app.SendMessage(&key);
	snooze(400000);
}


static BString
describe(const BMessage& state)
{
	BString text;
	text.SetToFormat("focus \"%s\", page \"%s\", sidebar \"%s\"%s (%s), "
		"%" B_PRId32 " results, selected %" B_PRId32,
		state.GetString("focus", "?"), state.GetString("page", "?"),
		state.GetString("sidebar", "?"),
		state.GetBool("sidebar_visible", false) ? " (visible)" : "",
		state.GetString("sidebar_geometry", ""),
		state.GetInt32("results", -1), state.GetInt32("result_selected", -1));
	return text;
}


/*!	Control Panel audit piece 3 (decision 8; reviews 2 and 3): the
	search has the focus at start, Command+F/Escape/Down/Return work in
	it, arrow keys in the results only select, the sidebar shows the open
	page and steps over category headings.
*/
static void
keyboard_checks(BMessenger& app)
{
	BMessage state = window_state(app);
	report("keys_focus_at_start", BString(state.GetString("focus", ""))
		== "search", "%s", describe(state).String());
	report("sidebar_heading_at_start", state.GetFloat("sidebar_top", -1)
			== 0 && state.GetBool("sidebar_visible", false),
		"top %g: %s", state.GetFloat("sidebar_top", -1),
		describe(state).String());

	BMessage request(kMsgSearch);
	request.AddString("text", "snap");
	BMessage reply;
	app.SendMessage(&request, &reply, 5000000, 5000000);
	show_page(app, "sounds");
	// a page shown by message clears nothing: search again
	app.SendMessage(&request, &reply, 5000000, 5000000);
	press(app, B_DOWN_ARROW);
	press(app, B_DOWN_ARROW);
	state = window_state(app);
	report("keys_arrows_select", BString(state.GetString("focus", ""))
			== "results" && state.GetInt32("result_selected", -1) == 1
			&& BString(state.GetString("page", "")) == "sounds",
		"Down twice from the search: %s", describe(state).String());

	press(app, B_ESCAPE);
	press(app, B_ENTER);
	state = window_state(app);
	report("keys_return_opens", BString(state.GetString("page", ""))
			== "workspaces"
			&& BString(state.GetString("focus", "")) == "search",
		"Escape, Return: %s", describe(state).String());

	press(app, B_ESCAPE);
	state = window_state(app);
	report("keys_escape_clears", state.GetInt32("results", -1) == 0,
		"Escape in the search: %s", describe(state).String());

	show_page(app, "sounds");
	snooze(300000);
	state = window_state(app);
	report("sidebar_follows_page", BString(state.GetString("sidebar", ""))
			== "System sounds" && state.GetBool("sidebar_visible", false),
		"page sounds: %s", describe(state).String());

	show_page(app, "streaming");
	press(app, B_UP_ARROW, "sidebar");
	state = window_state(app);
	// (piece 10: E-mail accounts is now the Network group's last page)
	report("sidebar_skips_category", BString(state.GetString("page", ""))
			== "mail" && BString(state.GetString("sidebar", ""))
			== "E-mail accounts",
		"Up from Streaming and privacy: %s", describe(state).String());
}


// #pragma mark - one button per setting (audit piece 6)


struct Action {
	BString	page;
	BString	setting;
	BString	label;
	BString	program;
};


//! "ControlPanel --actions": page, setting, button label and program.
static std::vector<Action>
list_actions(int* _status)
{
	BString output = run("/boot/system/apps/ControlPanel --actions",
		_status);
	std::vector<Action> actions;
	int32 start = 0;
	while (start < output.Length()) {
		int32 end = output.FindFirst('\n', start);
		if (end < 0)
			end = output.Length();
		BString line;
		output.CopyInto(line, start, end - start);
		start = end + 1;
		Action action;
		BString* fields[] = { &action.page, &action.setting, &action.label,
			&action.program };
		int32 from = 0;
		for (int32 field = 0; field < 4; field++) {
			int32 tab = line.FindFirst('\t', from);
			if (tab < 0)
				tab = line.Length();
			line.CopyInto(*fields[field], from, tab - from);
			from = tab + 1;
		}
		if (!action.page.IsEmpty())
			actions.push_back(action);
	}
	return actions;
}


static int32
count_actions(const std::vector<Action>& actions, const char* page)
{
	int32 count = 0;
	for (size_t i = 0; i < actions.size(); i++) {
		if (actions[i].page == page)
			count++;
	}
	return count;
}


/*!	Control Panel audit decision 5 (review 2 finding 2): the 21 pages that
	only list settings get a button per setting, labelled with the setting,
	where they had plain bullets and one "Open <program>…" button; Keymap,
	Printers, Screen saver and Sounds had no bullets at all.
*/
static void
actions_checks(const BString& pages)
{
	int status;
	std::vector<Action> actions = list_actions(&status);

	// the pages with controls of their own; every other page opens programs
	const char* kBuiltIn[] = { "displays", "audio", "renguin", "workspaces",
		"streaming", "devices", "boot", "power", "storage", "keyboard",
		"mouse", "notifications", "deskbar", "tracker", "time", "network",
		"software", "appearance", "backgrounds", "screensaver", "locale",
		"sounds" };
	BString missing;
	int32 listPages = 0;
	int32 start = 0;
	while (start < pages.Length()) {
		int32 tab = pages.FindFirst('\t', start);
		int32 next = pages.FindFirst('\n', start);
		if (tab < 0 || next < 0)
			break;
		BString id;
		pages.CopyInto(id, start, tab - start);
		start = next + 1;
		bool builtIn = false;
		for (size_t i = 0; i < sizeof(kBuiltIn) / sizeof(kBuiltIn[0]); i++) {
			if (id == kBuiltIn[i])
				builtIn = true;
		}
		if (builtIn)
			continue;
		listPages++;
		if (count_actions(actions, id.String()) == 0)
			missing << id << " ";
	}
	// (piece 10: + mail and filetypes; storage is built in)
	// (piece 11: keyboard, mouse, notifications, deskbar, tracker, time,
	// network and software are built in; A-25: appearance, backgrounds,
	// screensaver, locale, sounds)
	report("actions_every_page", status == 0 && listPages == 9
			&& missing.IsEmpty(),
		"exit %d, %" B_PRId32 " pages that open programs, %zu buttons; "
		"none on: %s", status, listPages, actions.size(),
		missing.IsEmpty() ? "-" : missing.String());

	// review 2, finding 2, fix 2: the pages that had no bullets (piece 11:
	// the Keyboard page has its own controls, and so no buttons)
	int32 keyboard = count_actions(actions, "keyboard");
	int32 printers = count_actions(actions, "printers");
	int32 screensaver = count_actions(actions, "screensaver");
	int32 sounds = count_actions(actions, "sounds");
	report("actions_empty_pages", keyboard == 0 && printers >= 3
			&& screensaver == 0 && sounds == 0,
				// (piece 10: "Turn the screen off" moved to Power; A-25:
				// the Screen saver page is built in, its password and
				// corners behind "Password, corners and more..."; so is
				// the System sounds page)
		"keyboard %" B_PRId32 " (built in), printers %" B_PRId32
		", screen saver %" B_PRId32 " (built in), sounds %" B_PRId32
		" (built in)", keyboard, printers, screensaver, sounds);

	// labelled with the setting, not "Open <program>…"; the program is there
	BString badLabels;
	BString badPrograms;
	for (size_t i = 0; i < actions.size(); i++) {
		const Action& action = actions[i];
		BPath program(action.program.String());
		BString named;
		named << "Open " << program.Leaf();
		if (action.label.IsEmpty() || action.label.StartsWith(named)
			|| !action.label.EndsWith("…")) {
			badLabels << action.page << ": \"" << action.label << "\"; ";
		}
		if (action.program.IsEmpty()
			|| access(action.program.String(), X_OK) != 0) {
			badPrograms << action.page << "/" << action.setting << ": \""
				<< action.program << "\"; ";
		}
	}
	report("actions_labels", !actions.empty() && badLabels.IsEmpty(), "%s",
		actions.empty() ? "no buttons"
			: badLabels.IsEmpty() ? "every label names its setting"
			: badLabels.String());
	report("actions_programs", !actions.empty() && badPrograms.IsEmpty(),
		"%s", actions.empty() ? "no buttons"
			: badPrograms.IsEmpty() ? "every program is installed"
			: badPrograms.String());

	// decision 3: Keyboard holds key repeat (piece 11: as sliders of its
	// own, keyboard_repeat), not Mouse
	bool onMouse = false;
	for (size_t i = 0; i < actions.size(); i++) {
		if (actions[i].setting == "Key repeat" && actions[i].page == "mouse")
			onMouse = true;
	}
	report("actions_key_repeat", !onMouse, "a Key repeat button on Mouse %d",
		onMouse);
}


//! The number of items a menu field's reply lists.
static int32
menu_item_count(const BMessage& reply)
{
	type_code type;
	int32 count = 0;
	if (reply.GetInfo("item", &type, &count) != B_OK)
		return 0;
	return count;
}


//! The window's button \a view; with \a invoke, it is pressed as well.
static BMessage
test_button(BMessenger& app, const char* view, bool invoke = false,
	int32 value = -1, const char* item = NULL)
{
	BMessage request(kMsgTestButton);
	request.AddString("view", view);
	request.AddBool("invoke", invoke);
	if (value >= 0)
		request.AddInt32("value", value);
	if (item != NULL)
		request.AddString("item", item);
	BMessage reply;
	if (app.SendMessage(&request, &reply, 5000000, 5000000) != B_OK)
		reply.MakeEmpty();
	return reply;
}


//! Waits up to 10 s for \a signature to run.
static bool
wait_running(const char* signature)
{
	for (int i = 0; i < 50; i++) {
		if (be_roster->IsRunning(signature))
			return true;
		snooze(200000);
	}
	return false;
}


static void
quit_program(const char* signature)
{
	BMessage quit(B_QUIT_REQUESTED);
	BMessenger(signature).SendMessage(&quit, (BHandler*)NULL, 1000000);
	for (int i = 0; i < 25 && be_roster->IsRunning(signature); i++)
		snooze(200000);
	// a program that does not quit (a modal alert blocking its
	// application thread) would be found by the next suite instead of a
	// fresh one: end it
	team_id team = be_roster->TeamFor(signature);
	if (team >= 0) {
		printf("CE-INFO control_panel: %s did not quit in 5 s, killed\n",
			signature);
		fflush(stdout);
		kill_team(team);
		for (int i = 0; i < 25 && be_roster->IsRunning(signature); i++)
			snooze(200000);
	}
}


/*!	Every button that --actions lists is on its page in the window, with
	that label and program; pressing "Keyboard layout" and "Key repeat" on
	the Keyboard page starts Keymap and Input.
*/
static void
button_checks(BMessenger& messenger)
{
	int status;
	std::vector<Action> actions = list_actions(&status);
	BString wrong;
	for (size_t i = 0; i < actions.size(); i++) {
		const Action& action = actions[i];
		BString shown = show_page(messenger, action.page.String());
		BMessage button = test_button(messenger, action.setting.String());
		bool found = button.GetBool("found", false);
		if (shown != action.page || !found
			|| !button.GetBool("enabled", false)
			|| action.label != button.GetString("label", "")
			|| action.program != button.GetString("target", "")) {
			wrong << action.page << "/" << action.setting << ": page \""
				<< shown << "\", found " << (found ? 1 : 0) << ", label \""
				<< button.GetString("label", "") << "\", program \""
				<< button.GetString("target", "") << "\"; ";
		}
	}
	report("buttons_in_window", !actions.empty() && wrong.IsEmpty(),
		"%zu buttons; %s", actions.size(), actions.empty() ? "none listed"
			: wrong.IsEmpty() ? "each on its page" : wrong.String());

	const struct {
		const char*	check;
		const char*	setting;
		const char*	signature;
		const char*	page;
	} kLaunches[] = {
		// (piece 11: the Keyboard page's settings are its own; two other
		// pages' buttons instead)
		{ "buttons_open_shortcuts", "Keyboard shortcuts",
			"application/x-vnd.Haiku-Shortcuts", "shortcuts" },
		// (piece 11: Mouse is built in too; Printers instead of Input)
		{ "buttons_open_printers", "Add a printer",
			"application/x-vnd.Be-PRNT", "printers" },
	};
	for (size_t i = 0; i < sizeof(kLaunches) / sizeof(kLaunches[0]); i++) {
		show_page(messenger, kLaunches[i].page);
		snooze(500000);
		bool before = be_roster->IsRunning(kLaunches[i].signature);
		BMessage button = test_button(messenger, kLaunches[i].setting, true);
		bool running = wait_running(kLaunches[i].signature);
		report(kLaunches[i].check, button.GetBool("found", false) && running
				&& !before,
			"\"%s\" found %d, %s running %d (before %d)",
			button.GetString("label", ""), button.GetBool("found", false),
			kLaunches[i].signature, running, before);
		if (!before)
			quit_program(kLaunches[i].signature);
	}
}


// #pragma mark - legacy apps (audit piece 7)


static const char* kAudioPath = "/boot/system/preferences/Audio";
static const char* kAudioSignature = "application/x-vnd.Renga-Audio";


static status_t
launch_path(const char* path, const char* argument)
{
	entry_ref ref;
	status_t status = get_ref_for_path(path, &ref);
	if (status != B_OK)
		return status;
	const char* arguments[] = { argument, NULL };
	return be_roster->Launch(&ref, argument != NULL ? 1 : 0,
		argument != NULL ? arguments : NULL);
}


static BMessenger
wait_control_panel()
{
	BMessenger messenger;
	for (int i = 0; i < 100 && !messenger.IsValid(); i++) {
		snooze(100000);
		messenger = BMessenger(kSignature);
	}
	snooze(2000000);
	return messenger;
}


/*!	Control Panel audit decision 6: Audio, whose settings the Audio page
	holds, opens that page when started plainly and runs as itself with
	"--legacy"; the page and the "Legacy settings" group open the app.
*/
static void
legacy_checks()
{
	quit_program(kAudioSignature);
	quit_program(kSignature);

	// a plain start: the Control Panel at the Audio page, Audio gone
	launch_path(kAudioPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool audioRuns = be_roster->IsRunning(kAudioSignature);
	report("legacy_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "audio" && !audioRuns,
		"Control Panel %s, page \"%s\", Audio %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		audioRuns ? "still running" : "not running");

	// the page's button starts the app itself
	BMessage button = test_button(messenger, "openLegacy_audio", true);
	bool started = wait_running(kAudioSignature);
	report("legacy_page_button", button.GetBool("found", false) && started,
		"\"%s\" found %d, Audio running %d", button.GetString("label", ""),
		button.GetBool("found", false), started);
	quit_program(kAudioSignature);

	// "Legacy settings": the app's card, without starting it
	BString shown = show_page(messenger, "legacy:Audio");
	state = window_state(messenger);
	BMessage open = test_button(messenger, "openLegacyApp");
	BMessage goTo = test_button(messenger, "goToPage");
	bool notStarted = !be_roster->IsRunning(kAudioSignature);
	report("legacy_group", shown == "legacy:Audio"
			&& BString(state.GetString("sidebar", "")) == "Audio"
			&& BString(open.GetString("label", "")) == "Open Audio\xE2\x80\xA6"
			&& open.GetBool("enabled", false)
			&& BString(goTo.GetString("label", "")).FindFirst("Audio") >= 0
			&& notStarted,
		"page \"%s\", sidebar \"%s\", buttons \"%s\" and \"%s\", Audio %s",
		shown.String(), state.GetString("sidebar", ""),
		open.GetString("label", ""), goTo.GetString("label", ""),
		notStarted ? "not started" : "started");
	printf("CE-HOST screenshot control_panel_legacy\n");
	fflush(stdout);
	snooze(1500000);
	quit_program(kSignature);

	// "--legacy": the app itself, no Control Panel
	launch_path(kAudioPath, "--legacy");
	started = wait_running(kAudioSignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("legacy_flag", started && !panel,
		"Audio running %d, Control Panel running %d", started, panel);
	quit_program(kAudioSignature);

	// the frame the Control Panel saved when it quit (main() puts back
	// the user's own afterwards)
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Renga/ControlPanel");
	unlink(path.Path());
}


// #pragma mark - Startup and recovery (audit piece 8)


static const char* kBootMenuPath = "/boot/system/preferences/BootMenu";
static const char* kBootMenuSignature = "application/x-vnd.Renga-BootMenu";


//! A value of "BootMenu --show" ("timeout", "default", "volume_system"...).
static BString
boot_setting(const char* key)
{
	BString shown = run("/boot/system/preferences/BootMenu --show");
	BString prefix(key);
	prefix << " ";
	int32 start = shown.FindFirst(prefix);
	if (start < 0)
		return "";
	start += prefix.Length();
	int32 end = shown.FindFirst("\n", start);
	BString value;
	shown.CopyInto(value, start, (end < 0 ? shown.Length() : end) - start);
	return value;
}


/*!	Control Panel audit piece 8: the "Startup and recovery" page has every
	setting of the Boot menu app, which opens that page when started
	plainly and its own window with "--legacy".
*/
static void
boot_checks()
{
	quit_program(kBootMenuSignature);
	quit_program(kSignature);
	// the settings as they were, put back at the end
	BString timeout = boot_setting("timeout");
	BString defaultName = boot_setting("default");
	BString volumeSystem = boot_setting("volume_system");
	run("/boot/system/preferences/BootMenu --set-timeout 0");
	run("/boot/system/preferences/BootMenu --set-volume-system on");

	// a plain start: the Control Panel at the page, no Boot menu window
	launch_path(kBootMenuPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool bootMenuRuns = be_roster->IsRunning(kBootMenuSignature);
	report("boot_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "boot"
			&& !bootMenuRuns,
		"Control Panel %s, page \"%s\", Boot menu %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		bootMenuRuns ? "running" : "not running");

	// the boot menu on, then its timeout
	BMessage timeoutOff = test_button(messenger, "menuTimeout");
	BMessage labelOff = test_button(messenger, "menuTimeoutLabel");
	BMessage show = test_button(messenger, "showMenu", true, 1);
	snooze(500000);
	BString shownTimeout = boot_setting("timeout");
	BMessage timeoutOn = test_button(messenger, "menuTimeout", true, 12);
	snooze(500000);
	BString setTimeout = boot_setting("timeout");
	report("boot_menu_timeout", show.GetBool("found", false)
			&& !timeoutOff.GetBool("enabled", true)
			&& shownTimeout == "5" && timeoutOn.GetBool("enabled", false)
			&& setTimeout == "12",
		"switch found %d; timeout enabled %d with the menu off, %d on; "
		"BootMenu --show: timeout %s after the switch (want 5), %s after 12",
		show.GetBool("found", false), timeoutOff.GetBool("enabled", true),
		timeoutOn.GetBool("enabled", false), shownTimeout.String(),
		setTimeout.String());

	// piece 12 (piece 8's polish item): the timeout's label greys with it
	BMessage labelOn = test_button(messenger, "menuTimeoutLabel");
	report("boot_timeout_label_greyed", labelOff.GetBool("found", false)
			&& !labelOff.GetBool("enabled", true)
			&& labelOn.GetBool("enabled", false),
		"label found %d; enabled %d with the menu off, %d on",
		labelOff.GetBool("found", false), labelOff.GetBool("enabled", true),
		labelOn.GetBool("enabled", false));

	// the default entry: this system first, chosen
	BMessage entries = test_button(messenger, "defaultEntry", false, -1,
		"Renga (this system)");
	snooze(300000);
	report("boot_default_entry", entries.GetBool("found", false)
			&& entries.GetBool("enabled", false)
			&& BString(entries.GetString("item", 0, "")) == "Renga (this system)"
			&& BString(entries.GetString("label", "")) == "Renga (this system)"
			&& boot_setting("default") == "renga",
		"found %d, enabled %d, first \"%s\", marked \"%s\", BootMenu: "
		"default %s", entries.GetBool("found", false),
		entries.GetBool("enabled", false), entries.GetString("item", 0, ""),
		entries.GetString("label", ""), boot_setting("default").String());

	// the system on each volume
	BMessage volume = test_button(messenger, "volumeSystem", true, 0);
	snooze(300000);
	report("boot_volume_system", volume.GetBool("found", false)
			&& boot_setting("volume_system") == "off",
		"found %d, BootMenu: volume_system %s (want off)",
		volume.GetBool("found", false),
		boot_setting("volume_system").String());

	// "Restart into" (not pressed: it restarts)
	BMessage restartInto = test_button(messenger, "restartInto");
	BMessage restart = test_button(messenger, "restartNow");
	report("boot_restart_into", restartInto.GetBool("found", false)
			&& BString(restartInto.GetString("item", 0, ""))
				== "Show the boot menu"
			&& restart.GetBool("found", false)
			&& restart.GetBool("enabled", false),
		"menu found %d, first \"%s\", Restart button found %d enabled %d",
		restartInto.GetBool("found", false),
		restartInto.GetString("item", 0, ""), restart.GetBool("found", false),
		restart.GetBool("enabled", false));
	printf("CE-HOST screenshot control_panel_boot\n");
	fflush(stdout);
	snooze(1500000);

	// "Restore defaults": the menu off, the volume system on
	BMessage defaults = test_button(messenger, "bootDefaults", true);
	snooze(1000000);
	BMessage after = test_button(messenger, "bootDefaults");
	report("boot_defaults", defaults.GetBool("found", false)
			&& boot_setting("timeout") == "0"
			&& boot_setting("volume_system") == "on"
			&& control_value(messenger, "showMenu") == 0
			&& !after.GetBool("enabled", true),
		"found %d; BootMenu: timeout %s, volume_system %s; switch %" B_PRId32
		", button enabled %d afterwards", defaults.GetBool("found", false),
		boot_setting("timeout").String(),
		boot_setting("volume_system").String(),
		control_value(messenger, "showMenu"), after.GetBool("enabled", true));

	// the page's button opens the Boot menu window
	BMessage legacy = test_button(messenger, "openLegacy_boot", true);
	bool started = wait_running(kBootMenuSignature);
	report("boot_legacy_button", legacy.GetBool("found", false) && started,
		"\"%s\" found %d, Boot menu running %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		started);
	quit_program(kBootMenuSignature);
	quit_program(kSignature);

	// "--legacy": the window, no Control Panel
	launch_path(kBootMenuPath, "--legacy");
	started = wait_running(kBootMenuSignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("boot_legacy_flag", started && !panel,
		"Boot menu running %d, Control Panel running %d", started, panel);
	quit_program(kBootMenuSignature);

	BString restore("/boot/system/preferences/BootMenu --set-timeout ");
	restore << (timeout.IsEmpty() ? "0" : timeout.String());
	run(restore.String());
	if (!defaultName.IsEmpty() && defaultName != "renga") {
		const char* argv[] = { kBootMenuPath, "--set-default",
			defaultName.String(), NULL };
		pid_t child = fork();
		if (child == 0) {
			execv(kBootMenuPath, (char* const*)argv);
			_exit(127);
		}
		int status;
		waitpid(child, &status, 0);
	}
	restore = "/boot/system/preferences/BootMenu --set-volume-system ";
	restore << (volumeSystem == "off" ? "off" : "on");
	run(restore.String());
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Renga/ControlPanel");
	unlink(path.Path());
}


// #pragma mark - Displays (audit piece 9)


static const char* kScreenPath = "/boot/system/preferences/Screen";
static const char* kScreenSignature = "application/x-vnd.Haiku-Screen";


//! Whether \a view is hidden, through scripting (-1: no answer).
static int
view_hidden(BMessenger& app, const char* view)
{
	BMessage request(B_GET_PROPERTY);
	request.AddSpecifier("Hidden");
	request.AddSpecifier("View", view);
	request.AddSpecifier("Window", (int32)0);
	BMessage reply;
	bool hidden;
	if (app.SendMessage(&request, &reply, 2000000, 2000000) != B_OK
		|| reply.FindBool("result", &hidden) != B_OK) {
		return -1;
	}
	return hidden ? 1 : 0;
}


static BString
read_text_file(const char* path, bool* _exists = NULL)
{
	BString text;
	BFile file(path, B_READ_ONLY);
	off_t size = 0;
	bool exists = file.InitCheck() == B_OK && file.GetSize(&size) == B_OK;
	if (exists && size > 0 && size < 65536) {
		char* buffer = text.LockBuffer(size + 1);
		ssize_t bytes = file.Read(buffer, size);
		text.UnlockBuffer(bytes > 0 ? bytes : 0);
	}
	if (_exists != NULL)
		*_exists = exists;
	return text;
}


/*!	Control Panel audit piece 9: the Displays page completed (video
	decoding, brightness; workspaces and the Wayland switches on their own
	pages), and Screen redirected to it.
*/
static void
displays_checks()
{
	quit_program(kScreenSignature);
	quit_program(kSignature);

	BPath videoPath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &videoPath);
	videoPath.Append("system/video_acceleration");
	bool videoExisted;
	BString videoBefore = read_text_file(videoPath.Path(), &videoExisted);
	uint32 columnsBefore;
	uint32 rowsBefore;
	BPrivate::get_workspaces_layout(&columnsBefore, &rowsBefore);

	// a plain start of Screen: the Displays page
	launch_path(kScreenPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool screenRuns = be_roster->IsRunning(kScreenSignature);
	report("displays_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "displays"
			&& !screenRuns,
		"Control Panel %s, page \"%s\", Screen %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		screenRuns ? "running" : "not running");

	// hardware video decoding writes system/video_acceleration
	BMessage off = test_button(messenger, "videoDecoding", false, -1,
		"Off (software only)");
	snooze(500000);
	BString writtenOff = read_text_file(videoPath.Path());
	BMessage automatic = test_button(messenger, "videoDecoding", false, -1,
		"Automatic");
	snooze(500000);
	BString writtenAuto = read_text_file(videoPath.Path());
	report("displays_video_decoding", off.GetBool("found", false)
			&& writtenOff.FindFirst("backend off") >= 0
			&& writtenAuto.FindFirst("backend auto") >= 0
			&& BString(automatic.GetString("label", "")) == "Automatic",
		"menu found %d (%s, %s...), \"Off\" wrote %s, \"Automatic\" wrote "
		"%s, marked \"%s\"", off.GetBool("found", false),
		off.GetString("item", 0, ""), off.GetString("item", 1, ""),
		writtenOff.FindFirst("backend off") >= 0 ? "backend off" : "no line",
		writtenAuto.FindFirst("backend auto") >= 0 ? "backend auto"
			: "no line", automatic.GetString("label", ""));

	// brightness: shown exactly when the driver has it
	float brightness;
	bool hasBrightness = BScreen().GetBrightness(&brightness) == B_OK;
	int hidden = view_hidden(messenger, "brightness");
	report("displays_brightness", hidden == (hasBrightness ? 0 : 1),
		"driver brightness %s, slider %s", hasBrightness ? "yes" : "no",
		hidden < 0 ? "not found" : hidden ? "hidden" : "shown");
	printf("CE-HOST screenshot control_panel_displays_completed\n");
	fflush(stdout);
	snooze(1500000);

	// the links to the pages that have workspaces and the Wayland switches
	BMessage toWorkspaces = test_button(messenger, "goToWorkspaces", true);
	snooze(500000);
	BString afterWorkspaces = window_state(messenger).GetString("page", "");
	show_page(messenger, "displays");
	BMessage toLinux = test_button(messenger, "goToLinux", true);
	snooze(500000);
	BString afterLinux = window_state(messenger).GetString("page", "");
	report("displays_moved_links", toWorkspaces.GetBool("found", false)
			&& afterWorkspaces == "workspaces" && toLinux.GetBool("found", false)
			&& afterLinux == "renguin" && has_view(messenger, "xwayland"),
		"workspaces link %d -> \"%s\", Linux link %d -> \"%s\", X11 switch "
		"%s", toWorkspaces.GetBool("found", false), afterWorkspaces.String(),
		toLinux.GetBool("found", false), afterLinux.String(),
		has_view(messenger, "xwayland") ? "there" : "missing");

	// the workspace grid on "Windows and workspaces"
	show_page(messenger, "workspaces");
	uint32 wantColumns = columnsBefore == 2 ? 3 : 2;
	BMessage columns = test_button(messenger, "workspaceColumns", true,
		wantColumns);
	snooze(1000000);
	uint32 columnsNow;
	uint32 rowsNow;
	BPrivate::get_workspaces_layout(&columnsNow, &rowsNow);
	report("workspace_grid", columns.GetBool("found", false)
			&& columnsNow == wantColumns
			&& has_view(messenger, "workspaceRows"),
		"columns spinner found %d, set %" B_PRIu32 ": the layout is %" B_PRIu32
		"x%" B_PRIu32 ", rows spinner %s", columns.GetBool("found", false),
		wantColumns, columnsNow, rowsNow,
		has_view(messenger, "workspaceRows") ? "there" : "missing");
	BPrivate::set_workspaces_layout(columnsBefore, rowsBefore);

	// the legacy app, from the page and with "--legacy"
	show_page(messenger, "displays");
	BMessage legacy = test_button(messenger, "openLegacy_displays", true);
	bool started = wait_running(kScreenSignature);
	report("displays_legacy_button", legacy.GetBool("found", false)
			&& started, "\"%s\" found %d, Screen running %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		started);
	quit_program(kScreenSignature);
	quit_program(kSignature);

	launch_path(kScreenPath, "--legacy");
	started = wait_running(kScreenSignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("displays_legacy_flag", started && !panel,
		"Screen running %d, Control Panel running %d", started, panel);
	quit_program(kScreenSignature);

	// put back what was there
	if (videoExisted) {
		BFile file(videoPath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		file.Write(videoBefore.String(), videoBefore.Length());
	} else
		unlink(videoPath.Path());
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Renga/ControlPanel");
	unlink(path.Path());
}


// #pragma mark - new pages (audit piece 10)


/*!	Control Panel audit piece 10: Power and screen off (the screen-off
	time in ScreenSaver_settings), E-mail accounts, File types and
	translators.
*/
static void
new_page_checks(BMessenger& messenger)
{
	BPath saverPath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &saverPath);
	saverPath.Append("ScreenSaver_settings");
	bool saverExisted;
	BString saverBefore = read_text_file(saverPath.Path(), &saverExisted);

	// the screen saver on (the harness turns it off), as a user would on
	// its page; the Power page follows the file
	{
		BMessage settings;
		BFile in(saverPath.Path(), B_READ_ONLY);
		if (in.InitCheck() != B_OK || settings.Unflatten(&in) != B_OK)
			settings.MakeEmpty();
		int32 flags = settings.GetInt32("timeflags", 0x0f) | 0x01;
		if (settings.ReplaceInt32("timeflags", flags) != B_OK)
			settings.AddInt32("timeflags", flags);
		BFile out(saverPath.Path(), B_READ_WRITE | B_CREATE_FILE
			| B_ERASE_FILE);
		settings.Flatten(&out);
	}
	BString shown = show_page(messenger, "power");
	snooze(1000000);
	bool capable = BScreen().DPMSCapabilites() != 0;
	BMessage field = test_button(messenger, "screenOff", false, -1,
		"After 10 minutes");
	snooze(500000);
	BMessage saved;
	BFile file(saverPath.Path(), B_READ_ONLY);
	bool read = file.InitCheck() == B_OK && saved.Unflatten(&file) == B_OK;
	int32 flags = saved.GetInt32("timeflags", 0);
	int32 total = saved.GetInt32("timefade", 0) + saved.GetInt32("timeoff", 0);
	bool written = read && (flags & 0x0e) != 0 && total == 600;
	BMessage never = test_button(messenger, "screenOff", false, -1, "Never");
	snooze(500000);
	BMessage savedNever;
	BFile neverFile(saverPath.Path(), B_READ_ONLY);
	bool neverWritten = neverFile.InitCheck() == B_OK
		&& savedNever.Unflatten(&neverFile) == B_OK
		&& (savedNever.GetInt32("timeflags", 0x0e) & 0x0e) == 0;
	// with no power saving modes (QEMU's driver may have none) the menu is
	// disabled and writes nothing
	report("power_screen_off", shown == "power" && field.GetBool("found", false)
			&& (capable ? field.GetBool("enabled", false) && written
				&& neverWritten && BString(never.GetString("label", ""))
					== "Never"
				: !field.GetBool("enabled", true)),
		"page \"%s\", menu found %d enabled %d, display %s; 10 minutes: "
		"flags 0x%" B_PRIx32 ", fade+off %" B_PRId32 " s (want 600); Never: "
		"DPMS flags %s", shown.String(), field.GetBool("found", false),
		field.GetBool("enabled", false), capable ? "can turn off"
			: "has no power saving modes", flags, total,
		neverWritten ? "cleared" : "not cleared");
	printf("CE-HOST screenshot control_panel_power\n");
	fflush(stdout);
	snooze(1500000);
	if (saverExisted) {
		BFile restore(saverPath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		restore.Write(saverBefore.String(), saverBefore.Length());
	} else
		unlink(saverPath.Path());

	shown = show_page(messenger, "mail");
	snooze(500000);
	BMessage accounts = test_button(messenger, "E-mail accounts");
	BString mailShown = shown;
	shown = show_page(messenger, "filetypes");
	snooze(500000);
	BMessage types = test_button(messenger, "What opens each kind of file");
	BMessage translators = test_button(messenger, "Translators");
	report("new_pages_buttons", mailShown == "mail" && shown == "filetypes"
			&& BString(accounts.GetString("target", ""))
				== "/boot/system/preferences/E-mail"
			&& BString(types.GetString("target", ""))
				== "/boot/system/preferences/FileTypes"
			&& BString(translators.GetString("target", ""))
				== "/boot/system/preferences/DataTranslations",
		"pages \"%s\" and \"%s\"; buttons open %s, %s, %s",
		mailShown.String(), shown.String(), accounts.GetString("target", "?"),
		types.GetString("target", "?"), translators.GetString("target", "?"));
}


// #pragma mark - storage and memory (audit piece 10b)


static const char* kVirtualMemoryPath
	= "/boot/system/preferences/VirtualMemory";
static const char* kVirtualMemorySignature
	= "application/x-vnd.Haiku-VirtualMemory";
// MountServer.h
static const uint32 kGetMountParams = 'gpms';
static const uint32 kSetMountParams = 'pmst';
static const char* kMountServer = "application/x-vnd.Haiku-mount_server";


static BMessage
mount_params()
{
	BMessage request(kGetMountParams);
	BMessage reply;
	BMessenger(kMountServer).SendMessage(&request, &reply, 2000000, 2000000);
	return reply;
}


/*!	Control Panel audit piece 10b: "Storage and memory" has the swap file
	(VirtualMemory's settings file) and the mount_server's settings;
	VirtualMemory opens the page when started plainly.
*/
static void
storage_checks()
{
	quit_program(kVirtualMemorySignature);
	quit_program(kSignature);
	BPath swapPath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &swapPath);
	swapPath.Append("kernel/drivers/virtual_memory");
	bool swapExisted;
	BString swapBefore = read_text_file(swapPath.Path(), &swapExisted);
	BMessage mountBefore = mount_params();

	launch_path(kVirtualMemoryPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool windowRuns = be_roster->IsRunning(kVirtualMemorySignature);
	report("storage_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "storage"
			&& !windowRuns,
		"Control Panel %s, page \"%s\", VirtualMemory %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		windowRuns ? "running" : "not running");

	// swap on, a size of its own: 128 MiB (the size is limited to 85 % of
	// the disk's free space, 393 MiB on the test image)
	test_button(messenger, "swapEnabled", true, 1);
	BMessage automatic = test_button(messenger, "swapAutomatic", true, 0);
	BMessage size = test_button(messenger, "swapSize", true, 128);
	snooze(500000);
	BString written = read_text_file(swapPath.Path());
	report("storage_swap_size", automatic.GetBool("found", false)
			&& size.GetBool("enabled", false)
			&& written.FindFirst("vm on\n") >= 0
			&& written.FindFirst("swap_auto no\n") >= 0
			&& written.FindFirst("swap_size 134217728\n") >= 0
			&& written.FindFirst("swap_volume_name ") >= 0,
		"automatic found %d, size enabled %d value %" B_PRId32 "; file: %s",
		automatic.GetBool("found", false), size.GetBool("enabled", false),
		size.GetInt32("value", -1), written.String());
	BMessage automaticOn = test_button(messenger, "swapAutomatic", true, 1);
	snooze(500000);
	written = read_text_file(swapPath.Path());
	BMessage sizeOff = test_button(messenger, "swapSize");
	report("storage_swap_automatic", written.FindFirst("swap_auto yes\n") >= 0
			&& !sizeOff.GetBool("enabled", true),
		"size enabled %d; file: %s", sizeOff.GetBool("enabled", true),
		written.String());

	// mounting: the mount_server's own settings
	BMessage inserted = test_button(messenger, "mountInserted", false, -1,
		"Don't mount");
	BMessage start = test_button(messenger, "mountAtStart", false, -1,
		"All disks");
	snooze(500000);
	BMessage params = mount_params();
	report("storage_automount", inserted.GetBool("found", false)
			&& inserted.GetBool("enabled", false)
			&& !params.GetBool("autoMountAll", true)
			&& !params.GetBool("autoMountAllBFS", true)
			&& params.GetBool("initialMountAll", false)
			&& !params.GetBool("initialMountRestore", true),
		"menus found %d/%d enabled %d, marked \"%s\"/\"%s\"; mount_server: "
		"autoMountAll %d autoMountAllBFS %d initialMountAll %d "
		"initialMountRestore %d", inserted.GetBool("found", false),
		start.GetBool("found", false), inserted.GetBool("enabled", false),
		inserted.GetString("label", ""), start.GetString("label", ""),
		params.GetBool("autoMountAll", true),
		params.GetBool("autoMountAllBFS", true),
		params.GetBool("initialMountAll", false),
		params.GetBool("initialMountRestore", true));
	printf("CE-HOST screenshot control_panel_storage\n");
	fflush(stdout);
	snooze(1500000);

	BMessage legacy = test_button(messenger, "openLegacy_storage", true);
	bool started = wait_running(kVirtualMemorySignature);
	report("storage_legacy_button", legacy.GetBool("found", false)
			&& started,
		"\"%s\" found %d, VirtualMemory running %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		started);
	quit_program(kVirtualMemorySignature);
	quit_program(kSignature);

	launch_path(kVirtualMemoryPath, "--legacy");
	started = wait_running(kVirtualMemorySignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("storage_legacy_flag", started && !panel,
		"VirtualMemory running %d, Control Panel running %d", started,
		panel);
	quit_program(kVirtualMemorySignature);

	// the settings as they were
	if (swapExisted) {
		BFile restore(swapPath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		restore.Write(swapBefore.String(), swapBefore.Length());
	} else
		unlink(swapPath.Path());
	if (!mountBefore.IsEmpty()) {
		mountBefore.what = kSetMountParams;
		BMessenger(kMountServer).SendMessage(&mountBefore);
	}
}


// #pragma mark - keyboard (audit piece 11)


static const char* kKeymapPath = "/boot/system/preferences/Keymap";
static const char* kKeymapSignature = "application/x-vnd.Haiku-Keymap";


//! The keymap in use as input_server has it.
static BPrivate::shortcut_key_style
shortcut_style_in_use()
{
	key_map* keys = NULL;
	char* chars = NULL;
	get_key_map(&keys, &chars);
	BPrivate::shortcut_key_style style = keys != NULL
		? BPrivate::get_shortcut_key_style(*keys) : BPrivate::SHORTCUT_KEYS_OTHER;
	free(keys);
	free(chars);
	return style;
}


//! A file's bytes (the keymap is binary: BString would stop at a 0).
static std::vector<char>
read_bytes(const char* path, bool* _exists)
{
	std::vector<char> bytes;
	BFile file(path, B_READ_ONLY);
	off_t size = 0;
	*_exists = file.InitCheck() == B_OK && file.GetSize(&size) == B_OK;
	if (*_exists && size > 0) {
		bytes.resize(size);
		if (file.ReadAt(0, bytes.data(), size) != size)
			bytes.clear();
	}
	return bytes;
}


static BString
keymap_name()
{
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Key_map");
	BString name;
	BNode(path.Path()).ReadAttrString("keymap:name", &name);
	return name;
}


/*!	Control Panel audit piece 11: the Keyboard page has the layout, the
	shortcut key and key repeat; Keymap opens it when started plainly.
*/
static void
keyboard_checks()
{
	quit_program(kKeymapSignature);
	quit_program(kSignature);
	BPath keymapPath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &keymapPath);
	keymapPath.Append("Key_map");
	bool keymapExisted;
	std::vector<char> keymapBefore = read_bytes(keymapPath.Path(),
		&keymapExisted);
	BString nameBefore = keymap_name();
	int32 rateBefore = 0;
	bigtime_t delayBefore = 0;
	get_key_repeat_rate(&rateBefore);
	get_key_repeat_delay(&delayBefore);

	launch_path(kKeymapPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool windowRuns = be_roster->IsRunning(kKeymapSignature);
	report("keyboard_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "keyboard"
			&& !windowRuns,
		"Control Panel %s, page \"%s\", Keymap %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		windowRuns ? "running" : "not running");

	// German, keeping the shortcut key in use (Ctrl first)
	test_button(messenger, "shortcutKey", false, -1,
		"Ctrl (as on Windows and Linux)");
	snooze(500000);
	BMessage layout = test_button(messenger, "keyboardLayout", false, -1,
		"German");
	snooze(1000000);
	BString name = keymap_name();
	BPrivate::shortcut_key_style style = shortcut_style_in_use();
	report("keyboard_layout", layout.GetBool("found", false)
			&& BString(layout.GetString("label", "")) == "German"
			&& name == "German" && style == BPrivate::SHORTCUT_KEYS_CTRL,
		"menu found %d, marked \"%s\"; Key_map \"%s\", shortcut key %s",
		layout.GetBool("found", false), layout.GetString("label", ""),
		name.String(), style == BPrivate::SHORTCUT_KEYS_CTRL ? "Ctrl"
			: style == BPrivate::SHORTCUT_KEYS_ALT ? "Alt" : "other");

	BMessage alt = test_button(messenger, "shortcutKey", false, -1,
		"Alt (as on Haiku and BeOS)");
	snooze(1000000);
	BPrivate::shortcut_key_style altStyle = shortcut_style_in_use();
	BString altName = keymap_name();
	test_button(messenger, "shortcutKey", false, -1,
		"Ctrl (as on Windows and Linux)");
	snooze(1000000);
	BPrivate::shortcut_key_style ctrlStyle = shortcut_style_in_use();
	report("keyboard_shortcut_key", alt.GetBool("found", false)
			&& altStyle == BPrivate::SHORTCUT_KEYS_ALT
			&& ctrlStyle == BPrivate::SHORTCUT_KEYS_CTRL
			&& altName == "German",
		"Alt: in use %d (want %d), layout \"%s\"; Ctrl: in use %d (want %d)",
		altStyle, BPrivate::SHORTCUT_KEYS_ALT, altName.String(), ctrlStyle,
		BPrivate::SHORTCUT_KEYS_CTRL);

	BMessage rate = test_button(messenger, "repeatRate", true, 150);
	BMessage delay = test_button(messenger, "repeatDelay", true, 700000);
	snooze(500000);
	int32 rateNow = 0;
	bigtime_t delayNow = 0;
	get_key_repeat_rate(&rateNow);
	get_key_repeat_delay(&delayNow);
	report("keyboard_repeat", rate.GetBool("found", false)
			&& delay.GetBool("found", false) && rateNow == 150
			&& delayNow == 750000,
		"rate %" B_PRId32 " (want 150), delay %" B_PRIdBIGTIME
		" (want 750000, Input's step)", rateNow, delayNow);
	printf("CE-HOST screenshot control_panel_keyboard\n");
	fflush(stdout);
	snooze(1500000);

	BMessage legacy = test_button(messenger, "openLegacy_keyboard", true);
	bool started = wait_running(kKeymapSignature);
	report("keyboard_legacy_button", legacy.GetBool("found", false)
			&& started,
		"\"%s\" found %d, Keymap running %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		started);
	quit_program(kKeymapSignature);
	quit_program(kSignature);

	launch_path(kKeymapPath, "--legacy");
	started = wait_running(kKeymapSignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("keyboard_legacy_flag", started && !panel,
		"Keymap running %d, Control Panel running %d", started, panel);
	quit_program(kKeymapSignature);

	// as it was
	set_key_repeat_rate(rateBefore);
	set_key_repeat_delay(delayBefore);
	if (keymapExisted) {
		BFile restore(keymapPath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		restore.Write(keymapBefore.data(), keymapBefore.size());
		if (!nameBefore.IsEmpty())
			restore.WriteAttrString("keymap:name", &nameBefore);
	} else
		unlink(keymapPath.Path());
	_restore_key_map_();
}


// #pragma mark - mouse (audit piece 11)


static const char* kInputPath = "/boot/system/preferences/Input";
static const char* kInputSignature = "application/x-vnd.Haiku-Input";


//! The first pointing device's name, as the Mouse page sets them all.
static BString
first_pointing_device()
{
	BList devices;
	BString name;
	if (get_input_devices(&devices) != B_OK)
		return name;
	for (int32 i = 0; i < devices.CountItems(); i++) {
		BInputDevice* device = (BInputDevice*)devices.ItemAt(i);
		if (name.IsEmpty() && device->Type() == B_POINTING_DEVICE)
			name = device->Name();
		delete device;
	}
	return name;
}


/*!	Control Panel audit piece 11: the Mouse page sets pointer speed,
	double-click speed, the primary button and the focus mode; Input opens
	it when started plainly.
*/
static void
mouse_checks()
{
	quit_program(kInputSignature);
	quit_program(kSignature);
	BString device = first_pointing_device();
	int32 speedBefore = 0;
	bigtime_t clickBefore = 0;
	mouse_map mapBefore;
	get_mouse_speed(device.String(), &speedBefore);
	get_click_speed(device.String(), &clickBefore);
	bool haveMap = get_mouse_map(device.String(), &mapBefore) == B_OK;
	mode_mouse modeBefore = mouse_mode();

	launch_path(kInputPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool windowRuns = be_roster->IsRunning(kInputSignature);
	report("mouse_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "mouse"
			&& !windowRuns,
		"Control Panel %s, page \"%s\", Input %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		windowRuns ? "running" : "not running");

	// 500 on Input's scale: 2^3 * 8192; double-click 600: 400000 us
	BMessage speed = test_button(messenger, "mouseSpeed", true, 500);
	BMessage click = test_button(messenger, "doubleClickSpeed", true, 600);
	snooze(500000);
	int32 speedNow = 0;
	bigtime_t clickNow = 0;
	get_mouse_speed(device.String(), &speedNow);
	get_click_speed(device.String(), &clickNow);
	report("mouse_speeds", !device.IsEmpty() && speed.GetBool("found", false)
			&& speedNow == 65536 && clickNow == 400000,
		"device \"%s\"; speed %" B_PRId32 " (want 65536), double-click %"
		B_PRIdBIGTIME " us (want 400000)", device.String(), speedNow,
		clickNow);

	BMessage right = test_button(messenger, "primaryButton", false, -1,
		"Right (left-handed)");
	snooze(500000);
	mouse_map map;
	get_mouse_map(device.String(), &map);
	bool swapped = map.button[0] == B_SECONDARY_MOUSE_BUTTON
		&& map.button[1] == B_PRIMARY_MOUSE_BUTTON;
	test_button(messenger, "primaryButton", false, -1, "Left");
	snooze(500000);
	get_mouse_map(device.String(), &map);
	bool back = map.button[0] == B_PRIMARY_MOUSE_BUTTON
		&& map.button[1] == B_SECONDARY_MOUSE_BUTTON;
	report("mouse_primary_button", right.GetBool("found", false) && swapped
			&& back,
		"Right: buttons swapped %d; Left: back %d", swapped, back);

	BMessage focus = test_button(messenger, "focusMode", false, -1,
		"Focus follows the pointer");
	snooze(500000);
	mode_mouse mode = mouse_mode();
	report("mouse_focus_mode", focus.GetBool("found", false)
			&& mode == B_FOCUS_FOLLOWS_MOUSE,
		"mode %d (want %d)", (int)mode, (int)B_FOCUS_FOLLOWS_MOUSE);
	set_mouse_mode(modeBefore);
	printf("CE-HOST screenshot control_panel_mouse\n");
	fflush(stdout);
	snooze(1500000);

	BMessage legacy = test_button(messenger, "openLegacy_mouse", true);
	bool started = wait_running(kInputSignature);
	report("mouse_legacy_button", legacy.GetBool("found", false) && started,
		"\"%s\" found %d, Input running %d", legacy.GetString("label", ""),
		legacy.GetBool("found", false), started);
	quit_program(kInputSignature);
	quit_program(kSignature);

	launch_path(kInputPath, "--legacy");
	started = wait_running(kInputSignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("mouse_legacy_flag", started && !panel,
		"Input running %d, Control Panel running %d", started, panel);
	quit_program(kInputSignature);

	// as it was
	if (!device.IsEmpty()) {
		set_mouse_speed(device.String(), speedBefore);
		set_click_speed(device.String(), clickBefore);
		if (haveMap)
			set_mouse_map(device.String(), &mapBefore);
	}
	set_mouse_mode(modeBefore);
}


// #pragma mark - notifications (audit piece 11)


static const char* kNotificationsPath
	= "/boot/system/preferences/Notifications";
static const char* kNotificationsSignature
	= "application/x-vnd.Haiku-Notifications";


static BMessage
notification_settings()
{
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("system/notifications");
	BMessage settings;
	BFile file(path.Path(), B_READ_ONLY);
	if (file.InitCheck() == B_OK)
		settings.Unflatten(&file);
	return settings;
}


/*!	Control Panel audit piece 11: the Notifications page writes the
	notification_server's settings (keeping the per-program entries) and
	the D-Bus switches; Notifications opens it when started plainly.
*/
static void
notifications_checks()
{
	quit_program(kNotificationsSignature);
	quit_program(kSignature);
	BPath settingsPath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &settingsPath);
	settingsPath.Append("system/notifications");
	bool settingsExisted;
	std::vector<char> settingsBefore = read_bytes(settingsPath.Path(),
		&settingsExisted);
	BPath busPath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &busPath);
	busPath.Append("Renga/dbus");
	bool busExisted;
	std::vector<char> busBefore = read_bytes(busPath.Path(), &busExisted);

	// a per-program entry the page must keep
	{
		BMessage settings = notification_settings();
		BMessage usage;
		usage.AddString("signature", "application/x-vnd.Renga-CPTest");
		settings.AddMessage("cptest_marker", &usage);
		BPath parent;
		settingsPath.GetParent(&parent);
		create_directory(parent.Path(), 0755);
		BFile file(settingsPath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		settings.Flatten(&file);
	}

	launch_path(kNotificationsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool windowRuns = be_roster->IsRunning(kNotificationsSignature);
	report("notifications_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "notifications"
			&& !windowRuns,
		"Control Panel %s, page \"%s\", Notifications %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		windowRuns ? "running" : "not running");

	test_button(messenger, "notificationsEnabled", true, 1);
	BMessage duration = test_button(messenger, "notificationDuration", true,
		20);
	BMessage position = test_button(messenger, "notificationPosition",
		false, -1, "Upper left");
	snooze(500000);
	BMessage saved = notification_settings();
	int32 where = saved.GetInt32("notification position", -1);
	report("notifications_settings", duration.GetBool("found", false)
			&& position.GetBool("found", false)
			&& saved.GetBool("auto-start", false)
			&& saved.GetInt32("timeout", -1) == 20
			&& where == (int32)(B_FOLLOW_TOP | B_FOLLOW_LEFT)
			&& saved.HasMessage("cptest_marker"),
		"auto-start %d, timeout %" B_PRId32 " (want 20), position 0x%"
		B_PRIx32 " (want 0x%x), other entries kept %d",
		saved.GetBool("auto-start", false), saved.GetInt32("timeout", -1),
		where, (unsigned)(B_FOLLOW_TOP | B_FOLLOW_LEFT),
		saved.HasMessage("cptest_marker"));

	BMessage busOff = test_button(messenger, "sessionBusNotifications", true,
		0);
	snooze(500000);
	BString bus = read_text_file(busPath.Path());
	BMessage busOn = test_button(messenger, "sessionBusNotifications", true,
		1);
	snooze(500000);
	BString busAgain = read_text_file(busPath.Path());
	report("notifications_dbus", busOff.GetBool("found", false)
			&& bus.FindFirst("notifications false") >= 0
			&& busAgain.FindFirst("notifications true") >= 0,
		"off: \"%s\"; on: \"%s\"", bus.String(), busAgain.String());
	printf("CE-HOST screenshot control_panel_notifications\n");
	fflush(stdout);
	snooze(1500000);

	BMessage legacy = test_button(messenger, "openLegacy_notifications",
		true);
	bool started = wait_running(kNotificationsSignature);
	report("notifications_legacy_button", legacy.GetBool("found", false)
			&& started,
		"\"%s\" found %d, Notifications running %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		started);
	quit_program(kNotificationsSignature);
	quit_program(kSignature);

	launch_path(kNotificationsPath, "--legacy");
	started = wait_running(kNotificationsSignature);
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("notifications_legacy_flag", started && !panel,
		"Notifications running %d, Control Panel running %d", started,
		panel);
	quit_program(kNotificationsSignature);

	// as it was
	const struct {
		BPath*				path;
		bool				existed;
		std::vector<char>*	bytes;
	} kRestore[] = {
		{ &settingsPath, settingsExisted, &settingsBefore },
		{ &busPath, busExisted, &busBefore },
	};
	for (size_t i = 0; i < 2; i++) {
		if (kRestore[i].existed) {
			BFile file(kRestore[i].path->Path(), B_WRITE_ONLY | B_CREATE_FILE
				| B_ERASE_FILE);
			file.Write(kRestore[i].bytes->data(), kRestore[i].bytes->size());
		} else
			unlink(kRestore[i].path->Path());
	}
}


// #pragma mark - deskbar (audit piece 11)


static const char* kDeskbarPrefsPath = "/boot/system/preferences/Deskbar";
static const char* kDeskbarSig = "application/x-vnd.Be-TSKB";


static BMessage
deskbar_settings()
{
	BMessage request('gset');
		// kMsgGetDeskbarSettings (DeskbarPrivate.h)
	BMessage reply;
	BMessenger(kDeskbarSig).SendMessage(&request, &reply, 2000000, 2000000);
	return reply;
}


//! Whether \a signature shows a window whose title has \a title in it.
static bool
app_window_shown(const char* signature, const char* title)
{
	BMessenger app(signature);
	for (int32 i = 0; i < 30; i++) {
		BMessage get(B_GET_PROPERTY);
		get.AddSpecifier("Title");
		get.AddSpecifier("Window", i);
		BMessage reply;
		const char* windowTitle;
		if (app.SendMessage(&get, &reply, 1000000, 1000000) != B_OK
			|| reply.FindString("result", &windowTitle) != B_OK)
			break;
		if (strstr(windowTitle, title) == NULL)
			continue;
		BMessage hidden(B_GET_PROPERTY);
		hidden.AddSpecifier("Hidden");
		hidden.AddSpecifier("Window", i);
		BMessage hiddenReply;
		bool isHidden = true;
		if (app.SendMessage(&hidden, &hiddenReply, 1000000, 1000000) == B_OK)
			hiddenReply.FindBool("result", &isHidden);
		if (!isHidden)
			return true;
	}
	return false;
}


static void
close_app_window(const char* signature, const char* title)
{
	BMessenger app(signature);
	for (int32 i = 0; i < 30; i++) {
		BMessage get(B_GET_PROPERTY);
		get.AddSpecifier("Title");
		get.AddSpecifier("Window", i);
		BMessage reply;
		const char* windowTitle;
		if (app.SendMessage(&get, &reply, 1000000, 1000000) != B_OK
			|| reply.FindString("result", &windowTitle) != B_OK)
			break;
		if (strstr(windowTitle, title) == NULL)
			continue;
		// the specifier sends it on to that window
		BMessage quit(B_QUIT_REQUESTED);
		quit.AddSpecifier("Window", i);
		app.SendMessage(&quit);
		break;
	}
}


static bool
deskbar_preferences_shown()
{
	return app_window_shown(kDeskbarSig, "preferences");
}


static void
close_deskbar_preferences()
{
	close_app_window(kDeskbarSig, "preferences");
}


/*!	Control Panel audit piece 11: the Deskbar page sets the running
	Deskbar's options; the Deskbar preferences opens it when started
	plainly.
*/
static void
deskbar_checks()
{
	quit_program(kSignature);
	// No Deskbar (the renga-* images' first-login phase has none, relay
	// A-24): the page says so and starts it
	if (be_roster->IsRunning(kDeskbarSig)) {
		BMessenger(kDeskbarSig).SendMessage(B_QUIT_REQUESTED);
		for (int i = 0; i < 40 && be_roster->IsRunning(kDeskbarSig); i++)
			snooze(250000);
	}
	{
		// the Deskbar preferences opens the page (deskbar_redirect)
		launch_path(kDeskbarPrefsPath, NULL);
		BMessenger panel = wait_control_panel();
		snooze(1000000);
		BMessage sort = test_button(panel, "sortRunningApps");
		BMessage location = test_button(panel, "deskbarLocation");
		BMessage start = test_button(panel, "startDeskbar", true);
		for (int i = 0; i < 40 && deskbar_settings().IsEmpty(); i++)
			snooze(250000);
		snooze(500000);
		BMessage after = test_button(panel, "sortRunningApps");
		report("deskbar_not_running", start.GetBool("found", false)
				&& !sort.GetBool("enabled", true)
				&& BString(location.GetString("shown", "")) == "Unavailable"
				&& !deskbar_settings().IsEmpty()
				&& after.GetBool("enabled", false),
			"start button found %d; switch enabled %d before, %d after; "
			"place \"%s\"; Deskbar answers %d", start.GetBool("found", false),
			sort.GetBool("enabled", true), after.GetBool("enabled", false),
			location.GetString("shown", ""), !deskbar_settings().IsEmpty());
		quit_program(kSignature);
	}
	BMessage before = deskbar_settings();
	deskbar_location locationBefore = BDeskbar().Location();
	bool expanded = BDeskbar().IsExpanded();

	launch_path(kDeskbarPrefsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool prefsShown = deskbar_preferences_shown();
	report("deskbar_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "deskbar"
			&& !prefsShown,
		"Control Panel %s, page \"%s\", the Deskbar's window %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		prefsShown ? "shown" : "not shown");

	bool sortBefore = before.GetBool("sortRunningApps", false);
	BMessage sort = test_button(messenger, "sortRunningApps", true,
		sortBefore ? 0 : 1);
	snooze(500000);
	bool sortNow = deskbar_settings().GetBool("sortRunningApps", sortBefore);
	BMessage restart = test_button(messenger, "showRestartInto", true, 0);
	snooze(500000);
	bool restartOff = !deskbar_settings().GetBool("showRestartInto", true);
	test_button(messenger, "showRestartInto", true, 1);
	snooze(500000);
	bool restartOn = deskbar_settings().GetBool("showRestartInto", false);
	report("deskbar_switches", !before.IsEmpty()
			&& sort.GetBool("found", false) && sortNow != sortBefore
			&& restart.GetBool("found", false) && restartOff && restartOn,
		"settings read %d; sort %d -> %d; Restart into off %d, on %d",
		!before.IsEmpty(), sortBefore, sortNow, restartOff, restartOn);
	test_button(messenger, "sortRunningApps", true, sortBefore ? 1 : 0);

	BMessage where = test_button(messenger, "deskbarLocation", false, -1,
		"Along the bottom");
	snooze(1000000);
	deskbar_location location = BDeskbar().Location();
	report("deskbar_location", where.GetBool("found", false)
			&& location == B_DESKBAR_BOTTOM,
		"menu found %d, location %d (want %d)", where.GetBool("found", false),
		(int)location, (int)B_DESKBAR_BOTTOM);
	printf("CE-HOST screenshot control_panel_deskbar\n");
	fflush(stdout);
	snooze(1500000);
	BDeskbar().SetLocation(locationBefore, expanded);
	snooze(500000);

	BMessage legacy = test_button(messenger, "openLegacy_deskbar", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = deskbar_preferences_shown();
	}
	report("deskbar_legacy_button", legacy.GetBool("found", false) && shown,
		"\"%s\" found %d, the Deskbar's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		shown);
	close_deskbar_preferences();
	quit_program(kSignature);
	snooze(500000);

	launch_path(kDeskbarPrefsPath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = deskbar_preferences_shown();
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("deskbar_legacy_flag", shown && !panel,
		"the Deskbar's window shown %d, Control Panel running %d", shown,
		panel);
	close_deskbar_preferences();
}


// #pragma mark - tracker (audit piece 11)


static const char* kTrackerPrefsPath = "/boot/system/preferences/Tracker";
static const char* kTrackerSig = "application/x-vnd.Be-TRAK";


static BMessage
tracker_settings()
{
	BMessage request('Tcpg');
		// BPrivate::kGetTrackerSettings (tracker_private.h)
	BMessage reply;
	BMessenger(kTrackerSig).SendMessage(&request, &reply, 2000000, 2000000);
	return reply;
}


/*!	Control Panel audit piece 11: the "Files and desktop" page sets
	Tracker's options through Tracker; the Tracker preferences opens it.
*/
static void
tracker_checks()
{
	quit_program(kSignature);
	// No Tracker (the renga-* images' first-login phase has none, relay
	// A-24): the page says so and starts it
	if (be_roster->IsRunning(kTrackerSig)) {
		BMessenger(kTrackerSig).SendMessage(B_QUIT_REQUESTED);
		for (int i = 0; i < 40 && be_roster->IsRunning(kTrackerSig); i++)
			snooze(250000);
	}
	{
		// the Tracker preferences opens the page (tracker_redirect)
		launch_path(kTrackerPrefsPath, NULL);
		BMessenger panel = wait_control_panel();
		snooze(1000000);
		BMessage first = test_button(panel, "foldersFirst");
		BMessage volumes = test_button(panel, "desktopVolumes");
		BMessage start = test_button(panel, "startTracker", true);
		for (int i = 0; i < 40 && tracker_settings().IsEmpty(); i++)
			snooze(250000);
		snooze(500000);
		BMessage after = test_button(panel, "foldersFirst");
		report("tracker_not_running", start.GetBool("found", false)
				&& !first.GetBool("enabled", true)
				&& BString(volumes.GetString("shown", "")) == "Unavailable"
				&& !tracker_settings().IsEmpty()
				&& after.GetBool("enabled", false),
			"start button found %d; switch enabled %d before, %d after; "
			"disks \"%s\"; Tracker answers %d", start.GetBool("found", false),
			first.GetBool("enabled", true), after.GetBool("enabled", false),
			volumes.GetString("shown", ""), !tracker_settings().IsEmpty());
		quit_program(kSignature);
	}
	BMessage before = tracker_settings();

	launch_path(kTrackerPrefsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool prefsShown = app_window_shown(kTrackerSig, "Tracker preferences");
	report("tracker_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "tracker"
			&& !prefsShown,
		"Control Panel %s, page \"%s\", Tracker's window %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		prefsShown ? "shown" : "not shown");

	// a plain switch, and one that greys another
	int32 firstBefore = before.GetInt32("foldersFirst", -1);
	BMessage first = test_button(messenger, "foldersFirst", true,
		firstBefore == 0 ? 1 : 0);
	snooze(500000);
	int32 firstNow = tracker_settings().GetInt32("foldersFirst", -1);
	int32 singleBefore = before.GetInt32("singleWindowBrowse", -1);
	test_button(messenger, "singleWindowBrowse", true, 0);
	snooze(500000);
	BMessage navigatorOff = test_button(messenger, "showNavigator");
	test_button(messenger, "singleWindowBrowse", true, 1);
	snooze(500000);
	BMessage navigatorOn = test_button(messenger, "showNavigator");
	report("tracker_switches", first.GetBool("found", false)
			&& firstBefore >= 0 && firstNow == (firstBefore == 0 ? 1 : 0)
			&& !navigatorOff.GetBool("enabled", true)
			&& navigatorOn.GetBool("enabled", false),
		"folders first %d -> %d; navigator enabled %d with single window "
		"off, %d on", (int)firstBefore, (int)firstNow,
		navigatorOff.GetBool("enabled", true),
		navigatorOn.GetBool("enabled", false));
	test_button(messenger, "foldersFirst", true, firstBefore);
	test_button(messenger, "singleWindowBrowse", true, singleBefore);

	bool volumesBefore = before.GetInt32("volumesOnDesktop", 0) != 0;
	BMessage volumes = test_button(messenger, "desktopVolumes", false, -1,
		volumesBefore ? "One Disks icon" : "An icon for each volume");
	snooze(1000000);
	BMessage after = tracker_settings();
	bool volumesNow = after.GetInt32("volumesOnDesktop", 0) != 0;
	BMessage shared = test_button(messenger, "sharedVolumesOnDesktop");
	report("tracker_desktop_volumes", volumes.GetBool("found", false)
			&& volumesNow != volumesBefore
			&& shared.GetBool("enabled", !volumesNow) == volumesNow,
		"volumes on the desktop %d -> %d; shared volumes enabled %d",
		volumesBefore, volumesNow, shared.GetBool("enabled", false));
	printf("CE-HOST screenshot control_panel_tracker\n");
	fflush(stdout);
	snooze(1500000);
	test_button(messenger, "desktopVolumes", false, -1,
		volumesBefore ? "An icon for each volume" : "One Disks icon");
	snooze(500000);

	BMessage legacy = test_button(messenger, "openLegacy_tracker", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kTrackerSig, "Tracker preferences");
	}
	report("tracker_legacy_button", legacy.GetBool("found", false) && shown,
		"\"%s\" found %d, Tracker's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	close_app_window(kTrackerSig, "Tracker preferences");
	quit_program(kSignature);
	snooze(1000000);

	launch_path(kTrackerPrefsPath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kTrackerSig, "Tracker preferences");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("tracker_legacy_flag", shown && !panel,
		"Tracker's window shown %d, Control Panel running %d", shown, panel);
	close_app_window(kTrackerSig, "Tracker preferences");
}


// #pragma mark - time (audit piece 11)


static const char* kTimePrefsPath = "/boot/system/preferences/Time";
static const char* kTimeSig = "application/x-vnd.Haiku-Time";


static void
put_bytes_back(const char* path, bool existed, const std::vector<char>& bytes)
{
	if (existed) {
		BFile file(path, B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
		file.Write(bytes.data(), bytes.size());
	} else
		unlink(path);
}


static BMessage
deskbar_clock()
{
	BMessage request('GCkS');
		// kGetClockSettings (src/apps/deskbar/TimeView.h)
	BMessage reply;
	BMessenger("application/x-vnd.Be-TSKB").SendMessage(&request, &reply,
		2000000, 2000000);
	return reply;
}


/*!	Control Panel audit piece 11: the "Date and time" page has the
	hardware clock's mode, setting the clock from the internet and the
	Deskbar's clock; Time opens it when started plainly.
*/
static void
time_checks()
{
	quit_program(kTimeSig);
	quit_program(kSignature);
	BPath settingsDir;
	find_directory(B_USER_SETTINGS_DIRECTORY, &settingsDir);
	BPath rtcPath(settingsDir.Path(), "RTC_time_settings");
	BPath ntpPath(settingsDir.Path(), "networktime settings");
	bool rtcExisted, ntpExisted;
	std::vector<char> rtcBefore = read_bytes(rtcPath.Path(), &rtcExisted);
	std::vector<char> ntpBefore = read_bytes(ntpPath.Path(), &ntpExisted);
	bool gmtBefore = false;
	_kern_get_real_time_clock_is_gmt(&gmtBefore);
	// the Deskbar's clock needs the Deskbar (none in the first-login
	// phase, relay A-24)
	if (!be_roster->IsRunning("application/x-vnd.Be-TSKB")) {
		be_roster->Launch("application/x-vnd.Be-TSKB");
		for (int i = 0; i < 40 && !deskbar_clock().HasBool("showClock"); i++)
			snooze(250000);
	}

	launch_path(kTimePrefsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool timeRunning = be_roster->IsRunning(kTimeSig);
	report("time_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "time"
			&& !timeRunning,
		"Control Panel %s, page \"%s\", Time %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		timeRunning ? "running" : "not running");

	// the hardware clock: UTC, then local time
	BMessage utc = test_button(messenger, "rtcMode", false, -1,
		"Universal time (UTC), as Linux uses");
	snooze(300000);
	bool gmtSet = false;
	_kern_get_real_time_clock_is_gmt(&gmtSet);
	bool fileGmt;
	std::vector<char> rtcNow = read_bytes(rtcPath.Path(), &fileGmt);
	fileGmt = fileGmt && std::string(rtcNow.begin(), rtcNow.end()) == "gmt";
	test_button(messenger, "rtcMode", false, -1, "Local time");
	snooze(300000);
	bool gmtLocal = true;
	_kern_get_real_time_clock_is_gmt(&gmtLocal);
	bool fileLocal;
	rtcNow = read_bytes(rtcPath.Path(), &fileLocal);
	fileLocal = fileLocal
		&& std::string(rtcNow.begin(), rtcNow.end()) == "local";
	report("time_rtc", utc.GetBool("found", false) && gmtSet && fileGmt
			&& !gmtLocal && fileLocal,
		"UTC: kernel %d, file %d; local: kernel %d, file %d", gmtSet,
		fileGmt, gmtLocal, fileLocal);
	_kern_set_real_time_clock_is_gmt(gmtBefore);
	put_bytes_back(rtcPath.Path(), rtcExisted, rtcBefore);

	// at startup: off, with a planted entry kept, then on
	{
		BMessage planted;
		planted.AddString("server", "cptest.example");
		planted.AddInt32("default server", 0);
		planted.AddBool("synchronize at boot", true);
		planted.AddBool("try all servers", false);
		BFile file(ntpPath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		planted.Flatten(&file);
	}
	snooze(2500000);
		// the page reads it again every 2 s
	BMessage off = test_button(messenger, "syncAtBoot", true, 0);
	snooze(300000);
	BMessage ntp;
	{
		BFile file(ntpPath.Path(), B_READ_ONLY);
		ntp.Unflatten(&file);
	}
	bool syncOff = !ntp.GetBool("synchronize at boot", true);
	bool kept = BString(ntp.GetString("server", "")) == "cptest.example"
		&& !ntp.GetBool("try all servers", true);
	test_button(messenger, "syncAtBoot", true, 1);
	snooze(300000);
	{
		BFile file(ntpPath.Path(), B_READ_ONLY);
		ntp.MakeEmpty();
		ntp.Unflatten(&file);
	}
	bool syncOn = ntp.GetBool("synchronize at boot", false);
	report("time_sync_at_boot", off.GetBool("found", false) && syncOff
			&& syncOn && kept,
		"off %d, on %d, server and \"try all\" kept %d", syncOff, syncOn,
		kept);
	put_bytes_back(ntpPath.Path(), ntpExisted, ntpBefore);

	// now: the button greys while Time --update runs and comes back, at
	// the latest after the page's 20 s limit (the harness has no internet)
	BMessage now = test_button(messenger, "syncNow", true);
	snooze(300000);
	BMessage during = test_button(messenger, "syncNow");
	bool back = false;
	for (int i = 0; i < 120 && !back; i++) {
		snooze(250000);
		back = test_button(messenger, "syncNow").GetBool("enabled", false);
	}
	report("time_sync_now", now.GetBool("found", false) && back,
		"found %d, enabled while asking %d, enabled again %d",
		now.GetBool("found", false), during.GetBool("enabled", true), back);

	// the Deskbar's clock: seconds on and off
	BMessage clockBefore = deskbar_clock();
	bool secondsBefore = clockBefore.GetBool("showSeconds", false);
	BMessage seconds = test_button(messenger, "showSeconds", true,
		secondsBefore ? 0 : 1);
	snooze(500000);
	bool secondsNow = deskbar_clock().GetBool("showSeconds", secondsBefore);
	// the same value again: the Deskbar's messages toggle, so the page
	// must not send one
	test_button(messenger, "showSeconds", true, secondsBefore ? 0 : 1);
	snooze(500000);
	bool secondsStill = deskbar_clock().GetBool("showSeconds", secondsBefore);
	printf("CE-HOST screenshot control_panel_time\n");
	fflush(stdout);
	snooze(1500000);
	test_button(messenger, "showSeconds", true, secondsBefore ? 1 : 0);
	snooze(500000);
	bool secondsAfter = deskbar_clock().GetBool("showSeconds", !secondsBefore);
	report("time_deskbar_clock", clockBefore.HasBool("showClock")
			&& seconds.GetBool("found", false)
			&& secondsNow != secondsBefore && secondsStill == secondsNow
			&& secondsAfter == secondsBefore,
		"clock read %d; seconds %d -> %d, same value again %d, back %d",
		clockBefore.HasBool("showClock"), secondsBefore, secondsNow,
		secondsStill, secondsAfter);

	BMessage legacy = test_button(messenger, "openLegacy_time", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kTimeSig, "Time");
	}
	report("time_legacy_button", legacy.GetBool("found", false) && shown,
		"\"%s\" found %d, Time's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	quit_program(kTimeSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kTimePrefsPath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kTimeSig, "Time");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("time_legacy_flag", shown && !panel,
		"Time's window shown %d, Control Panel running %d", shown, panel);
	quit_program(kTimeSig);

	// "--update" still syncs and exits, without a window or the page
	// (bounded: name lookups can take minutes without internet; exit 124
	// is timeout's, and still not the page)
	int status = -1;
	BString output = run("timeout 20 /boot/system/preferences/Time --update "
		"2>&1", &status);
	output.Trim();
	panel = be_roster->IsRunning(kSignature);
	report("time_update_flag", !panel && !be_roster->IsRunning(kTimeSig)
			&& (output.StartsWith("Synchronization successful")
				|| output.StartsWith("The following error")
				|| (output.IsEmpty() && WIFEXITED(status)
					&& WEXITSTATUS(status) == 124)),
		"exit %d, Control Panel running %d, \"%.60s\"", status, panel,
		output.String());
	put_bytes_back(ntpPath.Path(), ntpExisted, ntpBefore);
}


// #pragma mark - network (audit piece 11)


static const char* kNetworkPrefsPath = "/boot/system/preferences/Network";
static const char* kNetworkSig = "application/x-vnd.Haiku-Network";


/*!	Control Panel audit piece 11: the Network page shows each connection
	and turns it on or off; Network opens it when started plainly. Harness
	runs are offline (-nic none), so the switch is checked only when the
	VM has a network device (a run with QEMU's user network); otherwise
	the page must say that it found none.
*/
static void
network_checks()
{
	quit_program(kNetworkSig);
	quit_program(kSignature);
	BString device;
	{
		BNetworkRoster& roster = BNetworkRoster::Default();
		BNetworkInterface interface;
		uint32 cookie = 0;
		while (roster.GetNextInterface(&cookie, interface) == B_OK) {
			if ((interface.Flags() & IFF_LOOPBACK) == 0) {
				device = interface.Name();
				break;
			}
		}
	}

	launch_path(kNetworkPrefsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool networkRunning = be_roster->IsRunning(kNetworkSig);
	report("network_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "network"
			&& !networkRunning,
		"Control Panel %s, page \"%s\", Network %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		networkRunning ? "running" : "not running");

	BMessage none = test_button(messenger, "networkNone");
	if (device.IsEmpty()) {
		report("network_list", none.GetBool("found", false)
				&& none.GetBool("visible", false),
			"no network device in this VM (offline run); note shown %d: "
			"\"%s\"", none.GetBool("visible", false),
			none.GetString("label", ""));
		printf("CE-INFO control_panel: network_switch needs a network "
			"device (a run with QEMU's user network); not run\n");
	} else {
		BString shortName(device);
		shortName.RemoveFirst("/dev/net/");
		BString useName("useNetwork_");
		useName << shortName;
		BString stateName("networkState_");
		stateName << shortName;
		BMessage use = test_button(messenger, useName.String());
		BMessage stateNote = test_button(messenger, stateName.String());
		report("network_list", use.GetBool("found", false)
				&& use.GetInt32("value", 0) == 1
				&& stateNote.GetBool("found", false)
				&& !none.GetBool("visible", true),
			"%s: switch found %d, on %d; state \"%s\"; \"none\" note "
			"shown %d", device.String(), use.GetBool("found", false),
			(int)use.GetInt32("value", 0), stateNote.GetString("label", ""),
			none.GetBool("visible", true));

		test_button(messenger, useName.String(), true, 0);
		snooze(1000000);
		bool down = (BNetworkInterface(device.String()).Flags() & IFF_UP)
			== 0;
		BString offText = test_button(messenger, stateName.String())
			.GetString("label", "");
		printf("CE-HOST screenshot control_panel_network_off\n");
		fflush(stdout);
		snooze(1500000);
		test_button(messenger, useName.String(), true, 1);
		bool up = false;
		for (int i = 0; i < 40 && !up; i++) {
			snooze(250000);
			up = (BNetworkInterface(device.String()).Flags() & IFF_UP) != 0;
		}
		// just after: "Starting…" or connected, not "no cable"
		snooze(500000);
		BString onText = test_button(messenger, stateName.String())
			.GetString("label", "");
		report("network_switch", down && up && offText == "Off."
				&& !onText.StartsWith("No cable") && !onText.IsEmpty(),
			"off: down %d, state \"%s\"; on again %d, state \"%s\"", down,
			offText.String(), up, onText.String());
	}
	printf("CE-HOST screenshot control_panel_network\n");
	fflush(stdout);
	snooze(1500000);

	BMessage legacy = test_button(messenger, "openLegacy_network", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kNetworkSig, "Network");
	}
	report("network_legacy_button", legacy.GetBool("found", false) && shown,
		"\"%s\" found %d, Network's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	quit_program(kNetworkSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kNetworkPrefsPath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kNetworkSig, "Network");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("network_legacy_flag", shown && !panel,
		"Network's window shown %d, Control Panel running %d", shown, panel);
	quit_program(kNetworkSig);
}


// #pragma mark - software (audit piece 11)


static const char* kRepositoriesPath = "/boot/system/preferences/Repositories";
static const char* kRepositoriesSig = "application/x-vnd.Haiku-Repositories";
static const char* kHaikuDepotSig = "application/x-vnd.Haiku-HaikuDepot";
static const char* kGuardPath = "/boot/system/settings/package-boundary";


static BString
guard_file()
{
	bool exists;
	std::vector<char> bytes = read_bytes(kGuardPath, &exists);
	return BString(bytes.data(), bytes.size());
}


//! Sends Escape to the window of \a signature whose title has \a title.
static bool
press_escape_in(const char* signature, const char* title)
{
	BMessenger app(signature);
	for (int32 i = 0; i < 30; i++) {
		BMessage get(B_GET_PROPERTY);
		get.AddSpecifier("Title");
		get.AddSpecifier("Window", i);
		BMessage reply;
		const char* windowTitle;
		if (app.SendMessage(&get, &reply, 1000000, 1000000) != B_OK
			|| reply.FindString("result", &windowTitle) != B_OK)
			break;
		if (strstr(windowTitle, title) == NULL)
			continue;
		BMessage key(B_KEY_DOWN);
		key.AddInt8("byte", B_ESCAPE);
		key.AddString("bytes", "\x1b");
		key.AddInt32("raw_char", B_ESCAPE);
		key.AddInt32("key", 0x01);
		key.AddInt32("modifiers", 0);
		key.AddSpecifier("Window", i);
		return app.SendMessage(&key) == B_OK;
	}
	return false;
}


/*!	Control Panel audit piece 11: the "Software and updates" page opens
	the updater and HaikuDepot, has the package boundary's switch (turning
	it off asks, Cancel by default) and shows the repositories;
	Repositories opens it when started plainly.
*/
static void
software_checks()
{
	quit_program(kRepositoriesSig);
	quit_program(kSignature);
	bool guardExisted;
	std::vector<char> guardBefore = read_bytes(kGuardPath, &guardExisted);

	launch_path(kRepositoriesPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool reposRunning = be_roster->IsRunning(kRepositoriesSig);
	report("software_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "software"
			&& !reposRunning,
		"Control Panel %s, page \"%s\", Repositories %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		reposRunning ? "running" : "not running");

	// the switch follows the file (planted "off"), turns on, and asks
	// before turning off (Escape: Cancel, it stays on)
	{
		BFile file(kGuardPath, B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
		file.Write("guard off\n", 10);
	}
	snooze(2500000);
	BMessage shownOff = test_button(messenger, "rengaGuard");
	test_button(messenger, "rengaGuard", true, 1);
	snooze(500000);
	bool fileOn = guard_file().FindFirst("guard on") >= 0;
	test_button(messenger, "rengaGuard", true, 0);
	bool asked = false;
	for (int i = 0; i < 20 && !asked; i++) {
		snooze(250000);
		asked = app_window_shown(kSignature, "Protect Renga's packages");
	}
	printf("CE-HOST screenshot control_panel_software_guard\n");
	fflush(stdout);
	snooze(1500000);
	press_escape_in(kSignature, "Protect Renga's packages");
	snooze(1000000);
	bool alertGone = !app_window_shown(kSignature, "Protect Renga's packages");
	bool stillOn = guard_file().FindFirst("guard on") >= 0
		&& test_button(messenger, "rengaGuard").GetInt32("value", 0) == 1;
	report("software_guard", shownOff.GetBool("found", false)
			&& shownOff.GetInt32("value", 1) == 0 && fileOn && asked
			&& alertGone && stillOn,
		"planted off shown %d; on written %d; turning off asks %d, Escape "
		"closes %d and keeps it on %d",
		shownOff.GetInt32("value", 1) == 0, fileOn, asked, alertGone,
		stillOn);
	put_bytes_back(kGuardPath, guardExisted, guardBefore);

	// where software comes from: the configured repositories
	BPackageKit::BPackageRoster roster;
	BStringList names;
	roster.GetRepositoryNames(names);
	names.Sort();
	BString wanted;
	for (int32 i = 0; i < names.CountStrings(); i++) {
		if (!wanted.IsEmpty())
			wanted << ", ";
		wanted << names.StringAt(i);
	}
	BString shown = test_button(messenger, "softwareSources")
		.GetString("label", "");
	report("software_sources", !wanted.IsEmpty()
			&& shown.FindFirst(BString(": ") << wanted << ".") >= 0,
		"%" B_PRId32 " repositories; shown \"%s\"", names.CountStrings(),
		shown.String());
	printf("CE-HOST screenshot control_panel_software\n");
	fflush(stdout);
	snooze(1500000);

	// HaikuDepot asks once whether it may send usage data, in a modal
	// alert that blocks its application thread (so it does not quit, and
	// renga_depot_test later found it blocked instead of a fresh one):
	// answer it beforehand (No), as renga_depot_test does
	{
		BPath path;
		find_directory(B_USER_SETTINGS_DIRECTORY, &path, true);
		path.Append("HaikuDepot");
		create_directory(path.Path(), 0755);
		path.Append("main_settings");
		BMessage settings;
		BFile file(path.Path(), B_READ_WRITE | B_CREATE_FILE);
		settings.Unflatten(&file);
		if (!settings.HasBool("can share anonymous usage data")) {
			settings.AddBool("can share anonymous usage data", false);
			file.Seek(0, SEEK_SET);
			file.SetSize(0);
			settings.Flatten(&file);
		}
	}
	BMessage updates = test_button(messenger, "checkUpdates");
	BMessage depot = test_button(messenger, "getSoftware", true);
	bool depotUp = false;
	for (int i = 0; i < 40 && !depotUp; i++) {
		snooze(250000);
		depotUp = be_roster->IsRunning(kHaikuDepotSig);
	}
	// it answers and quits when asked (not blocked by a question)
	BMessenger depotApp(kHaikuDepotSig);
	BMessage quitDepot(B_QUIT_REQUESTED);
	BMessage reply;
	bool answers = depotApp.SendMessage(&quitDepot, &reply, 5000000,
		5000000) == B_OK;
	// On its first run HaikuDepot fills its local repository caches and
	// only quits once that is done (it asks itself again every 5 s): that
	// took longer than 5 s under the renga-raw load (batch 21 sweep, run
	// 20261218-035545), so allow 30 s
	bigtime_t quitStart = system_time();
	while (system_time() - quitStart < 30000000
		&& be_roster->IsRunning(kHaikuDepotSig)) {
		snooze(200000);
	}
	bool depotQuit = !be_roster->IsRunning(kHaikuDepotSig);
	double quitSeconds = (system_time() - quitStart) / 1e6;
	quit_program(kHaikuDepotSig);
	report("software_buttons", updates.GetBool("found", false)
			&& depot.GetBool("found", false) && depotUp && answers
			&& depotQuit,
		"\"%s\" found %d; \"%s\" found %d, HaikuDepot running %d, "
		"answered %d, quit when asked %d (after %.1f s, at most 30 s)",
		updates.GetString("label", ""), updates.GetBool("found", false),
		depot.GetString("label", ""), depot.GetBool("found", false), depotUp,
		answers, depotQuit, quitSeconds);

	BMessage legacy = test_button(messenger, "openLegacy_software", true);
	bool shownWindow = false;
	for (int i = 0; i < 20 && !shownWindow; i++) {
		snooze(250000);
		shownWindow = app_window_shown(kRepositoriesSig, "Repositories");
	}
	report("software_legacy_button", legacy.GetBool("found", false)
			&& shownWindow,
		"\"%s\" found %d, Repositories' window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		shownWindow);
	quit_program(kRepositoriesSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kRepositoriesPath, "--legacy");
	shownWindow = false;
	for (int i = 0; i < 20 && !shownWindow; i++) {
		snooze(250000);
		shownWindow = app_window_shown(kRepositoriesSig, "Repositories");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("software_legacy_flag", shownWindow && !panel,
		"Repositories' window shown %d, Control Panel running %d",
		shownWindow, panel);
	quit_program(kRepositoriesSig);
}


// #pragma mark - appearance (Q-23)


static const char* kAppearancePath = "/boot/system/preferences/Appearance";
static const char* kAppearanceSig = "application/x-vnd.Haiku-Appearance";

extern void _set_system_font_(const char* which, font_family family,
	font_style style, float size);
extern void set_subpixel_antialiasing(bool subpix);
extern status_t get_subpixel_antialiasing(bool* subpix);


//! app_server's saved system fonts
static BMessage
saved_fonts()
{
	BMessage fonts;
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("system/app_server/fonts");
	BFile file(path.Path(), B_READ_ONLY);
	fonts.Unflatten(&file);
	return fonts;
}


/*!	Control Panel audit (Q-23, working answer A): the Appearance page has
	the text size, window borders, scroll bar arrows and LCD smoothing;
	Appearance opens it when started plainly.
*/
static void
appearance_checks()
{
	quit_program(kAppearanceSig);
	quit_program(kSignature);
	BMessage fontsBefore = saved_fonts();
	menu_info menuBefore;
	get_menu_info(&menuBefore);
	scroll_bar_info arrowsBefore;
	get_scroll_bar_info(&arrowsBefore);
	bool subpixelBefore = false;
	get_subpixel_antialiasing(&subpixelBefore);

	launch_path(kAppearancePath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool appearanceRunning = be_roster->IsRunning(kAppearanceSig);
	report("appearance_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "appearance"
			&& !appearanceRunning,
		"Control Panel %s, page \"%s\", Appearance %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		appearanceRunning ? "running" : "not running");

	// text size: 14 points for the plain, bold and fixed fonts
	float plainBefore = fontsBefore.GetFloat("plain size", 0);
	BMessage sizeBefore = test_button(messenger, "textSize");
	BMessage size = test_button(messenger, "textSize", false, -1,
		"14 points");
	snooze(1000000);
	BMessage fontsNow = saved_fonts();
	float plainNow = fontsNow.GetFloat("plain size", 0);
	float boldNow = fontsNow.GetFloat("bold size", 0);
	float fixedNow = fontsNow.GetFloat("fixed size", 0);
	bool familyKept = BString(fontsNow.GetString("plain family", ""))
		== fontsBefore.GetString("plain family", "-");
	printf("CE-HOST screenshot control_panel_appearance\n");
	fflush(stdout);
	snooze(1500000);
	report("appearance_text_size", size.GetBool("found", false)
			&& BString(sizeBefore.GetString("label", "")).StartsWith(
				BString() << (int)plainBefore << " ")
			&& plainNow == 14 && boldNow == 14 && fixedNow == 14
			&& familyKept,
		"shown before \"%s\" (saved %g); after: plain %g, bold %g, fixed "
		"%g, family kept %d", sizeBefore.GetString("label", ""), plainBefore,
		plainNow, boldNow, fixedNow, familyKept);
	const char* kWhich[] = { "plain", "bold", "fixed" };
	for (size_t i = 0; i < sizeof(kWhich) / sizeof(kWhich[0]); i++) {
		BString familyKey(kWhich[i]), styleKey(kWhich[i]), sizeKey(kWhich[i]);
		familyKey << " family";
		styleKey << " style";
		sizeKey << " size";
		font_family family;
		font_style style;
		strlcpy(family, fontsBefore.GetString(familyKey.String(), ""),
			sizeof(family));
		strlcpy(style, fontsBefore.GetString(styleKey.String(), ""),
			sizeof(style));
		if (family[0] != '\0') {
			_set_system_font_(kWhich[i], family, style,
				fontsBefore.GetFloat(sizeKey.String(), 12));
		}
	}
	_set_system_font_("menu", menuBefore.f_family, menuBefore.f_style,
		menuBefore.font_size);

	// scroll bar arrows and LCD smoothing
	BMessage arrows = test_button(messenger, "scrollArrows", false, -1,
		arrowsBefore.double_arrows ? "One at each end" : "Two at each end");
	snooze(300000);
	scroll_bar_info arrowsNow;
	get_scroll_bar_info(&arrowsNow);
	BMessage subpixel = test_button(messenger, "subpixelText", true,
		subpixelBefore ? 0 : 1);
	snooze(300000);
	bool subpixelNow = subpixelBefore;
	get_subpixel_antialiasing(&subpixelNow);
	BMessage borders = test_button(messenger, "windowBorders");
	report("appearance_look", arrows.GetBool("found", false)
			&& arrowsNow.double_arrows != arrowsBefore.double_arrows
			&& subpixel.GetBool("found", false)
			&& subpixelNow != subpixelBefore
			&& borders.GetBool("found", false)
			&& BString(borders.GetString("label", "")).Length() > 0,
		"double arrows %d -> %d; LCD smoothing %d -> %d; window borders "
		"\"%s\" of %d", arrowsBefore.double_arrows, arrowsNow.double_arrows,
		subpixelBefore, subpixelNow, borders.GetString("label", ""),
		(int)menu_item_count(borders));
	set_scroll_bar_info(&arrowsBefore);
	set_subpixel_antialiasing(subpixelBefore);

	BMessage legacy = test_button(messenger, "openLegacy_appearance", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kAppearanceSig, "Appearance");
	}
	report("appearance_legacy_button", legacy.GetBool("found", false)
			&& shown,
		"\"%s\" found %d, Appearance's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	quit_program(kAppearanceSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kAppearancePath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kAppearanceSig, "Appearance");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("appearance_legacy_flag", shown && !panel,
		"Appearance's window shown %d, Control Panel running %d", shown,
		panel);
	quit_program(kAppearanceSig);
}


// #pragma mark - desktop background (A-25)


static const char* kBackgroundsPath = "/boot/system/preferences/Backgrounds";
static const char* kBackgroundsSig = "application/x-vnd.Haiku-Backgrounds";


//! The Desktop folder's background attribute, raw (empty when unset)
static BString
desktop_background_raw()
{
	BPath path;
	find_directory(B_DESKTOP_DIRECTORY, &path);
	BNode node(path.Path());
	attr_info info;
	BString raw;
	if (node.GetAttrInfo(B_BACKGROUND_INFO, &info) == B_OK && info.size > 0) {
		char* buffer = raw.LockBuffer(info.size);
		node.ReadAttr(B_BACKGROUND_INFO, B_MESSAGE_TYPE, 0, buffer,
			info.size);
		raw.UnlockBuffer(info.size);
	}
	return raw;
}


static void
put_desktop_background(const BString& raw)
{
	BPath path;
	find_directory(B_DESKTOP_DIRECTORY, &path);
	BNode node(path.Path());
	if (raw.Length() == 0)
		node.RemoveAttr(B_BACKGROUND_INFO);
	else {
		node.WriteAttr(B_BACKGROUND_INFO, B_MESSAGE_TYPE, 0, raw.String(),
			raw.Length());
	}
	BMessenger(kTrackerSig).SendMessage(B_RESTORE_BACKGROUND_IMAGE);
}


static BMessage
desktop_background()
{
	BMessage info;
	BString raw = desktop_background_raw();
	if (raw.Length() > 0)
		info.Unflatten(raw.String());
	return info;
}


/*!	Control Panel audit (relay A-25): the Desktop background page has the
	picture, its placement, the colour and outlined labels, for every
	workspace; Backgrounds opens it when started plainly, and still opens
	its window for a folder (the Tracker add-on) and with "--legacy".
*/
static void
backgrounds_checks()
{
	quit_program(kBackgroundsSig);
	quit_program(kSignature);
	if (!be_roster->IsRunning(kTrackerSig)) {
		be_roster->Launch(kTrackerSig);
		for (int i = 0; i < 40 && tracker_settings().IsEmpty(); i++)
			snooze(250000);
	}
	BString rawBefore = desktop_background_raw();
	rgb_color colourBefore = BScreen().DesktopColor();

	launch_path(kBackgroundsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool backgroundsRunning = be_roster->IsRunning(kBackgroundsSig);
	report("backgrounds_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "backgrounds"
			&& !backgroundsRunning,
		"Control Panel %s, page \"%s\", Backgrounds %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		backgroundsRunning ? "running" : "not running");

	// a picture from the list, centred
	BMessage pictures = test_button(messenger, "backgroundPicture");
	BString first = pictures.GetString("item", 1, "");
	BString noneLabel = pictures.GetString("item", 0, "");
	if (first.Length() > 0) {
		test_button(messenger, "backgroundPicture", false, -1,
			first.String());
		snooze(500000);
		BMessage placement = test_button(messenger, "backgroundPlacement",
			false, -1, "Centred");
		snooze(500000);
		BMessage now = desktop_background();
		BString path = now.GetString(B_BACKGROUND_IMAGE, "");
		int32 workspaces = now.GetInt32(B_BACKGROUND_WORKSPACES, 0);
		int32 entries = 0;
		int32 value;
		while (now.FindInt32(B_BACKGROUND_WORKSPACES, entries, &value)
				== B_OK)
			entries++;
		BMessage shown = test_button(messenger, "backgroundPicture");
		printf("CE-HOST screenshot control_panel_backgrounds\n");
		fflush(stdout);
		snooze(1500000);
		report("backgrounds_picture", placement.GetBool("found", false)
				&& BString(BPath(path.String()).Leaf()).StartsWith(first)
				&& now.GetInt32(B_BACKGROUND_MODE, -1)
					== B_BACKGROUND_MODE_CENTERED
				&& entries == 1 && (uint32)workspaces == B_ALL_WORKSPACES
				&& BString(shown.GetString("label", "")) == first,
			"chose \"%s\" of %d: saved \"%s\", mode %d, %d entr%s for "
			"workspaces 0x%x; shown \"%s\"", first.String(),
			(int)menu_item_count(pictures), path.String(),
			(int)now.GetInt32(B_BACKGROUND_MODE, -1), (int)entries,
			entries == 1 ? "y" : "ies", (unsigned)workspaces,
			shown.GetString("label", ""));

		// none: only the colour; the placement is greyed
		test_button(messenger, "backgroundPicture", false, -1,
			noneLabel.String());
		snooze(500000);
		BMessage none = desktop_background();
		BMessage placementNone = test_button(messenger,
			"backgroundPlacement");
		report("backgrounds_none", BString(none.GetString(
				B_BACKGROUND_IMAGE, "-")).IsEmpty()
				&& !placementNone.GetBool("enabled", true),
			"\"%s\": saved \"%s\", placement enabled %d", noneLabel.String(),
			none.GetString(B_BACKGROUND_IMAGE, "-"),
			placementNone.GetBool("enabled", true));
	} else {
		printf("CE-INFO control_panel.backgrounds_picture: no pictures in "
			"the image's artwork folders; only \"%s\" listed\n",
			noneLabel.String());
	}

	// colour and outlined labels
	BMessage colour = test_button(messenger, "backgroundColour", false, -1,
		"Dark grey");
	snooze(500000);
	rgb_color colourNow = BScreen().DesktopColor();
	bool outlineBefore = desktop_background().GetBool(
		B_BACKGROUND_ERASE_TEXT, true);
	BMessage outline = test_button(messenger, "backgroundOutline", true,
		outlineBefore ? 0 : 1);
	snooze(500000);
	bool outlineNow = desktop_background().GetBool(B_BACKGROUND_ERASE_TEXT,
		outlineBefore);
	report("backgrounds_colour_outline", colour.GetBool("found", false)
			&& colourNow.red == 40 && colourNow.green == 40
			&& colourNow.blue == 44 && outline.GetBool("found", false)
			&& outlineNow != outlineBefore,
		"colour %d,%d,%d; outlined labels %d -> %d", colourNow.red,
		colourNow.green, colourNow.blue, outlineBefore, outlineNow);
	BScreen screen;
	for (int32 i = 0; i < count_workspaces(); i++)
		screen.SetDesktopColor(colourBefore, i, true);
	put_desktop_background(rawBefore);

	BMessage legacy = test_button(messenger, "openLegacy_backgrounds", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kBackgroundsSig, "Backgrounds");
	}
	report("backgrounds_legacy_button", legacy.GetBool("found", false)
			&& shown,
		"\"%s\" found %d, Backgrounds' window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	quit_program(kBackgroundsSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kBackgroundsPath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kBackgroundsSig, "Backgrounds");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("backgrounds_legacy_flag", shown && !panel,
		"Backgrounds' window shown %d, Control Panel running %d", shown,
		panel);
	quit_program(kBackgroundsSig);
	snooze(500000);

	// a folder, as Tracker's add-on sends it: the window, not the page
	BMessage refs(B_REFS_RECEIVED);
	entry_ref home;
	get_ref_for_path("/boot/home", &home);
	refs.AddRef("refs", &home);
	refs.AddRef("dir_ref", &home);
	entry_ref app;
	get_ref_for_path(kBackgroundsPath, &app);
	status_t status = be_roster->Launch(&app, &refs);
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kBackgroundsSig, "Backgrounds");
	}
	snooze(1000000);
	panel = be_roster->IsRunning(kSignature);
	report("backgrounds_folder", status == B_OK && shown && !panel,
		"launched with a folder: %s; Backgrounds' window shown %d, Control "
		"Panel running %d", strerror(status), shown, panel);
	quit_program(kBackgroundsSig);
	quit_program(kSignature);
}


// #pragma mark - screen saver (A-25)


static const char* kScreenSaverPath = "/boot/system/preferences/ScreenSaver";
static const char* kScreenSaverSig = "application/x-vnd.Haiku-ScreenSaver";
static const char* kScreenBlankerSig
	= "application/x-vnd.Haiku.screenblanker";



static BMessage
saver_settings()
{
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("ScreenSaver_settings");
	BMessage settings;
	BFile file(path.Path(), B_READ_ONLY);
	if (file.InitCheck() != B_OK || settings.Unflatten(&file) != B_OK)
		settings.MakeEmpty();
	return settings;
}


/*!	Control Panel audit (relay A-25): the Screen saver page has when the
	screen saver starts (or never) and which one runs; it keeps the moment
	the screen turns off (Power and screen off) where it was. ScreenSaver
	opens the page when started plainly.
*/
static void
screensaver_checks()
{
	quit_program(kScreenSaverSig);
	quit_program(kSignature);
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("ScreenSaver_settings");
	bool existed;
	std::vector<char> bytesBefore = read_bytes(path.Path(), &existed);

	// The checks turn the saver on with start times shorter than the time
	// the machine has been without input, so it would start at once and
	// blank the screen (and the screenshots) for the rest of the run. The
	// filter takes this port, which programs use to keep the saver from
	// starting, as activity; it goes away with the test.
	port_id inhibit = create_port(1, "renga:screen saver inhibit");

	// a known start: saver on after 15 min, the screen off 5 min later
	{
		BMessage settings = saver_settings();
		const char* kNames[] = { "timeflags", "timefade", "timeoff",
			"timesuspend", "timestandby" };
		const int32 kValues[] = { 0x0f, 900, 300, 300, 300 };
		for (int i = 0; i < 5; i++) {
			if (settings.ReplaceInt32(kNames[i], kValues[i]) != B_OK)
				settings.AddInt32(kNames[i], kValues[i]);
		}
		BFile file(path.Path(), B_READ_WRITE | B_CREATE_FILE | B_ERASE_FILE);
		settings.Flatten(&file);
	}

	launch_path(kScreenSaverPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool saverRunning = be_roster->IsRunning(kScreenSaverSig);
	report("screensaver_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "screensaver"
			&& !saverRunning,
		"Control Panel %s, page \"%s\", ScreenSaver %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		saverRunning ? "running" : "not running");

	// after 5 minutes: the screen still turns off 20 minutes in
	BMessage shownBefore = test_button(messenger, "saverStart");
	BMessage start = test_button(messenger, "saverStart", false, -1,
		"After 5 minutes");
	snooze(500000);
	BMessage now = saver_settings();
	int32 fade = now.GetInt32("timefade", 0);
	int32 off = now.GetInt32("timeoff", 0);
	int32 flags = now.GetInt32("timeflags", 0);
	BMessage modules = test_button(messenger, "saverModule");
	printf("CE-HOST screenshot control_panel_screensaver\n");
	fflush(stdout);
	snooze(1500000);
	report("screensaver_start", start.GetBool("found", false)
			&& BString(shownBefore.GetString("label", ""))
				== "After 15 minutes"
			&& fade == 300 && fade + off == 1200 && (flags & 0x01) != 0
			&& modules.GetBool("enabled", false),
		"shown before \"%s\"; after: start %d s, screen off %d s later "
		"(%d s in all), flags 0x%x; saver menu enabled %d",
		shownBefore.GetString("label", ""), (int)fade, (int)off,
		(int)(fade + off), (unsigned)flags, modules.GetBool("enabled", false));

	// the screen stays on for the screenshot and the rest of the run
	bool blanking = be_roster->IsRunning(kScreenBlankerSig);
	report("screensaver_screen_stays_on", inhibit >= 0 && !blanking,
		"inhibit port %s, screen blanker %s",
		inhibit >= 0 ? "held" : "not made",
		blanking ? "running" : "not running");

	// later than the screen turns off: the screen turns off with it
	test_button(messenger, "saverStart", false, -1, "After 30 minutes");
	snooze(500000);
	now = saver_settings();
	fade = now.GetInt32("timefade", 0);
	off = now.GetInt32("timeoff", -1);
	report("screensaver_after_screen_off", fade == 1800 && off == 0,
		"start %d s, screen off %d s later (the saver starts no later than "
		"the screen turns off)", (int)fade, (int)off);

	// which one: the first add-on after "Blackness"
	BString second = modules.GetString("item", 1, "");
	if (second.Length() > 0) {
		test_button(messenger, "saverModule", false, -1, second.String());
		snooze(500000);
		BString module = saver_settings().GetString("modulename", "-");
		BMessage shown = test_button(messenger, "saverModule");
		report("screensaver_module", module == second
				&& BString(shown.GetString("label", "")) == second,
			"chose \"%s\" of %d: saved \"%s\", shown \"%s\"", second.String(),
			(int)menu_item_count(modules), module.String(),
			shown.GetString("label", ""));
	} else {
		printf("CE-INFO control_panel.screensaver_module: no screen saver "
			"add-ons; only \"%s\"\n", modules.GetString("item", 0, ""));
	}

	// never: the flag off, the saver menu greyed, the note says why the
	// screen does not turn off either
	test_button(messenger, "saverStart", false, -1, "Never");
	snooze(500000);
	now = saver_settings();
	BMessage modulesNever = test_button(messenger, "saverModule");
	BMessage note = test_button(messenger, "saverNote");
	report("screensaver_never", (now.GetInt32("timeflags", 1) & 0x01) == 0
			&& !modulesNever.GetBool("enabled", true)
			&& BString(note.GetString("label", "")).FindFirst("turned off")
				>= 0,
		"flags 0x%x, saver menu enabled %d, note \"%s\"",
		(unsigned)now.GetInt32("timeflags", 1),
		modulesNever.GetBool("enabled", true), note.GetString("label", ""));
	put_bytes_back(path.Path(), existed, bytesBefore);

	BMessage legacy = test_button(messenger, "openLegacy_screensaver", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kScreenSaverSig, "ScreenSaver");
	}
	report("screensaver_legacy_button", legacy.GetBool("found", false)
			&& shown,
		"\"%s\" found %d, ScreenSaver's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	quit_program(kScreenSaverSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kScreenSaverPath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kScreenSaverSig, "ScreenSaver");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("screensaver_legacy_flag", shown && !panel,
		"ScreenSaver's window shown %d, Control Panel running %d", shown,
		panel);
	quit_program(kScreenSaverSig);
	put_bytes_back(path.Path(), existed, bytesBefore);
	delete_port(inhibit);
}


static const char* kLocalePath = "/boot/system/preferences/Locale";
static const char* kLocaleSig = "application/x-vnd.Haiku-Locale";


//! The locale settings as saved ("Locale settings").
static BMessage
locale_settings()
{
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Locale settings");
	BMessage settings;
	BFile file(path.Path(), B_READ_ONLY);
	settings.Unflatten(&file);
	return settings;
}


//! Sets the languages, formats and names preference here, so that running
//! programs (the Deskbar's clock) hear of it too.
static void
set_locale(const char* language, const char* conventions, bool names)
{
	BMessage languages;
	languages.AddString("language", language);
	BPrivate::MutableLocaleRoster::Default()->SetPreferredLanguages(
		&languages);
	BPrivate::MutableLocaleRoster::Default()->SetDefaultFormattingConventions(
		BFormattingConventions(conventions));
	BPrivate::MutableLocaleRoster::Default()
		->SetFilesystemTranslationPreferred(names);
}


/*!	Relay A-25: the Locale page has the language (the first preferred
	one), the formats, the 24-hour clock and translated names, with
	examples; Locale opens the page when started plainly.
*/
static void
locale_checks()
{
	quit_program(kLocaleSig);
	quit_program(kSignature);
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("Locale settings");
	bool existed;
	std::vector<char> bytesBefore = read_bytes(path.Path(), &existed);
	BMessage before = locale_settings();
	BString languageBefore = before.GetString("language", "en");
	BString conventionsBefore = before.GetString("conventions", "en_US");
	bool namesBefore = before.GetBool("filesys", false);

	// a known start: English, the United States' formats
	set_locale("en", "en_US", false);

	launch_path(kLocalePath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool localeRunning = be_roster->IsRunning(kLocaleSig);
	report("locale_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "locale"
			&& !localeRunning,
		"Control Panel %s, page \"%s\", Locale %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		localeRunning ? "running" : "not running");

	// the language: another one goes first, English stays after it
	BMessage languages = test_button(messenger, "localeLanguage");
	BString shownBefore = languages.GetString("label", "");
	BString other;
	for (int32 i = 0; languages.FindString("item", i, &other) == B_OK; i++) {
		if (other != shownBefore)
			break;
		other = "";
	}
	if (other.Length() > 0) {
		test_button(messenger, "localeLanguage", false, -1, other.String());
		snooze(1000000);
		BMessage now = locale_settings();
		BMessage shown = test_button(messenger, "localeLanguage");
		BString first = now.GetString("language", 0, "");
		BString second = now.GetString("language", 1, "");
		report("locale_language", first.Length() > 0 && first != "en"
				&& second == "en"
				&& BString(shown.GetString("label", "")) == other,
			"shown before \"%s\"; chose \"%s\" of %d: saved %s, %s; "
			"shown \"%s\"", shownBefore.String(), other.String(),
			(int)menu_item_count(languages), first.String(),
			second.String(), shown.GetString("label", ""));
		test_button(messenger, "localeLanguage", false, -1,
			shownBefore.String());
		snooze(1000000);
	} else if (languages.GetBool("found", false)) {
		printf("CE-INFO control_panel.locale_language: one language only "
			"(\"%s\")\n", shownBefore.String());
	} else
		report("locale_language", false, "no language menu");

	// the formats: the United Kingdom's, shown in the examples
	BString british;
	BFormattingConventions("en_GB").GetName(british);
	BMessage examplesBefore = test_button(messenger, "localeExamples");
	BMessage formats = test_button(messenger, "localeFormats", false, -1,
		british.String());
	snooze(1000000);
	BMessage now = locale_settings();
	BMessage examples = test_button(messenger, "localeExamples");
	BMessage formatsShown = test_button(messenger, "localeFormats");
	BString examplesText = examples.GetString("label", "");
	printf("CE-HOST screenshot control_panel_locale\n");
	fflush(stdout);
	snooze(1500000);
	report("locale_formats", BString(now.GetString("conventions", ""))
			== "en_GB"
			&& BString(formatsShown.GetString("label", "")) == british
			&& BString(examplesBefore.GetString("label", "")).FindFirst("$")
				>= 0
			&& examplesText.FindFirst("\xC2\xA3") >= 0,
		"chose \"%s\" of %d: saved \"%s\", shown \"%s\"; examples before "
		"\"%s\", after \"%s\"", british.String(),
		(int)menu_item_count(formats),
		now.GetString("conventions", ""), formatsShown.GetString("label", ""),
		examplesBefore.GetString("label", ""), examplesText.String());

	// the clock: the other way round from the region's
	BMessage clock = test_button(messenger, "localeClock");
	int32 clockBefore = clock.GetInt32("value", -1);
	test_button(messenger, "localeClock", true, clockBefore ? 0 : 1);
	snooze(1000000);
	now = locale_settings();
	BMessage clockAfter = test_button(messenger, "localeClock");
	int8 use24 = now.GetInt8("use24HourClock", -1);
	BString examplesClock = test_button(messenger, "localeExamples")
		.GetString("label", "");
	report("locale_clock", clock.GetBool("found", false)
			&& clockAfter.GetInt32("value", -1) == (clockBefore ? 0 : 1)
			&& use24 == (clockBefore ? 2 : 1)
			&& examplesClock != examplesText,
		"was %d, now %d; saved use24HourClock %d; examples \"%s\"",
		(int)clockBefore, (int)clockAfter.GetInt32("value", -1), (int)use24,
		examplesClock.String());

	// translated names
	test_button(messenger, "localeNames", true, 1);
	snooze(1000000);
	bool namesOn = locale_settings().GetBool("filesys", false);
	test_button(messenger, "localeNames", true, 0);
	snooze(1000000);
	bool namesOff = !locale_settings().GetBool("filesys", true);
	report("locale_names", namesOn && namesOff,
		"on saved %d, off saved %d", namesOn, namesOff);

	BMessage legacy = test_button(messenger, "openLegacy_locale", true);
	bool shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kLocaleSig, "Locale");
	}
	report("locale_legacy_button", legacy.GetBool("found", false) && shown,
		"\"%s\" found %d, Locale's window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false), shown);
	quit_program(kLocaleSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kLocalePath, "--legacy");
	shown = false;
	for (int i = 0; i < 20 && !shown; i++) {
		snooze(250000);
		shown = app_window_shown(kLocaleSig, "Locale");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("locale_legacy_flag", shown && !panel,
		"Locale's window shown %d, Control Panel running %d", shown, panel);
	quit_program(kLocaleSig);

	// back as it was, for the running programs and in the file
	set_locale(languageBefore.String(), conventionsBefore.String(),
		namesBefore);
	put_bytes_back(path.Path(), existed, bytesBefore);
}


static const char* kSoundsPath = "/boot/system/preferences/Sounds";
static const char* kSoundsSig = "application/x-vnd.Haiku-Sounds";


//! The path of \a event's sound ("" for none).
static BString
event_sound(const char* event)
{
	entry_ref ref;
	if (BMediaFiles().GetRefFor(BMediaFiles::B_SOUNDS, event, &ref) != B_OK)
		return "";
	BPath path(&ref);
	return path.InitCheck() == B_OK ? path.Path() : "";
}


//! A short, quiet WAV file (16-bit mono, 22050 Hz, 0.1 s).
static bool
write_test_sound(const char* path)
{
	const uint32 kRate = 22050;
	const uint32 kSamples = kRate / 10;
	std::vector<char> bytes(44 + kSamples * 2, 0);
	char* b = &bytes[0];
	uint32 dataSize = kSamples * 2;
	memcpy(b, "RIFF", 4);
	uint32 value = B_HOST_TO_LENDIAN_INT32(36 + dataSize);
	memcpy(b + 4, &value, 4);
	memcpy(b + 8, "WAVEfmt ", 8);
	value = B_HOST_TO_LENDIAN_INT32(16);
	memcpy(b + 16, &value, 4);
	uint16 shortValue = B_HOST_TO_LENDIAN_INT16(1);
	memcpy(b + 20, &shortValue, 2);
	memcpy(b + 22, &shortValue, 2);
	value = B_HOST_TO_LENDIAN_INT32(kRate);
	memcpy(b + 24, &value, 4);
	value = B_HOST_TO_LENDIAN_INT32(kRate * 2);
	memcpy(b + 28, &value, 4);
	shortValue = B_HOST_TO_LENDIAN_INT16(2);
	memcpy(b + 32, &shortValue, 2);
	shortValue = B_HOST_TO_LENDIAN_INT16(16);
	memcpy(b + 34, &shortValue, 2);
	memcpy(b + 36, "data", 4);
	value = B_HOST_TO_LENDIAN_INT32(dataSize);
	memcpy(b + 40, &value, 4);
	for (uint32 i = 0; i < kSamples; i++) {
		int16 sample = B_HOST_TO_LENDIAN_INT16((int16)(
			(i % 50 < 25) ? 800 : -800));
		memcpy(b + 44 + i * 2, &sample, 2);
	}
	BFile file(path, B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
	return file.Write(b, bytes.size()) == (ssize_t)bytes.size();
}


/*!	Relay A-25: the System sounds page sets each event's sound, plays it,
	and turns all event sounds off and back on; Sounds opens the page when
	started plainly.
*/
static void
sounds_checks()
{
	quit_program(kSoundsSig);
	quit_program(kSignature);

	// the events' sounds as they are, put back at the end
	std::vector<std::pair<BString, entry_ref> > before;
	{
		BMediaFiles files;
		files.RewindRefs(BMediaFiles::B_SOUNDS);
		BString name;
		entry_ref ref;
		while (files.GetNextRef(&name, &ref) == B_OK)
			before.push_back(std::make_pair(name, ref));
	}
	BPath kept;
	find_directory(B_USER_SETTINGS_DIRECTORY, &kept);
	kept.Append("Renga/event_sounds");
	bool keptExisted;
	std::vector<char> keptBefore = read_bytes(kept.Path(), &keptExisted);
	BPath sound;
	find_directory(B_USER_NONPACKAGED_SOUNDS_DIRECTORY, &sound, true);
	create_directory(sound.Path(), 0755);
	sound.Append("ce-test-beep.wav");
	bool wrote = write_test_sound(sound.Path());

	// a known start: no event has a sound and none is kept
	for (size_t i = 0; i < before.size(); i++) {
		BMediaFiles().SetRefFor(BMediaFiles::B_SOUNDS,
			before[i].first.String(), entry_ref());
	}
	BMediaFiles().SetRefFor(BMediaFiles::B_SOUNDS, "Beep", entry_ref());
	unlink(kept.Path());

	launch_path(kSoundsPath, NULL);
	BMessenger messenger = wait_control_panel();
	BMessage state = window_state(messenger);
	snooze(1000000);
	bool soundsRunning = be_roster->IsRunning(kSoundsSig);
	report("sounds_redirect", messenger.IsValid()
			&& BString(state.GetString("page", "")) == "sounds"
			&& !soundsRunning,
		"Control Panel %s, page \"%s\", Sounds %s",
		messenger.IsValid() ? "up" : "not up", state.GetString("page", ""),
		soundsRunning ? "running" : "not running");

	// nothing to turn on yet: the switch waits, the note says why
	BMessage onEmpty = test_button(messenger, "soundsOn");
	BMessage noteEmpty = test_button(messenger, "soundsNote");
	report("sounds_nothing_yet", onEmpty.GetBool("found", false)
			&& !onEmpty.GetBool("enabled", true)
			&& onEmpty.GetInt32("value", -1) == 0
			&& BString(noteEmpty.GetString("label", "")).FindFirst("choose")
				>= 0,
		"switch enabled %d, value %d; note \"%s\"",
		onEmpty.GetBool("enabled", true), (int)onEmpty.GetInt32("value", -1),
		noteEmpty.GetString("label", ""));

	// a sound for "Beep"
	test_button(messenger, "soundsEvent", false, -1, "Beep");
	snooze(500000);
	BMessage files = test_button(messenger, "soundsFile", false, -1,
		"ce-test-beep.wav");
	snooze(1000000);
	BString beep = event_sound("Beep");
	BMessage on = test_button(messenger, "soundsOn");
	BMessage play = test_button(messenger, "soundsPlay");
	BMessage shown = test_button(messenger, "soundsFile");
	printf("CE-HOST screenshot control_panel_sounds\n");
	fflush(stdout);
	snooze(1500000);
	report("sounds_choose", wrote && beep == sound.Path()
			&& BString(shown.GetString("label", "")) == "ce-test-beep.wav"
			&& on.GetInt32("value", -1) == 1 && on.GetBool("enabled", false)
			&& play.GetBool("enabled", false),
		"wrote %d; chose of %d: saved \"%s\", shown \"%s\"; switch %d "
		"(enabled %d), Play enabled %d", wrote,
		(int)menu_item_count(files), beep.String(),
		shown.GetString("label", ""), (int)on.GetInt32("value", -1),
		on.GetBool("enabled", false), play.GetBool("enabled", false));

	// all off: none left, the sound kept
	test_button(messenger, "soundsOn", true, 0);
	snooze(1000000);
	BString beepOff = event_sound("Beep");
	BMessage keptMessage;
	{
		BFile file(kept.Path(), B_READ_ONLY);
		keptMessage.Unflatten(&file);
	}
	BMessage note = test_button(messenger, "soundsNote");
	BMessage onOff = test_button(messenger, "soundsOn");
	report("sounds_off", beepOff.IsEmpty()
			&& BString(keptMessage.GetString("path", "")) == sound.Path()
			&& onOff.GetBool("enabled", false)
			&& BString(note.GetString("label", "")).FindFirst("back") >= 0,
		"Beep \"%s\"; kept \"%s\" for \"%s\"; switch enabled %d; note "
		"\"%s\"", beepOff.String(), keptMessage.GetString("path", ""),
		keptMessage.GetString("event", ""), onOff.GetBool("enabled", false),
		note.GetString("label", ""));

	// on again: the sound is back
	test_button(messenger, "soundsOn", true, 1);
	snooze(1000000);
	BString beepOn = event_sound("Beep");
	report("sounds_on", beepOn == sound.Path(), "Beep \"%s\"",
		beepOn.String());

	// none for "Beep"
	test_button(messenger, "soundsFile", false, -1, "None");
	snooze(1000000);
	BString beepNone = event_sound("Beep");
	BMessage playNone = test_button(messenger, "soundsPlay");
	report("sounds_none", beepNone.IsEmpty()
			&& !playNone.GetBool("enabled", true),
		"Beep \"%s\", Play enabled %d", beepNone.String(),
		playNone.GetBool("enabled", true));

	BMessage legacy = test_button(messenger, "openLegacy_sounds", true);
	bool shownWindow = false;
	for (int i = 0; i < 20 && !shownWindow; i++) {
		snooze(250000);
		shownWindow = app_window_shown(kSoundsSig, "Sounds");
	}
	report("sounds_legacy_button", legacy.GetBool("found", false)
			&& shownWindow,
		"\"%s\" found %d, Sounds' window shown %d",
		legacy.GetString("label", ""), legacy.GetBool("found", false),
		shownWindow);
	quit_program(kSoundsSig);
	quit_program(kSignature);
	snooze(500000);

	launch_path(kSoundsPath, "--legacy");
	shownWindow = false;
	for (int i = 0; i < 20 && !shownWindow; i++) {
		snooze(250000);
		shownWindow = app_window_shown(kSoundsSig, "Sounds");
	}
	snooze(1000000);
	bool panel = be_roster->IsRunning(kSignature);
	report("sounds_legacy_flag", shownWindow && !panel,
		"Sounds' window shown %d, Control Panel running %d", shownWindow,
		panel);
	quit_program(kSoundsSig);

	// back as it was
	bool hadBeep = false;
	for (size_t i = 0; i < before.size(); i++)
		hadBeep |= before[i].first == "Beep";
	if (!hadBeep)
		BMediaFiles().RemoveItem(BMediaFiles::B_SOUNDS, "Beep");
	for (size_t i = 0; i < before.size(); i++) {
		BMediaFiles().SetRefFor(BMediaFiles::B_SOUNDS,
			before[i].first.String(), before[i].second);
	}
	put_bytes_back(kept.Path(), keptExisted, keptBefore);
	unlink(sound.Path());
}


/*!	Piece 12: every page in the sidebar shows its program's icon, and on
	a screen too narrow for the names and the page the sidebar shows the
	icons alone.
*/
static void
sidebar_icon_checks()
{
	quit_program(kSignature);
	launch_path(kApp, NULL);
	BMessenger messenger = wait_control_panel();
	show_page(messenger, "displays");
	BMessage state = window_state(messenger);
	int32 pages = state.GetInt32("sidebar_pages", 0);
	int32 icons = state.GetInt32("sidebar_icons", 0);
	report("sidebar_icons", pages >= 31 && icons == pages,
		"%d of %d pages have an icon", (int)icons, (int)pages);

	// the selected page's name is drawn beside its icon (the first icon
	// drawing filled the row with the text's colour: an icon alone)
	snooze(1000000);
	state = window_state(messenger);
	BRect text = state.GetRect("sidebar_text_screen", BRect());
	int32 inked = 0, scanned = 0;
	BBitmap* shot = NULL;
	if (text.IsValid() && BScreen().GetBitmap(&shot, false) == B_OK
		&& shot != NULL) {
		rgb_color selected = ui_color(B_LIST_SELECTED_BACKGROUND_COLOR);
		uint8* bits = (uint8*)shot->Bits();
		int32 bpr = shot->BytesPerRow();
		BRect bounds = shot->Bounds();
		text = text & bounds;
		for (int32 y = (int32)text.top; y <= (int32)text.bottom; y++) {
			for (int32 x = (int32)text.left; x <= (int32)text.right; x++) {
				uint8* pixel = bits + y * bpr + x * 4;
					// B_RGB32: blue, green, red, alpha
				scanned++;
				if (abs(pixel[2] - selected.red) + abs(pixel[1]
						- selected.green) + abs(pixel[0] - selected.blue) > 60)
					inked++;
			}
		}
	}
	delete shot;
	report("sidebar_selected_text", scanned > 0 && inked >= 20,
		"\"%s\" selected: %d of %d pixels of its text differ from the "
		"selection colour", state.GetString("sidebar", ""), (int)inked,
		(int)scanned);

	quit_program(kSignature);

	// a screen too narrow for the names and the page: icons only; at
	// 1280x800 the names (--fit lays the window out for that screen)
	BString narrow = run("/boot/system/apps/ControlPanel --fit 480x600 2>&1");
	BString wide = run("/boot/system/apps/ControlPanel --fit 1280x800 2>&1");
	bool narrowIcons = narrow.FindFirst("sidebar icons only") >= 0;
	bool wideNames = wide.FindFirst("sidebar with names") >= 0;
	BString narrowWindow, wideWindow;
	int32 at = narrow.FindFirst("window ");
	if (at >= 0)
		narrow.CopyInto(narrowWindow, at, narrow.FindFirst('\n', at) - at);
	at = wide.FindFirst("window ");
	if (at >= 0)
		wide.CopyInto(wideWindow, at, wide.FindFirst('\n', at) - at);
	report("sidebar_narrows", narrowIcons && wideNames,
		"480x600: icons only %d (%s); 1280x800: names %d (%s)", narrowIcons,
		narrowWindow.String(), wideNames, wideWindow.String());
}


/*!	Piece 12, the dark theme pass: with dark ui colours, no view on any
	page keeps a light fixed background (one that does not follow the
	theme); each page's screenshot is taken in the dark theme. The
	colours are put back afterwards.
*/
static void
dark_theme_checks()
{
	quit_program(kSignature);
	int status;
	BString pages = run("/boot/system/apps/ControlPanel --pages", &status);
	std::vector<BString> ids;
	int32 start = 0;
	while (start < pages.Length()) {
		int32 end = pages.FindFirst('\n', start);
		if (end < 0)
			end = pages.Length();
		int32 tab = pages.FindFirst('\t', start);
		if (tab > start && tab < end) {
			BString id;
			pages.CopyInto(id, start, tab - start);
			ids.push_back(id);
		}
		start = end + 1;
	}

	struct { color_which which; rgb_color colour; } kDark[] = {
		{ B_PANEL_BACKGROUND_COLOR, { 43, 43, 47, 255 } },
		{ B_PANEL_TEXT_COLOR, { 232, 232, 232, 255 } },
		{ B_DOCUMENT_BACKGROUND_COLOR, { 30, 30, 33, 255 } },
		{ B_DOCUMENT_TEXT_COLOR, { 232, 232, 232, 255 } },
		{ B_CONTROL_BACKGROUND_COLOR, { 58, 58, 63, 255 } },
		{ B_CONTROL_TEXT_COLOR, { 232, 232, 232, 255 } },
		{ B_CONTROL_BORDER_COLOR, { 110, 110, 116, 255 } },
		{ B_CONTROL_HIGHLIGHT_COLOR, { 96, 140, 214, 255 } },
		{ B_CONTROL_MARK_COLOR, { 96, 140, 214, 255 } },
		{ B_NAVIGATION_BASE_COLOR, { 96, 140, 214, 255 } },
		{ B_MENU_BACKGROUND_COLOR, { 50, 50, 55, 255 } },
		{ B_MENU_SELECTED_BACKGROUND_COLOR, { 70, 100, 160, 255 } },
		{ B_MENU_ITEM_TEXT_COLOR, { 232, 232, 232, 255 } },
		{ B_MENU_SELECTED_ITEM_TEXT_COLOR, { 255, 255, 255, 255 } },
		{ B_LIST_BACKGROUND_COLOR, { 30, 30, 33, 255 } },
		{ B_LIST_SELECTED_BACKGROUND_COLOR, { 70, 100, 160, 255 } },
		{ B_LIST_ITEM_TEXT_COLOR, { 232, 232, 232, 255 } },
		{ B_LIST_SELECTED_ITEM_TEXT_COLOR, { 255, 255, 255, 255 } },
		{ B_TOOL_TIP_BACKGROUND_COLOR, { 58, 58, 63, 255 } },
		{ B_TOOL_TIP_TEXT_COLOR, { 232, 232, 232, 255 } },
		{ B_SCROLL_BAR_THUMB_COLOR, { 70, 70, 76, 255 } },
		{ B_SHINE_COLOR, { 72, 72, 78, 255 } },
		{ B_SHADOW_COLOR, { 0, 0, 0, 255 } },
	};
	BMessage saved, dark;
	for (size_t i = 0; i < B_COUNT_OF(kDark); i++) {
		const char* name = ui_color_name(kDark[i].which);
		if (name == NULL)
			continue;
		saved.AddColor(name, ui_color(kDark[i].which));
		dark.AddColor(name, kDark[i].colour);
	}
	set_ui_colors(&dark);
	snooze(1000000);

	launch_path(kApp, NULL);
	BMessenger messenger = wait_control_panel();
	BString fixed;
	int32 checked = 0;
	int32 views = 0;
	int32 darkFixed = 0;
	for (size_t i = 0; i < ids.size(); i++) {
		BString shown = show_page(messenger, ids[i].String());
		if (shown != ids[i])
			continue;
		snooze(400000);
		BMessage request(kMsgTestColours), reply;
		// a page counts as checked only when the reply names it and its
		// views (an empty reply, from a Control Panel without the hook,
		// checked nothing)
		if (messenger.SendMessage(&request, &reply, 5000000, 5000000)
				!= B_OK || reply.GetInt32("views", 0) == 0
			|| ids[i] != reply.GetString("page", ""))
			continue;
		checked++;
		views += reply.GetInt32("views", 0);
		// a fixed background is wrong when it is light in the dark theme;
		// the kit's text fields and spinners copy the dark ui colours when
		// they are made, and those are counted only
		const char* entry;
		for (int32 j = 0; reply.FindString("fixed", j, &entry) == B_OK;
				j++) {
			int red, green, blue;
			const char* colour = strrchr(entry, '(');
			if (colour != NULL && sscanf(colour, "(%d,%d,%d)", &red, &green,
					&blue) == 3
				&& (red * 299 + green * 587 + blue * 114) / 1000 < 128) {
				darkFixed++;
				continue;
			}
			fixed << ids[i] << ": " << entry << "; ";
		}
		printf("CE-HOST screenshot control_panel_dark_%s\n", ids[i].String());
		fflush(stdout);
		snooze(1500000);
	}
	report("dark_theme_pages", ids.size() >= 31
			&& checked == (int32)ids.size() && fixed.IsEmpty(),
		"%d of %d pages checked, %d views (%d with a fixed dark "
		"background); light fixed backgrounds: %s",
		(int)checked, (int)ids.size(), (int)views, (int)darkFixed,
		fixed.IsEmpty() ? "none" : fixed.String());

	quit_program(kSignature);
	set_ui_colors(&saved);
	snooze(1000000);
}


int
main()
{
	BApplication app("application/x-vnd.Renga-control-panel-test");
	printf("CE-SUITE %s START\n", SUITE);
	if (access(kApp, X_OK) != 0) {
		printf("CE-INFO no %s on this image, nothing to test\n", kApp);
		printf("CE-SUITE %s DONE failures=0\n", SUITE);
		return 0;
	}

	int status;
	BString pages = run("/boot/system/apps/ControlPanel --pages", &status);
	report("pages", status == 0 && pages.FindFirst("displays\tHardware\t") >= 0
			&& pages.FindFirst("streaming\tPrivacy\t") >= 0
			&& pages.FindFirst("boot\tSystem\t") >= 0
			&& pages.FindFirst("gamepads\tHardware\t") >= 0
			&& pages.FindFirst("notifications\tDesktop and taskbar\t") >= 0
			&& pages.FindFirst("renguin\tSystem\t") >= 0
			&& pages.FindFirst("audio\tHardware\t") >= 0,
		"%" B_PRId32 " bytes listed", pages.Length());

	// Control Panel audit piece 5 (decisions 2 and 3): review 1's tree in
	// its order, with the plain titles
	// (piece 10: power, mail and filetypes in their places)
	const char* kOrder[] = { "displays", "audio", "sounds", "gamepads",
		"printers", "bluetooth", "devices", "power", "mouse", "keyboard",
		"shortcuts", "network", "mail", "streaming", "screenrecording",
		"appearance", "workspaces", "backgrounds", "screensaver", "deskbar",
		"tracker", "notifications", "software", "boot", "time", "locale",
		"storage", "filetypes", "renguin", "welcome", "doctor" };
	BString listed, wantedOrder;
	for (size_t i = 0; i < sizeof(kOrder) / sizeof(kOrder[0]); i++)
		wantedOrder << kOrder[i] << " ";
	int32 lineStart = 0;
	while (lineStart < pages.Length()) {
		int32 end = pages.FindFirst('\n', lineStart);
		if (end < 0)
			end = pages.Length();
		int32 tab = pages.FindFirst('\t', lineStart);
		if (tab > lineStart && tab < end) {
			BString id;
			pages.CopyInto(id, lineStart, tab - lineStart);
			listed << id << " ";
		}
		lineStart = end + 1;
	}
	report("pages_order", listed == wantedOrder
			&& pages.FindFirst("keyboard\tKeyboard and mouse\tKeyboard\n") >= 0
			&& pages.FindFirst("boot\tSystem\tStartup and recovery\n") >= 0
			&& pages.FindFirst("doctor\tHelp\tReport a problem\n") >= 0
			&& pages.FindFirst("tracker\tDesktop and taskbar\t"
				"Files and desktop\n") >= 0,
		"%s", listed.String());

	search_check("search_name", "restore points", "boot",
		"System restore points");
	search_check("search_synonym_dnd", "dnd", "streaming",
		"Hold notifications");
	search_check("search_synonym_monitor", "monitor", "displays",
		"Display arrangement");
	search_check("search_two_words", "wifi statistics", "devices",
		"Wi-Fi statistics");
	// M-4 PR 5: the Renga package boundary's switch (in Repositories)
	search_check("search_renga_guard", "protect renga", "software",
		"Protect Renga's packages from replacement");
	// M-30: the tear-free drawing switch (Displays)
	search_check("search_tear_free", "vsync", "displays",
		"Tear-free drawing");
	// Kasen phase 2: the compositor's settings (Appearance)
	search_check("search_compositor", "shadow", "appearance",
		"Composited desktop");
	run("/boot/system/apps/ControlPanel --search zzqqxx", &status);
	report("search_none", status != 0, "exit %d", status);

	// the window
	char streamerPath[B_PATH_NAME_LENGTH];
	StreamerMode::path(streamerPath, sizeof(streamerPath));
	bool streamerExisted = access(streamerPath, F_OK) == 0;
	StreamerMode::Settings saved;
	StreamerMode::load(saved);
	StreamerMode::Settings streamer;
	StreamerMode::defaults(streamer);
	streamer.enabled = true;
	StreamerMode::save(streamer);

	// the user's own Control Panel settings, put back at the end
	BPath framePath;
	find_directory(B_USER_SETTINGS_DIRECTORY, &framePath);
	framePath.Append("Renga/ControlPanel");
	BMallocIO frameSaved;
	{
		BFile file(framePath.Path(), B_READ_ONLY);
		char buffer[4096];
		ssize_t read;
		while (file.InitCheck() == B_OK
			&& (read = file.Read(buffer, sizeof(buffer))) > 0)
			frameSaved.Write(buffer, read);
	}

	fit_checks();

	team_id team = -1;
	be_roster->Launch(kSignature, (BMessage*)NULL, &team);
	BMessenger messenger;
	for (int i = 0; i < 100 && !messenger.IsValid(); i++) {
		snooze(100000);
		messenger = BMessenger(kSignature);
	}
	snooze(2000000);

	keyboard_checks(messenger);

	BMessage request(kMsgSearch);
	request.AddString("text", "recovery");
	BMessage reply;
	messenger.SendMessage(&request, &reply, 5000000, 5000000);
	BString results;
	const char* result;
	for (int32 i = 0; reply.FindString("result", i, &result) == B_OK; i++)
		results << result << "; ";
	report("window_search", results.FindFirst("Automatic recovery") >= 0,
		"%s", results.String());
	printf("CE-HOST screenshot control_panel_search\n");
	fflush(stdout);
	snooze(1500000);

	request.MakeEmpty();
	request.AddString("text", "");
	messenger.SendMessage(&request, &reply, 5000000, 5000000);

	BString shown = show_page(messenger, "streaming");
	snooze(500000);
	report("window_page_streaming", shown == "streaming"
			&& has_view(messenger, "streamerPause"),
		"page \"%s\"", shown.String());
	int32 value = control_value(messenger, "streamerMode");
	report("streamer_mode", value == 1, "checkbox %" B_PRId32
		" (the file says on)", value);
	printf("CE-HOST screenshot control_panel_streaming\n");
	fflush(stdout);
	snooze(1500000);

	shown = show_page(messenger, "boot");
	snooze(500000);
	report("window_page_boot", shown == "boot"
			&& has_view(messenger, "autoRecovery")
			&& control_value(messenger, "autoRecovery") == 1
			&& has_view(messenger, "bootState")
			&& control_value(messenger, "bootState") == 1,
		"page \"%s\", recovery switch %" B_PRId32 ", boot state switch %"
		B_PRId32, shown.String(), control_value(messenger, "autoRecovery"),
		control_value(messenger, "bootState"));

	// M-4 PR 5 (PR #94 review, finding 2): the restore points made before
	// Renga packages were replaced are removed by hand ("Remove" with a
	// confirmation) and limited by "keep at most N" (default 3)
	report("restore_point_controls", has_view(messenger, "removeRestorePoint")
			&& has_view(messenger, "keepRengaRestorePoints")
			&& control_value(messenger, "keepRengaRestorePoints") == 3,
		"Remove button %s, keep-N control %s (value %" B_PRId32 ", want 3)",
		has_view(messenger, "removeRestorePoint") ? "present" : "missing",
		has_view(messenger, "keepRengaRestorePoints") ? "present" : "missing",
		control_value(messenger, "keepRengaRestorePoints"));

	// batch 7: the native resolution switch on the Boot page
	report("native_mode_switch", has_view(messenger, "nativeMode")
			&& control_value(messenger, "nativeMode") == 1,
		"switch %" B_PRId32 " (no vesa settings line: on)",
		control_value(messenger, "nativeMode"));

	// batch 7 (F-25): Windows and workspaces
	search_check("search_snap", "snap", "workspaces", "Snap layouts");
	// audit piece 9: the new setting and a moved one
	search_check("search_video_decoding", "video decoding", "displays",
		"Hardware video decoding");
	search_check("search_x11", "x11", "renguin", "Run X11 programs");

	// batch 21, Control Panel audit decision 4 (review 2's newcomer
	// queries): filler words are left out, words match at word starts,
	// page descriptions count, results are ranked
	search_check("search_newcomer_wallpaper", "change wallpaper",
		"backgrounds", "Desktop background");
	search_check("search_newcomer_printer", "add printer", "printers",
		"Printers");
	search_check("search_newcomer_screensaver", "screensaver",
		"screensaver", "Screen saver");
	search_check("search_newcomer_dark_mode", "dark mode", "appearance",
		"Appearance");
	search_check("search_newcomer_file_manager", "file manager", "tracker",
		"Files and desktop");
	// relay A-25: Kasen's words find Appearance's "Windows" section until
	// its settings have their own entries
	search_check("search_kasen_rounded_corners", "rounded corners",
		"appearance", "Window borders and scroll bars");
	search_check("search_newcomer_sound_off", "turn off sound", "sounds",
		"System sounds");
	search_check("search_shortcut_key_page", "shortcut key", "keyboard",
		"Shortcut key");
	first_check("search_ranked", "keyboard layout", "keyboard");
	not_check("search_word_start", "date", "boot\t", "software\t");

	// the desktop's name (A-18, renga_desktop_name.h) finds its page;
	// change the word here with the define. It is one of the page's own
	// words, so the result is the page (its title since the search's
	// rework, batch 21), not one of its settings.
	search_check("search_desktop_name", "kasen", "workspaces",
		"Windows and workspaces");
	search_check("search_workspace_names", "workspace names", "workspaces",
		"Workspace names");
	shown = show_page(messenger, "workspaces");
	snooze(800000);
	report("window_page_workspaces", shown == "workspaces"
			&& has_view(messenger, "snap") && has_view(messenger, "zoneEditor")
			&& has_view(messenger, "tabMenu")
			&& has_view(messenger, "switcher")
			&& control_value(messenger, "snap") == 1,
		"page \"%s\", snap switch %" B_PRId32, shown.String(),
		control_value(messenger, "snap"));
	printf("CE-HOST screenshot control_panel_workspaces\n");
	fflush(stdout);
	snooze(1500000);

	shown = show_page(messenger, "displays");
	snooze(500000);
	report("window_page_displays", shown == "displays"
			&& has_view(messenger, "frontCopy")
			&& control_value(messenger, "frontCopy") == 1
			&& has_view(messenger, "tearFree")
			&& control_value(messenger, "tearFree") == 1,
		"page \"%s\", changed-pixels switch %" B_PRId32 ", tear-free switch %"
		B_PRId32 " (M-30: on by default)", shown.String(),
		control_value(messenger, "frontCopy"),
		control_value(messenger, "tearFree"));
	printf("CE-HOST screenshot control_panel_displays\n");
	fflush(stdout);
	snooze(1500000);

	shown = show_page(messenger, "devices");
	snooze(800000);
	report("window_page_devices", shown == "devices"
			&& has_view(messenger, "deviceList")
			&& has_view(messenger, "devicesSummary"),
		"page \"%s\"", shown.String());
	printf("CE-HOST screenshot control_panel_devices\n");
	fflush(stdout);
	snooze(1500000);

	// M-22 item c: the laptop input switches
	search_check("search_intertouch", "intertouch", "mouse",
		"Synaptics touchpads over SMBus");
	search_check("search_fn_keys", "thinkpad", "mouse", "ThinkPad Fn keys");
	laptop_input_checks(messenger);

	shown = show_page(messenger, "gamepads");
	report("window_page_preference", shown == "gamepads",
		"page \"%s\"", shown.String());

	// piece 5: the ids before the audit's tree open the pages they became
	BString aliases;
	bool aliasesOk = true;
	const char* kAliasPairs[][2] = { { "input", "mouse" },
		{ "keymap", "keyboard" }, { "memory", "storage" } };
	for (size_t i = 0; i < 3; i++) {
		shown = show_page(messenger, kAliasPairs[i][0]);
		aliases << kAliasPairs[i][0] << " -> " << shown << "; ";
		if (shown != kAliasPairs[i][1])
			aliasesOk = false;
	}
	report("page_aliases", aliasesOk, "%s", aliases.String());

	// piece 6: one button per listed setting
	actions_checks(pages);
	button_checks(messenger);
	// piece 10: the new pages
	new_page_checks(messenger);

	messenger.SendMessage(B_QUIT_REQUESTED);
	snooze(500000);
	if (team >= 0)
		kill(team, SIGKILL);

	frame_checks();
	legacy_checks();
	boot_checks();
	displays_checks();
	storage_checks();
	keyboard_checks();
	mouse_checks();
	notifications_checks();
	deskbar_checks();
	tracker_checks();
	time_checks();
	network_checks();
	software_checks();
	appearance_checks();
	backgrounds_checks();
	screensaver_checks();
	locale_checks();
	sounds_checks();
	sidebar_icon_checks();
	dark_theme_checks();
	if (frameSaved.BufferLength() > 0) {
		BFile file(framePath.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		file.Write(frameSaved.Buffer(), frameSaved.BufferLength());
	}

	if (streamerExisted)
		StreamerMode::save(saved);
	else
		unlink(streamerPath);

	printf("CE-SUITE %s DONE failures=%d\n", SUITE, sFailures);
	return sFailures == 0 ? 0 : 1;
}
