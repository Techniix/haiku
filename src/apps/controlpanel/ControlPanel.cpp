/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */

/*!	Control Panel (Renga, roadmap F-28; batch 5): one window for the
	system's settings, with categories in a sidebar and a search across
	every page (the maintainer's design, concept 1 "Sidebar & search").

	Pages are of two kinds:
	- built in: the page's own view lives here (Displays and Audio, built
	  from their preferences' sources, which still build the preferences
	  themselves; Streaming and privacy; Boot and recovery);
	- preference pages: a short description, the settings the page has
	  (the same entries the search finds) and a button that opens the
	  preference, which keeps working on its own. They become built-in
	  pages one by one as each preference's window is turned into a view.

	The search matches a setting's name, its page and its synonyms
	("monitor" finds Displays, "dnd" finds streamer mode); choosing a
	result opens its page.

	  ControlPanel                     the window
	  ControlPanel --page <id>         the window, on that page
	  ControlPanel --search <text>     the matching settings, one per line
	                                   ("<page id>\t<page>\t<setting>")
	  ControlPanel --pages             the pages ("<id>\t<category>\t<title>")

	The window also answers kMsgSearch ("text" -> "result" strings) and
	kMsgShowPage ("id"), for the tests.
*/


#include <Alert.h>
#include <Application.h>
#include <Box.h>
#include <Button.h>
#include <CardLayout.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <ColumnListView.h>
#include <ColumnTypes.h>
#include <ControlLook.h>
#include <FindDirectory.h>
#include <GroupView.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <MessageFilter.h>
#include <MessageRunner.h>
#include <OutlineListView.h>
#include <PopUpMenu.h>
#include <Path.h>
#include <Roster.h>
#include <Screen.h>
#include <ScrollBar.h>
#include <ScrollView.h>
#include <Spinner.h>
#include <SeparatorView.h>
#include <StringItem.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <Window.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <AppServerLink.h>
#include <FrontCopyInfo.h>
#include <ServerProtocol.h>
#include <boot_state_file.h>
#include <package/manager/RengaBoundary.h>
#include <capture_privacy.h>
#include <control_panel_index.h>
#include <laptop_input_settings.h>
#include <streamer_mode.h>
#include <synaptics_intertouch.h>
#include <ScreenFit.h>

#include "AudioSettingsView.h"
#include "DisplaysView.h"
#include "LinuxKPIManage.h"
#include "RenguinView.h"
#include "WindowsPage.h"


#undef B_TRANSLATION_CONTEXT
#define B_TRANSLATION_CONTEXT "ControlPanel"


static const char* kSignature = "application/x-vnd.Renga-ControlPanel";

static const uint32 kMsgSearchChanged = 'srch';
static const uint32 kMsgPageSelected = 'psel';
static const uint32 kMsgResultInvoked = 'rinv';
static const uint32 kMsgResultSelected = 'rsel';
static const uint32 kMsgFocusSearch = 'fsrc';
static const uint32 kMsgScrollSidebar = 'scsb';
static const uint32 kMsgOpenPreference = 'opnp';
static const uint32 kMsgStreamerOption = 'stro';
static const uint32 kMsgRecoveryOption = 'rcvo';
static const uint32 kMsgRestorePointSelected = 'rpsl';
static const uint32 kMsgRemoveRestorePoint = 'rprm';
static const uint32 kMsgKeepRengaRestorePoints = 'rpkn';
static const uint32 kMsgKeepRengaRestorePointsWrite = 'rpkw';
// from other programs (tests)
static const uint32 kMsgSearch = 'cpSr';
static const uint32 kMsgShowPage = 'cpPg';
static const uint32 kMsgTestState = 'cpSt';
	// reply: "focus", "page", "sidebar", "sidebar_visible", "results",
	// "result_selected"
static const uint32 kMsgTestKey = 'cpKy';
	// "byte": a key for the focused view, as typed


// #pragma mark - pages and settings


// The tables and the search are shared with the Deskbar (batch 9).
using namespace ControlPanelIndex;


static int
run(const char* command, std::string* output = NULL)
{
	FILE* pipe = popen(command, "r");
	if (pipe == NULL)
		return -1;
	char buffer[1024];
	size_t length;
	while ((length = fread(buffer, 1, sizeof(buffer), pipe)) > 0) {
		if (output != NULL)
			output->append(buffer, length);
	}
	return pclose(pipe);
}


/*!	Renga (M-4 PR 5, PR #95 review): runs \a argv[0] with \a argv, without
	a shell (a name read from a directory never reaches one), its
	standard output and error in \a output. Returns its exit status, or -1.
*/
static int
run_argv(const char* const* argv, std::string* output = NULL)
{
	int fds[2];
	if (pipe(fds) != 0)
		return -1;
	pid_t child = fork();
	if (child < 0) {
		close(fds[0]);
		close(fds[1]);
		return -1;
	}
	if (child == 0) {
		dup2(fds[1], STDOUT_FILENO);
		dup2(fds[1], STDERR_FILENO);
		close(fds[0]);
		close(fds[1]);
		execv(argv[0], (char* const*)argv);
		_exit(127);
	}
	close(fds[1]);
	char buffer[1024];
	ssize_t length;
	while ((length = read(fds[0], buffer, sizeof(buffer))) > 0) {
		if (output != NULL)
			output->append(buffer, length);
	}
	close(fds[0]);
	int status;
	if (waitpid(child, &status, 0) != child)
		return -1;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}


// #pragma mark - built-in pages


//!	The heading every page starts with.
static BView*
page_heading(const PageInfo* page)
{
	BStringView* title = new BStringView("pageTitle", page->title);
	BFont font(be_bold_font);
	font.SetSize(font.Size() * 1.4f);
	title->SetFont(&font);
	// batch 12: the description wraps (large-font audit)
	BView* description = new BPrivate::WrappingNote("pageDescription",
		page->description);
	BGroupView* group = new BGroupView(B_VERTICAL, 2);
	BLayoutBuilder::Group<>(group)
		.Add(title)
		.Add(description);
	return group;
}


/*!	Streaming and privacy: streamer mode and its parts, the Hide from
	capture switch; the list of hidden windows stays in Screen recording.
*/
class StreamingPage : public BGroupView {
public:
	StreamingPage()
		:
		BGroupView("streaming", B_VERTICAL)
	{
		fStreamer = new BCheckBox("streamerMode", B_TRANSLATE(
			"Streamer mode"), new BMessage(kMsgStreamerOption));
		fContent = new BCheckBox("streamerContent", B_TRANSLATE(
			"Notifications show only the application's name"),
			new BMessage(kMsgStreamerOption));
		fPause = new BCheckBox("streamerPause", B_TRANSLATE(
			"Hold notifications until streamer mode ends"),
			new BMessage(kMsgStreamerOption));
		fWindows = new BCheckBox("streamerWindows", B_TRANSLATE(
			"Keep windows hidden from captures while streaming"),
			new BMessage(kMsgStreamerOption));
		fPrivacy = new BCheckBox("hideFromCapture", B_TRANSLATE(
			"Hide marked windows from captures, recordings and screenshots"),
			new BMessage(kMsgStreamerOption));
		BMessage* open = new BMessage(kMsgOpenPreference);
		open->AddString("id", "streaming");
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("streaming")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fStreamer)
			.AddGroup(B_VERTICAL, 0)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fContent)
				.Add(fPause)
				.Add(fWindows)
			.End()
			.Add(fPrivacy)
			.AddGroup(B_HORIZONTAL)
				.Add(new BButton("chooseWindows", B_TRANSLATE(
					"Choose windows" B_UTF8_ELLIPSIS), open))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		BView* views[] = { fStreamer, fContent, fPause, fWindows, fPrivacy };
		for (size_t i = 0; i < 5; i++)
			((BControl*)views[i])->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what != kMsgStreamerOption) {
			BGroupView::MessageReceived(message);
			return;
		}
		StreamerMode::Settings streamer;
		streamer.enabled = fStreamer->Value() != 0;
		streamer.hideNotificationContent = fContent->Value() != 0;
		streamer.pauseNotifications = fPause->Value() != 0;
		streamer.hideMarkedWindows = fWindows->Value() != 0;
		StreamerMode::save(streamer);
		CapturePrivacyRules::Rules rules;
		CapturePrivacyRules::load(rules);
		if (rules.enabled != (fPrivacy->Value() != 0)) {
			rules.enabled = fPrivacy->Value() != 0;
			CapturePrivacyRules::save(rules);
		}
		_Show();
	}

private:
	void _Show()
	{
		StreamerMode::Settings streamer;
		StreamerMode::load(streamer);
		fStreamer->SetValue(streamer.enabled);
		fContent->SetValue(streamer.hideNotificationContent);
		fPause->SetValue(streamer.pauseNotifications);
		fWindows->SetValue(streamer.hideMarkedWindows);
		fContent->SetEnabled(streamer.enabled);
		fPause->SetEnabled(streamer.enabled);
		fWindows->SetEnabled(streamer.enabled);
		CapturePrivacyRules::Rules rules;
		CapturePrivacyRules::load(rules);
		fPrivacy->SetValue(rules.enabled);
	}

	BCheckBox*	fStreamer;
	BCheckBox*	fContent;
	BCheckBox*	fPause;
	BCheckBox*	fWindows;
	BCheckBox*	fPrivacy;
};


/*!	Renga (batch 7): "Write only changed pixels to the screen", how
	app_server copies its back buffer to the frame buffer
	(<FrontCopyInfo.h>): on is "changed" (the default), off is "stream".
	Saved in ~/config/settings/Renga/framebuffer and sent to app_server.
*/
class FrontCopySwitch : public BCheckBox {
public:
	FrontCopySwitch()
		:
		BCheckBox("frontCopy", B_TRANSLATE("Write only changed pixels to the "
			"screen (faster with the default display driver)"),
			new BMessage('fcSw'))
	{
	}

	virtual void AttachedToWindow()
	{
		BCheckBox::AttachedToWindow();
		SetTarget(this);
		BPrivate::AppServerLink link;
		link.StartMessage(AS_GET_FRONT_COPY_STATS);
		link.Attach<bool>(false);
		int32 code;
		front_copy_stats stats;
		if (link.FlushWithReply(code) == B_OK && code == B_OK
			&& link.Read(&stats, sizeof(stats)) == B_OK)
			SetValue(stats.mode == B_FRONT_COPY_CHANGED);
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what != 'fcSw') {
			BCheckBox::MessageReceived(message);
			return;
		}
		int32 mode = Value() != 0 ? B_FRONT_COPY_CHANGED : B_FRONT_COPY_STREAM;
		char path[B_PATH_NAME_LENGTH];
		if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, true, path,
				sizeof(path)) == B_OK) {
			strlcat(path, "/Renga", sizeof(path));
			mkdir(path, 0755);
			strlcat(path, "/framebuffer", sizeof(path));
			FILE* out = fopen(path, "w");
			if (out != NULL) {
				fprintf(out, "copy %s\n", mode == B_FRONT_COPY_CHANGED
					? "changed" : "stream");
				fclose(out);
			}
		}
		BPrivate::AppServerLink link;
		link.StartMessage(AS_SET_FRONT_COPY_MODE);
		link.Attach<int32>(mode);
		int32 code;
		link.FlushWithReply(code);
	}
};


/*!	Renga (batch 7): the boot loader's "native_mode" in the vesa driver
	settings (~/config/settings/kernel/drivers/vesa), which the BIOS and
	EFI loaders read: on (the default, no line) the monitor's native mode
	from EDID or the firmware; off the old choice. Other lines (a "mode"
	the vesa driver saved) are kept.
*/
static bool
vesa_settings_path(char* buffer, size_t size)
{
	char settings[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, false, settings,
			sizeof(settings)) != B_OK)
		return false;
	snprintf(buffer, size, "%s/kernel/drivers/vesa", settings);
	return true;
}


static bool
native_mode_enabled()
{
	char file[B_PATH_NAME_LENGTH];
	if (!vesa_settings_path(file, sizeof(file)))
		return true;
	FILE* in = fopen(file, "r");
	if (in == NULL)
		return true;
	bool enabled = true;
	char line[256];
	while (fgets(line, sizeof(line), in) != NULL) {
		if (strncmp(line, "native_mode", 11) == 0)
			enabled = strstr(line, "false") == NULL
				&& strstr(line, "off") == NULL;
	}
	fclose(in);
	return enabled;
}


static void
set_native_mode(bool enabled)
{
	char file[B_PATH_NAME_LENGTH];
	if (!vesa_settings_path(file, sizeof(file)))
		return;
	std::string kept;
	FILE* in = fopen(file, "r");
	if (in != NULL) {
		char line[256];
		while (fgets(line, sizeof(line), in) != NULL) {
			if (strncmp(line, "native_mode", 11) != 0)
				kept += line;
		}
		fclose(in);
	}
	if (!enabled)
		kept += "native_mode false\n";
	std::string temporary = std::string(file) + ".new";
	FILE* out = fopen(temporary.c_str(), "w");
	if (out == NULL)
		return;
	fputs(kept.c_str(), out);
	fclose(out);
	rename(temporary.c_str(), file);
}


/*!	Renga (M-4 PR 5): one restore point in the Boot and recovery list: an
	old state of the system location or, with home, of the user's own
	packages (which the boot menu does not start).
*/
class RestorePointItem : public BStringItem {
public:
	RestorePointItem(const char* label, const char* name, bool home)
		:
		BStringItem(label),
		fName(name != NULL ? name : ""),
		fHome(home)
	{
	}

	const std::string& Name() const { return fName; }
	bool IsHome() const { return fHome; }

private:
	std::string	fName;
	bool		fHome;
};


/*!	Boot and recovery: the restore points by date, the automatic recovery
	switch (through the Boot menu preferences' command line, which owns the
	kernel settings file), and the boot menu preferences for the rest.
	Renga (M-4 PR 5): also the old states of the user's own packages, a
	"Remove" button for the selected restore point (with a confirmation;
	"bootstate remove"), and how many restore points made before replacing
	Renga packages the automatic clean-up keeps.
*/
class BootPage : public BGroupView {
public:
	BootPage()
		:
		BGroupView("boot", B_VERTICAL)
	{
		// batch 6: the switch for every boot loader write
		fBootState = new BCheckBox("bootState", B_TRANSLATE(
			"Count starts and keep restore choices in the boot loader"),
			new BMessage(kMsgRecoveryOption));
		fRecovery = new BCheckBox("autoRecovery", B_TRANSLATE(
			"After two failed starts, open the boot menu with the last "
			"working system selected"), new BMessage(kMsgRecoveryOption));
		fNativeMode = new BCheckBox("nativeMode", B_TRANSLATE(
			"Start in the monitor's native resolution (off: the largest "
			"mode the firmware offers)"), new BMessage(kMsgRecoveryOption));
		fPoints = new BListView("restorePoints");
		fPoints->SetSelectionMessage(new BMessage(kMsgRestorePointSelected));
		BScrollView* scroll = new BScrollView("restorePointsScroll", fPoints,
			0, false, true);
		scroll->SetExplicitMinSize(BSize(300, 90));
		fRemove = new BButton("removeRestorePoint", B_TRANSLATE(
			"Remove" B_UTF8_ELLIPSIS), new BMessage(kMsgRemoveRestorePoint));
		fRemove->SetEnabled(false);
		fKeepRenga = new BSpinner("keepRengaRestorePoints", B_TRANSLATE(
			"Keep at most this many restore points made before replacing "
			"Renga packages:"), new BMessage(kMsgKeepRengaRestorePoints));
		fKeepRenga->SetRange(0,
			BPackageKit::BPrivate::RengaBoundary::kMaxKeepRestorePoints);
		fKeepRenga->SetToolTip(B_TRANSLATE("The clean-up of old states "
			"keeps this many of the newest restore points made before Renga "
			"packages were replaced, and removes older ones. 0 removes them "
			"all at the next clean-up. The last working system is never "
			"removed."));
		fKeepRengaRunner = NULL;
		BMessage* open = new BMessage(kMsgOpenPreference);
		open->AddString("id", "boot");
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("boot")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fBootState)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fRecovery)
			.End()
			.Add(fNativeMode)
			.Add(new BStringView("pointsLabel", B_TRANSLATE(
				"Restore points (saved before every update; start one from "
				"the boot menu):")))
			.Add(scroll)
			.AddGroup(B_HORIZONTAL)
				.Add(fRemove)
				.AddGlue()
			.End()
			.Add(fKeepRenga)
			.AddGroup(B_HORIZONTAL)
				.Add(new BButton("bootMenu", B_TRANSLATE(
					"Boot menu and Restart into" B_UTF8_ELLIPSIS), open))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fRecovery->SetTarget(this);
		fBootState->SetTarget(this);
		fNativeMode->SetTarget(this);
		fPoints->SetTarget(this);
		fRemove->SetTarget(this);
		fKeepRenga->SetTarget(this);
		_Show();
	}

	virtual void DetachedFromWindow()
	{
		if (fKeepRengaRunner != NULL) {
			delete fKeepRengaRunner;
			fKeepRengaRunner = NULL;
			BPackageKit::BPrivate::RengaBoundary::WriteKeepRestorePoints(
				fKeepRenga->Value());
		}
		BGroupView::DetachedFromWindow();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgRestorePointSelected:
				fRemove->SetEnabled(_SelectedPoint() != NULL);
				return;
			case kMsgRemoveRestorePoint:
				_RemoveSelected();
				return;
			case kMsgKeepRengaRestorePoints:
			{
				// written once the value stops changing (PR #95 review)
				delete fKeepRengaRunner;
				BMessage write(kMsgKeepRengaRestorePointsWrite);
				fKeepRengaRunner = new BMessageRunner(BMessenger(this),
					&write, 500000, 1);
				return;
			}
			case kMsgKeepRengaRestorePointsWrite:
				delete fKeepRengaRunner;
				fKeepRengaRunner = NULL;
				BPackageKit::BPrivate::RengaBoundary::WriteKeepRestorePoints(
					fKeepRenga->Value());
				return;
		}
		if (message->what != kMsgRecoveryOption) {
			BGroupView::MessageReceived(message);
			return;
		}
		BControl* source = NULL;
		message->FindPointer("source", (void**)&source);
		if (source == fNativeMode) {
			set_native_mode(fNativeMode->Value() != 0);
		} else if (source == fBootState) {
			run(fBootState->Value() != 0
				? "/boot/system/preferences/BootMenu --set-boot-state on"
				: "/boot/system/preferences/BootMenu --set-boot-state off");
		} else {
			run(fRecovery->Value() != 0
				? "/boot/system/preferences/BootMenu --set-auto-recovery on"
				: "/boot/system/preferences/BootMenu --set-auto-recovery off");
		}
		_Show();
	}

private:
	void _Show()
	{
		std::string shown;
		run("/boot/system/preferences/BootMenu --show 2>/dev/null", &shown);
		fRecovery->SetValue(shown.find("auto_recovery off")
			== std::string::npos);
		bool bootState = shown.find("boot_state off") == std::string::npos;
		fBootState->SetValue(bootState);
		fRecovery->SetEnabled(bootState);
		fNativeMode->SetValue(native_mode_enabled());

		fKeepRenga->SetValue(
			BPackageKit::BPrivate::RengaBoundary::KeepRestorePoints());
		_ShowPoints();
	}

	void _ShowPoints()
	{
		while (BListItem* item = fPoints->RemoveItem((int32)0))
			delete item;
		fRemove->SetEnabled(false);
		static char names[64][BootState::kNameLength];
		int total = 0;
		for (int home = 0; home < 2; home++) {
			char administrative[B_PATH_NAME_LENGTH];
			if (home != 0) {
				BootState::home_administrative_path(administrative,
					sizeof(administrative));
			} else {
				BootState::administrative_path(administrative,
					sizeof(administrative));
			}
			int count = BootState::list_restore_points_in(administrative,
				names, 64);
			for (int i = 0; i < count; i++) {
				char label[160];
				BootState::restore_point_label_in(administrative, names[i],
					label, sizeof(label));
				BString text(label);
				if (home != 0) {
					text.Prepend(B_TRANSLATE_COMMENT("Your own packages: ",
						"a restore point of the home folder's packages, "
						"which the boot menu does not start"));
				}
				fPoints->AddItem(new RestorePointItem(text.String(),
					names[i], home != 0));
			}
			total += count;
		}
		if (total == 0) {
			fPoints->AddItem(new BStringItem(B_TRANSLATE(
				"No restore points yet")));
		}
	}

	RestorePointItem* _SelectedPoint()
	{
		return dynamic_cast<RestorePointItem*>(
			fPoints->ItemAt(fPoints->CurrentSelection()));
	}

	void _RemoveSelected()
	{
		RestorePointItem* item = _SelectedPoint();
		if (item == NULL)
			return;
		BString question(B_TRANSLATE("Remove the restore point "
			"\"%label%\"? Its saved packages are deleted; the system as it "
			"was then can no longer be started."));
		question.ReplaceFirst("%label%", item->Text());
		BAlert* alert = new BAlert(B_TRANSLATE("Remove restore point"),
			question.String(), B_TRANSLATE("Remove"), B_TRANSLATE("Cancel"),
			NULL, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
		alert->SetShortcut(1, B_ESCAPE);
		if (alert->Go() != 0)
			return;

		const char* argv[5] = { "/bin/bootstate", "remove", NULL, NULL,
			NULL };
		int argc = 2;
		if (item->IsHome())
			argv[argc++] = "--home";
		argv[argc++] = item->Name().c_str();
		std::string output;
		if (run_argv(argv, &output) != 0) {
			BAlert* failed = new BAlert(B_TRANSLATE("Remove restore point"),
				output.c_str(), B_TRANSLATE("OK"), NULL, NULL,
				B_WIDTH_AS_USUAL, B_STOP_ALERT);
			failed->Go();
		}
		_ShowPoints();
	}

	BCheckBox*	fRecovery;
	BCheckBox*	fBootState;
	BCheckBox*	fNativeMode;
	BListView*	fPoints;
	BButton*	fRemove;
	BSpinner*	fKeepRenga;
	BMessageRunner* fKeepRengaRunner;
};


/*!	Devices and drivers (roadmap F-26/F-28, batch 5): every PCI device with
	its class and IDs, and which driver it has: a Linux driver through
	LinuxKPI (with its state: working, firmware missing, not installed,
	disabled at boot) or a native one. Haiku's device manager does not say
	which native driver bound a device, so those show "Native or none".
	Switching a Linux driver on or off, its settings and logs are in
	LinuxKPI Manager.
*/
using namespace LKPI;


class DriversPage : public BGroupView {
public:
	DriversPage()
		:
		BGroupView("devices", B_VERTICAL)
	{
		fList = new BColumnListView("deviceList", 0, B_FANCY_BORDER, true);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("Device"), 220, 60,
			500, B_TRUNCATE_END), 0);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("ID"), 80, 40, 120,
			B_TRUNCATE_END), 1);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("Driver"), 130, 60,
			300, B_TRUNCATE_END), 2);
		fList->AddColumn(new BStringColumn(B_TRANSLATE("State"), 170, 60,
			400, B_TRUNCATE_END), 3);
		fList->SetExplicitMinSize(BSize(400, 220));
		fSummary = new BStringView("devicesSummary", "");
		BMessage* open = new BMessage(kMsgOpenPreference);
		open->AddString("id", "devices");
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("devices")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fList, 1.0f)
			.Add(fSummary)
			.AddGroup(B_HORIZONTAL)
				.Add(new BButton("linuxkpiManager", B_TRANSLATE(
					"Linux drivers" B_UTF8_ELLIPSIS), open))
				.AddGlue()
			.End();
		_Fill();
	}

	int32 CountDevices() const { return fList->CountRows(); }

private:
	void _Fill()
	{
		BObjectList<PCIDevice, true> devices;
		ScanPCIDevices(devices);
		DriverCatalog catalog;
		catalog.Load();
		int32 linuxDrivers = 0;
		for (int32 i = 0; i < devices.CountItems(); i++) {
			const PCIDevice* device = devices.ItemAt(i);
			BString id;
			id.SetToFormat("%04x:%04x", device->vendor, device->device);
			const DeviceId* deviceId = NULL;
			Driver* driver = catalog.FindDriverFor(device->vendor,
				device->device, &deviceId);
			BString name(PCIClassName(device->classBase,
				device->classSub));
			BString driverName = B_TRANSLATE("Native or none");
			BString state;
			if (driver != NULL) {
				linuxDrivers++;
				if (deviceId != NULL && !deviceId->name.IsEmpty())
					name = deviceId->name;
				driverName.SetToFormat(B_TRANSLATE("Linux: %s"),
					driver->name.String());
				BStringList missing;
				if (deviceId != NULL)
					driver->MissingFirmware(*deviceId, missing);
				if (!driver->Installed())
					state = B_TRANSLATE("Driver not installed");
				else if (!missing.IsEmpty())
					state = B_TRANSLATE("Firmware missing");
				else if (!driver->interfaces.IsEmpty())
					state = B_TRANSLATE("Working");
				else if (!driver->enabledAtBoot)
					state = B_TRANSLATE("Disabled at boot");
				else
					state = B_TRANSLATE("Not running");
			}
			BRow* row = new BRow();
			row->SetField(new BStringField(name), 0);
			row->SetField(new BStringField(id), 1);
			row->SetField(new BStringField(driverName), 2);
			row->SetField(new BStringField(state), 3);
			fList->AddRow(row);
			printf("ControlPanel: device %s %s: %s %s\n", id.String(),
				name.String(), driverName.String(), state.String());
		}
		BString summary;
		summary.SetToFormat(B_TRANSLATE("%" B_PRId32 " devices, %" B_PRId32
			" with a Linux driver"), devices.CountItems(), linuxDrivers);
		fSummary->SetText(summary);
	}

	BColumnListView*	fList;
	BStringView*		fSummary;
};


/*!	Renga (relay M-22 item c): sets \a parameter in the driver settings
	file \a settings (~/config/settings/kernel/drivers/<settings>) to \a
	value, or removes its line when \a value is NULL (the driver's
	default). Other lines are kept; the file is replaced through a
	temporary file. Like set_native_mode(), for one-line switches.
*/
static void
set_driver_parameter(const char* settings, const char* parameter,
	const char* value)
{
	char file[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, true, file,
			sizeof(file)) != B_OK)
		return;
	strlcat(file, "/kernel", sizeof(file));
	mkdir(file, 0755);
	strlcat(file, "/drivers", sizeof(file));
	mkdir(file, 0755);
	strlcat(file, "/", sizeof(file));
	strlcat(file, settings, sizeof(file));

	size_t length = strlen(parameter);
	std::string kept;
	FILE* in = fopen(file, "r");
	if (in != NULL) {
		char line[256];
		while (fgets(line, sizeof(line), in) != NULL) {
			const char* start = line + strspn(line, " \t");
			if (strncmp(start, parameter, length) == 0
				&& (start[length] == ' ' || start[length] == '\t'
					|| start[length] == '\n' || start[length] == '\0'))
				continue;
			kept += line;
		}
		fclose(in);
	}
	if (value != NULL) {
		kept += parameter;
		kept += " ";
		kept += value;
		kept += "\n";
	}
	if (kept.empty()) {
		unlink(file);
		return;
	}
	std::string temporary = std::string(file) + ".new";
	FILE* out = fopen(temporary.c_str(), "w");
	if (out == NULL)
		return;
	fputs(kept.c_str(), out);
	fclose(out);
	rename(temporary.c_str(), file);
}


/*!	Renga (relay M-22 item c): the switches of the laptop input drivers
	from RenkuOS, on the "Mouse, keyboard and touchpad" page. Each writes
	one line in its driver's settings file (<laptop_input_settings.h>,
	<synaptics_intertouch.h>); the drivers read them when they look at a
	device, so a change takes effect at the next start.
*/
class LaptopInputView : public BBox {
public:
	LaptopInputView()
		:
		BBox("laptopInput")
	{
		SetLabel(B_TRANSLATE("Laptop touchpads and keys"));

		BPopUpMenu* menu = new BPopUpMenu("intertouch");
		const char* labels[] = { B_TRANSLATE("Automatic"), B_TRANSLATE("On"),
			B_TRANSLATE("Off") };
		for (int32 i = 0; i < 3; i++) {
			BMessage* message = new BMessage(kMsgInterTouch);
			message->AddInt32("mode", i);
			menu->AddItem(new BMenuItem(labels[i], message));
		}
		// the label on its own line keeps the page narrow at large fonts
		BStringView* interTouchLabel = new BStringView("interTouchLabel",
			B_TRANSLATE("Synaptics touchpads over SMBus (InterTouch):"));
		fInterTouch = new BMenuField("interTouch", NULL, menu);
		fInterTouch->SetToolTip(B_TRANSLATE("Automatic uses SMBus for the "
			"touchpads known to work with it; otherwise they stay on PS/2."));

		fPrecision = new BCheckBox("precisionTouchpad",
			B_TRANSLATE("Precision Touchpads over I2C"),
			new BMessage(kMsgPrecision));
		fPrecision->SetToolTip(B_TRANSLATE("Several fingers: two finger "
			"scrolling and tapping. Off, the touchpad works as a mouse."));
		fElan = new BCheckBox("elanTouchpad",
			B_TRANSLATE("Elan I2C touchpads"), new BMessage(kMsgElan));
		fElan->SetToolTip(B_TRANSLATE("The Elan protocol, for the touchpads "
			"of Chromebooks and other laptops."));
		fThinkPad = new BCheckBox("thinkpadKeys",
			B_TRANSLATE("ThinkPad Fn keys"), new BMessage(kMsgThinkPad));
		fThinkPad->SetToolTip(B_TRANSLATE("Volume, brightness and "
			"microphone mute keys."));

		BView* note = new BPrivate::WrappingNote("laptopInputNote",
			B_TRANSLATE("Changes take effect after a restart."));

		BLayoutBuilder::Group<>(this, B_VERTICAL)
			.SetInsets(B_USE_DEFAULT_SPACING, B_USE_BIG_SPACING,
				B_USE_DEFAULT_SPACING, B_USE_DEFAULT_SPACING)
			.AddGroup(B_VERTICAL, B_USE_HALF_ITEM_SPACING)
				.Add(interTouchLabel)
				.AddGroup(B_HORIZONTAL)
					.Add(fInterTouch)
					.AddGlue()
				.End()
			.End()
			.Add(fPrecision)
			.Add(fElan)
			.Add(fThinkPad)
			.Add(note);
	}

	virtual void AttachedToWindow()
	{
		BBox::AttachedToWindow();
		fInterTouch->Menu()->SetTargetForItems(this);
		fPrecision->SetTarget(this);
		fElan->SetTarget(this);
		fThinkPad->SetTarget(this);

		// the InterTouch line has three states: none, true or false
		int32 mode = 0;
		void* handle = load_driver_settings(SYNAPTICS_INTERTOUCH_SETTINGS);
		if (handle != NULL) {
			const char* value = get_driver_parameter(handle,
				SYNAPTICS_INTERTOUCH_PARAMETER, NULL, NULL);
			if (value != NULL) {
				mode = get_driver_boolean_parameter(handle,
					SYNAPTICS_INTERTOUCH_PARAMETER, true, true) ? 1 : 2;
			}
			unload_driver_settings(handle);
		}
		BMenuItem* item = fInterTouch->Menu()->ItemAt(mode);
		if (item != NULL)
			item->SetMarked(true);

		fPrecision->SetValue(laptop_input_setting(LAPTOP_INPUT_PTP_SETTINGS,
			LAPTOP_INPUT_PTP_PARAMETER, true));
		fElan->SetValue(laptop_input_setting(LAPTOP_INPUT_ELAN_SETTINGS,
			LAPTOP_INPUT_ELAN_PARAMETER, true));
		fThinkPad->SetValue(laptop_input_setting(LAPTOP_INPUT_HKEY_SETTINGS,
			LAPTOP_INPUT_HKEY_PARAMETER, true));
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgInterTouch:
			{
				int32 mode = message->GetInt32("mode", 0);
				set_driver_parameter(SYNAPTICS_INTERTOUCH_SETTINGS,
					SYNAPTICS_INTERTOUCH_PARAMETER,
					mode == 1 ? "true" : mode == 2 ? "false" : NULL);
				break;
			}
			case kMsgPrecision:
				_SetSwitch(fPrecision, LAPTOP_INPUT_PTP_SETTINGS,
					LAPTOP_INPUT_PTP_PARAMETER);
				break;
			case kMsgElan:
				_SetSwitch(fElan, LAPTOP_INPUT_ELAN_SETTINGS,
					LAPTOP_INPUT_ELAN_PARAMETER);
				break;
			case kMsgThinkPad:
				_SetSwitch(fThinkPad, LAPTOP_INPUT_HKEY_SETTINGS,
					LAPTOP_INPUT_HKEY_PARAMETER);
				break;
			default:
				BBox::MessageReceived(message);
		}
	}

private:
	// on is the default, so it removes the line
	void _SetSwitch(BCheckBox* box, const char* settings,
		const char* parameter)
	{
		set_driver_parameter(settings, parameter,
			box->Value() != 0 ? NULL : "false");
	}

	static const uint32 kMsgInterTouch = 'lpIT';
	static const uint32 kMsgPrecision = 'lpPT';
	static const uint32 kMsgElan = 'lpEL';
	static const uint32 kMsgThinkPad = 'lpTP';

	BMenuField*	fInterTouch;
	BCheckBox*	fPrecision;
	BCheckBox*	fElan;
	BCheckBox*	fThinkPad;
};


/*!	A page whose settings are still in their own preference: what it holds
	and a button that opens it.
*/
class PreferencePage : public BGroupView {
public:
	PreferencePage(const PageInfo* page, BView* extra = NULL)
		:
		BGroupView(page->id, B_VERTICAL)
	{
		BLayoutBuilder::Group<> builder(this);
		builder
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(page))
			.Add(new BSeparatorView(B_HORIZONTAL));
		for (size_t s = 0; s < sizeof(kSettings) / sizeof(kSettings[0]);
				s++) {
			if (strcmp(kSettings[s].page, page->id) == 0
				&& !kSettings[s].onPage) {
				BString text("• ");
				text << kSettings[s].name;
				builder.Add(new BStringView(kSettings[s].name, text));
			}
		}
		BMessage* open = new BMessage(kMsgOpenPreference);
		open->AddString("id", page->id);
		BString label;
		BPath program(page->program);
		label.SetToFormat(B_TRANSLATE("Open %s" B_UTF8_ELLIPSIS),
			program.Leaf());
		BButton* button = new BButton("open", label, open);
		button->SetEnabled(page->program != NULL
			&& access(page->program, X_OK) == 0);
		builder
			.AddGroup(B_HORIZONTAL)
				.Add(button)
				.AddGlue()
			.End();
		// Renga (M-22 item c): switches kept on the page itself
		if (extra != NULL)
			builder.Add(extra);
		builder.AddGlue();
	}
};


// #pragma mark - scrolling pages


/*!	Holds a page at its preferred size inside a BScrollView, so that tall
	pages (Displays, Audio) fit on small screens: the window keeps a
	modest minimum size and the page scrolls.

	Batch 12 (large-font audit): the sizes come from the font and the page
	instead of fixed pixels. The minimum width is the page's own minimum
	width, so that nothing on it is cut off, but at most \a maxWidth (what
	the screen leaves beside the sidebar); a page that needs more than that
	gets a horizontal scroll bar too (see scrolling()). Before, the minimum
	was a fixed 360x200 and the page was laid out wider than the visible
	area with no way to reach its right side; an earlier attempt that
	returned the page's minimum unbounded made the window's minimum (the
	largest page's, through the card layout and B_AUTO_UPDATE_SIZE_LIMITS)
	wider than a 1024-pixel screen at a 20-point font, which is why it was
	reverted.
*/
class PageScroller : public BView {
public:
	PageScroller(BView* page, float maxWidth)
		:
		BView(page->Name(), B_WILL_DRAW | B_FRAME_EVENTS),
		fPage(page),
		fMaxWidth(maxWidth)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		AddChild(page);
	}

	virtual void AttachedToWindow()
	{
		BView::AttachedToWindow();
		_Layout();
	}

	virtual void FrameResized(float width, float height)
	{
		BView::FrameResized(width, height);
		_Layout();
	}

	virtual BSize MinSize()
	{
		float plain = be_plain_font->Size();
		return BSize(std::min(fPage->MinSize().width, fMaxWidth),
			ceilf(plain * 16));
	}

	virtual BSize PreferredSize()
	{
		BSize size = fPage->PreferredSize();
		BRect screen = BScreen().Frame();
		return BSize(std::min(size.width, fMaxWidth),
			std::min(size.height, floorf(screen.Height() * 0.75f)));
	}

	virtual BSize MaxSize()
	{
		return BSize(B_SIZE_UNLIMITED, B_SIZE_UNLIMITED);
	}

private:
	void _Layout()
	{
		BSize preferred = fPage->PreferredSize();
		BSize minimum = fPage->MinSize();
		float width = std::max(Bounds().Width(), minimum.width);
		float height = std::max(Bounds().Height(),
			std::max(preferred.height, minimum.height));
		fPage->MoveTo(0, 0);
		fPage->ResizeTo(width, height);
		float step = ceilf(be_plain_font->Size() * 1.6f);
		if (BScrollBar* bar = ScrollBar(B_VERTICAL)) {
			float range = std::max(0.0f, height - Bounds().Height());
			bar->SetRange(0, range);
			bar->SetProportion(range > 0
				? Bounds().Height() / height : 1.0f);
			bar->SetSteps(step, Bounds().Height());
		}
		if (BScrollBar* bar = ScrollBar(B_HORIZONTAL)) {
			float range = std::max(0.0f, width - Bounds().Width());
			bar->SetRange(0, range);
			bar->SetProportion(range > 0
				? Bounds().Width() / width : 1.0f);
			bar->SetSteps(step, Bounds().Width());
		}
	}

	BView*	fPage;
	float	fMaxWidth;
};


/*!	A page in its scroll view; a horizontal scroll bar only for a page
	wider than \a maxWidth (a very large font on a small screen).
*/
static BView*
scrolling(BView* page, float maxWidth)
{
	bool horizontal = page->MinSize().width > maxWidth;
	BScrollView* scroll = new BScrollView(page->Name(),
		new PageScroller(page, maxWidth), 0, horizontal, true, B_NO_BORDER);
	return scroll;
}


// #pragma mark - window


class PageItem : public BStringItem {
public:
	PageItem(const PageInfo* page, uint32 level)
		:
		BStringItem(page != NULL ? page->title : "", level),
		fPage(page)
	{
	}

	PageItem(const char* category)
		:
		BStringItem(category, 0),
		fPage(NULL)
	{
	}

	const PageInfo* Page() const { return fPage; }

private:
	const PageInfo*	fPage;
};


/*!	Keys of the search field and the results list (Control Panel audit,
	decision 8, review 2 and 3): Escape clears the search (or goes back
	to the field from the results), Down goes from the field to the
	results, Return opens the selected (or first) result. Arrow keys in
	the results only select; a click still opens at once.
*/
class SearchKeysFilter : public BMessageFilter {
public:
	SearchKeysFilter(BHandler* target, bool results)
		:
		BMessageFilter(B_ANY_DELIVERY, B_ANY_SOURCE),
		fTarget(target),
		fResults(results)
	{
	}

	virtual filter_result Filter(BMessage* message, BHandler** target)
	{
		if (message->what == B_MOUSE_DOWN) {
			if (fResults)
				KeyboardSelection() = false;
			return B_DISPATCH_MESSAGE;
		}
		if (message->what != B_KEY_DOWN)
			return B_DISPATCH_MESSAGE;
		int8 byte = 0;
		message->FindInt8("byte", &byte);
		if (fResults)
			KeyboardSelection() = true;
		uint32 what = 0;
		if (byte == B_ESCAPE)
			what = fResults ? kMsgFocusSearch : 'escs';
		else if (!fResults && byte == B_DOWN_ARROW)
			what = 'srdn';
		else if (!fResults && byte == B_ENTER)
			what = 'sren';
		if (what == 0)
			return B_DISPATCH_MESSAGE;
		BMessenger(fTarget).SendMessage(what);
		return B_SKIP_MESSAGE;
	}

	static bool& KeyboardSelection()
	{
		static bool sKeyboard = false;
		return sKeyboard;
	}

private:
	BHandler*	fTarget;
	bool		fResults;
};


class ControlPanelWindow : public BWindow {
public:
	ControlPanelWindow(const char* pageID)
		:
		BWindow(BRect(80, 60, 900, 620), B_TRANSLATE_SYSTEM_NAME(
			"Control Panel"), B_TITLED_WINDOW, B_QUIT_ON_WINDOW_CLOSE
				| B_AUTO_UPDATE_SIZE_LIMITS)
	{
		fSearch = new BTextControl("search", NULL, "",
			new BMessage(kMsgSearchChanged));
		fSearch->SetModificationMessage(new BMessage(kMsgSearchChanged));
		fSearch->SetToolTip(B_TRANSLATE("Search every setting (Command+F)"));
		fSearch->TextView()->AddFilter(new SearchKeysFilter(this, false));

		fSidebar = new BOutlineListView("sidebar");
		fSidebar->SetSelectionMessage(new BMessage(kMsgPageSelected));
		std::map<std::string, PageItem*> categories;
		const char* order[] = { "Hardware", "Network", "Privacy", "System",
			"Appearance" };
		for (size_t c = 0; c < 5; c++) {
			PageItem* category = new PageItem(order[c]);
			fSidebar->AddItem(category);
			// AddUnder() puts an item first: add them last to first
			for (size_t i = sizeof(kPages) / sizeof(kPages[0]); i-- > 0;) {
				if (strcmp(kPages[i].category, order[c]) == 0)
					fSidebar->AddUnder(new PageItem(&kPages[i], 1), category);
			}
		}
		BScrollView* sidebarScroll = new BScrollView("sidebarScroll",
			fSidebar, 0, false, true);

		// batch 12: the sidebar as wide as its longest item at the current
		// font (measured as BOutlineListView measures it: the text, the
		// item's label spacing, the latch and one indentation per level),
		// plus its scroll bar and frame; before, it was held to 190-220
		// pixels and cut "Streaming and privacy" off at larger fonts
		float sidebarWidth = 0;
		float plain = be_plain_font->Size();
		float spacing = be_control_look->DefaultItemSpacing();
		for (int32 i = 0; i < fSidebar->FullListCountItems(); i++) {
			PageItem* item = dynamic_cast<PageItem*>(
				fSidebar->FullListItemAt(i));
			if (item == NULL)
				continue;
			float width = be_plain_font->StringWidth(item->Text())
				+ be_control_look->DefaultLabelSpacing() + plain
				+ (item->OutlineLevel() + 1) * spacing;
			sidebarWidth = std::max(sidebarWidth, width);
		}
		sidebarWidth = ceilf(sidebarWidth
			+ be_control_look->GetScrollBarWidth(B_VERTICAL) + 4);
		sidebarScroll->SetExplicitMinSize(BSize(sidebarWidth,
			ceilf(plain * 16)));
		sidebarScroll->SetExplicitMaxSize(BSize(sidebarWidth,
			B_SIZE_UNLIMITED));
		fSearch->SetExplicitMaxSize(BSize(sidebarWidth, B_SIZE_UNSET));

		// what the screen leaves for a page beside the sidebar
		BRect screen = BScreen().Frame();
		float inset = be_control_look->ComposeSpacing(B_USE_WINDOW_SPACING);
		float pageMaxWidth = std::max(ceilf(plain * 24),
			screen.Width() - sidebarWidth - 3 * inset
				- be_control_look->GetScrollBarWidth(B_VERTICAL)
				- 20);

		fResults = new BListView("results");
		fResults->SetInvocationMessage(new BMessage(kMsgResultInvoked));
		fResults->SetSelectionMessage(new BMessage(kMsgResultSelected));
		fResults->AddFilter(new SearchKeysFilter(this, true));

		fCards = new BCardLayout();
		BView* cards = new BView("pages", 0, fCards);
		cards->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		fCards->AddView(new BScrollView("resultsScroll", fResults, 0, false,
			true));
		for (size_t i = 0; i < sizeof(kPages) / sizeof(kPages[0]); i++)
			fCards->AddView(scrolling(_MakePage(&kPages[i]), pageMaxWidth));

		BLayoutBuilder::Group<>(this, B_HORIZONTAL, 0)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_WINDOW_SPACING, B_USE_WINDOW_SPACING, 0,
					B_USE_WINDOW_SPACING)
				.Add(fSearch)
				.Add(sidebarScroll)
			.End()
			.Add(cards, 1.0f);

		_ShowPage(pageID != NULL ? pageID : "displays");

		// batch 12: the window at its layout's preferred size, clamped to
		// the screen (it stays resizable down to the layout's minimum)
		BSize preferred = GetLayout()->PreferredSize();
		BSize minimum = GetLayout()->MinSize();
		float width = std::min(preferred.width, screen.Width() - 2 * inset);
		float height = std::min(preferred.height,
			screen.Height() - 2 * inset - 30);
		ResizeTo(std::max(width, minimum.width),
			std::max(height, minimum.height));
		CenterOnScreen();

		// typing goes to the search at once (review 3: nothing had focus)
		AddShortcut('F', B_COMMAND_KEY, new BMessage(kMsgFocusSearch));
		fSearch->MakeFocus(true);

		// the sidebar is laid out when the window is shown: scroll to
		// the open page then (scrolling now, in a list still a few pixels
		// high, hid the "Hardware" heading)
		PostMessage(kMsgScrollSidebar);
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSearchChanged:
				_Search(fSearch->Text());
				break;
			case kMsgPageSelected:
			{
				int32 index = fSidebar->CurrentSelection();
				PageItem* item = dynamic_cast<PageItem*>(fSidebar->ItemAt(
					index));
				if (item != NULL && item->Page() == NULL) {
					// a category is a heading, not a stop (review 3): go on
					// to the page in the direction the selection moved, or
					// its first page for a click
					int32 step = index < fSidebarIndex ? -1 : 1;
					int32 next = index + step;
					if (next < 0)
						next = index + 1;
					if (!item->IsExpanded())
						fSidebar->Expand(item);
					if (next >= 0 && next < fSidebar->CountItems()) {
						fSidebar->Select(next);
						fSidebar->ScrollToSelection();
					}
					break;
				}
				fSidebarIndex = index;
				if (item != NULL)
					_ShowPage(item->Page()->id, false);
				break;
			}
			case kMsgResultSelected:
				// a click opens at once; arrow keys only move (review 2)
				if (SearchKeysFilter::KeyboardSelection())
					break;
				// fall through
			case kMsgResultInvoked:
			{
				int32 index = fResults->CurrentSelection();
				if (index >= 0 && index < (int32)fResultPages.size())
					_ShowPage(fResultPages[index].c_str());
				break;
			}
			case kMsgScrollSidebar:
				fSidebar->ScrollTo(0, 0);
				fSidebar->ScrollToSelection();
				break;
			case kMsgFocusSearch:
				fSearch->MakeFocus(true);
				fSearch->TextView()->SelectAll();
				break;
			case 'escs':
				// Escape in the search: clear it (back to the page)
				if (fSearch->Text()[0] != '\0') {
					fSearch->SetText("");
					_Search("");
				}
				break;
			case 'srdn':
				// Down from the search: into the results
				if (!fResultPages.empty()) {
					SearchKeysFilter::KeyboardSelection() = true;
					fResults->MakeFocus(true);
					if (fResults->CurrentSelection() < 0)
						fResults->Select(0);
				}
				break;
			case 'sren':
			{
				// Return in the search: the first result
				if (!fResultPages.empty())
					_ShowPage(fResultPages[0].c_str());
				break;
			}
			case kMsgTestState:
			{
				BMessage reply(B_REPLY);
				BView* focus = CurrentFocus();
				reply.AddString("focus", focus == NULL ? ""
					: focus == fSearch->TextView() ? "search"
					: focus->Name());
				reply.AddString("page", fCurrent.c_str());
				int32 selected = fSidebar->CurrentSelection();
				BStringItem* item = dynamic_cast<BStringItem*>(
					fSidebar->ItemAt(selected));
				reply.AddString("sidebar", item != NULL ? item->Text() : "");
				// visible: its middle is in view (BListView's scroll range
				// stops a pixel short of the last item's bottom)
				BRect frame = fSidebar->ItemFrame(selected);
				reply.AddBool("sidebar_visible", selected >= 0
					&& fSidebar->Bounds().Contains(BPoint(frame.left,
						(frame.top + frame.bottom) / 2)));
				reply.AddFloat("sidebar_top", fSidebar->Bounds().top);
				BRect itemFrame = fSidebar->ItemFrame(selected);
				BRect bounds = fSidebar->Bounds();
				BString geometry;
				geometry.SetToFormat("item %g-%g in %g-%g", itemFrame.top,
					itemFrame.bottom, bounds.top, bounds.bottom);
				reply.AddString("sidebar_geometry", geometry);
				reply.AddInt32("results", fResultPages.size());
				reply.AddInt32("result_selected",
					fResults->CurrentSelection());
				message->SendReply(&reply);
				break;
			}
			case kMsgTestKey:
			{
				// as if typed: to the view with the focus, or to "view"
				const char* name;
				if (message->FindString("view", &name) == B_OK) {
					if (BView* view = FindView(name))
						view->MakeFocus(true);
				}
				int8 byte = message->GetInt8("byte", 0);
				BMessage key(B_KEY_DOWN);
				char bytes[2] = { (char)byte, '\0' };
				key.AddString("bytes", bytes);
				key.AddInt8("byte", byte);
				key.AddInt32("raw_char", byte);
				key.AddInt32("modifiers", message->GetInt32("modifiers", 0));
				key.AddInt32("key", 0);
				key.AddInt64("when", system_time());
				if (BView* focus = CurrentFocus())
					PostMessage(&key, focus);
				break;
			}
			case kMsgOpenPreference:
			{
				const PageInfo* page = find_page(message->GetString("id", ""));
				if (page != NULL && page->program != NULL) {
					const char* path = page->program;
					entry_ref ref;
					if (get_ref_for_path(path, &ref) == B_OK)
						be_roster->Launch(&ref);
				}
				break;
			}
			case kMsgSearch:
			{
				fSearch->SetText(message->GetString("text", ""));
				_Search(fSearch->Text());
				BMessage reply(B_REPLY);
				for (int32 i = 0; i < fResults->CountItems(); i++) {
					reply.AddString("result",
						((BStringItem*)fResults->ItemAt(i))->Text());
				}
				message->SendReply(&reply);
				break;
			}
			case kMsgShowPage:
			{
				_ShowPage(message->GetString("id", ""));
				BMessage reply(B_REPLY);
				reply.AddString("page", fCurrent.c_str());
				message->SendReply(&reply);
				break;
			}
			default:
				BWindow::MessageReceived(message);
		}
	}

private:
	BView* _MakePage(const PageInfo* page)
	{
		if (strcmp(page->id, "displays") == 0) {
			BGroupView* group = new BGroupView("displays", B_VERTICAL);
			BLayoutBuilder::Group<>(group)
				.SetInsets(B_USE_WINDOW_SPACING)
				.Add(page_heading(page))
				.Add(new DisplaysView())
				.Add(new FrontCopySwitch());
			return group;
		}
		if (strcmp(page->id, "audio") == 0) {
			BGroupView* group = new BGroupView("audio", B_VERTICAL);
			BLayoutBuilder::Group<>(group)
				.SetInsets(B_USE_WINDOW_SPACING)
				.Add(page_heading(page))
				.Add(new AudioSettingsView());
			return group;
		}
		if (strcmp(page->id, "renguin") == 0) {
			BGroupView* group = new BGroupView("renguin", B_VERTICAL);
			BLayoutBuilder::Group<>(group)
				.SetInsets(B_USE_WINDOW_SPACING)
				.Add(page_heading(page))
				.Add(new RenguinView());
			return group;
		}
		if (strcmp(page->id, "workspaces") == 0)
			return create_windows_page();
		if (strcmp(page->id, "streaming") == 0)
			return new StreamingPage();
		if (strcmp(page->id, "devices") == 0)
			return new DriversPage();
		if (strcmp(page->id, "boot") == 0)
			return new BootPage();
		if (strcmp(page->id, "input") == 0)
			return new PreferencePage(page, new LaptopInputView());
		return new PreferencePage(page);
	}

	void _ShowPage(const char* id, bool selectInSidebar = true)
	{
		for (size_t i = 0; i < sizeof(kPages) / sizeof(kPages[0]); i++) {
			if (strcmp(kPages[i].id, id) != 0)
				continue;
			fCards->SetVisibleItem((int32)i + 1);
			fCurrent = id;
			printf("ControlPanel: page %s\n", id);
			if (selectInSidebar) {
				for (int32 j = 0; j < fSidebar->FullListCountItems(); j++) {
					PageItem* item = dynamic_cast<PageItem*>(
						fSidebar->FullListItemAt(j));
					if (item != NULL && item->Page() == &kPages[i]) {
						fSidebar->Select(fSidebar->IndexOf(item));
						// review 3: the open page was off the sidebar's
						// visible part at larger sizes
						if (!IsHidden())
							fSidebar->ScrollToSelection();
						fSidebarIndex = fSidebar->CurrentSelection();
						break;
					}
				}
			}
			return;
		}
	}

	void _Search(const char* text)
	{
		while (BListItem* item = fResults->RemoveItem((int32)0))
			delete item;
		fResultPages.clear();
		if (text == NULL || text[0] == '\0') {
			_ShowPage(fCurrent.empty() ? "displays" : fCurrent.c_str());
			return;
		}
		std::vector<std::pair<const PageInfo*, std::string> > results
			= search(text);
		for (size_t i = 0; i < results.size(); i++) {
			BString label;
			label << results[i].second.c_str() << "  —  "
				<< results[i].first->title;
			fResults->AddItem(new BStringItem(label));
			fResultPages.push_back(results[i].first->id);
		}
		if (results.empty())
			fResults->AddItem(new BStringItem(B_TRANSLATE("Nothing found")));
		fCards->SetVisibleItem((int32)0);
	}

	BTextControl*		fSearch;
	BOutlineListView*	fSidebar;
	BListView*			fResults;
	std::vector<std::string> fResultPages;
	BCardLayout*		fCards;
	std::string			fCurrent;
	int32				fSidebarIndex = -1;
};


class ControlPanelApp : public BApplication {
public:
	ControlPanelApp(const char* page)
		:
		BApplication(kSignature),
		fPage(page),
		fWindow(NULL)
	{
	}

	virtual void ReadyToRun()
	{
		fWindow = new ControlPanelWindow(fPage);
		fWindow->Show();
	}

	/*!	"--page <id>" when the Control Panel is running already (it is
		single launch): the Deskbar search opens a page that way when it
		cannot send kMsgShowPage (batch 9).
	*/
	virtual void ArgvReceived(int32 argc, char** argv)
	{
		if (argc == 3 && strcmp(argv[1], "--page") == 0 && fWindow != NULL) {
			BMessage show(kMsgShowPage);
			show.AddString("id", argv[2]);
			fWindow->PostMessage(&show);
			fWindow->Activate();
		}
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSearch:
			case kMsgShowPage:
			case kMsgTestState:
			case kMsgTestKey:
				fWindow->PostMessage(message);
				break;
			default:
				BApplication::MessageReceived(message);
		}
	}

private:
	const char*			fPage;
	ControlPanelWindow*	fWindow;
};


int
main(int argc, char** argv)
{
	if (argc == 3 && strcmp(argv[1], "--search") == 0) {
		std::vector<std::pair<const PageInfo*, std::string> > results
			= search(argv[2]);
		for (size_t i = 0; i < results.size(); i++) {
			printf("%s\t%s\t%s\n", results[i].first->id,
				results[i].first->title, results[i].second.c_str());
		}
		return results.empty() ? 1 : 0;
	}
	if (argc == 2 && strcmp(argv[1], "--pages") == 0) {
		for (size_t i = 0; i < sizeof(kPages) / sizeof(kPages[0]); i++) {
			printf("%s\t%s\t%s\n", kPages[i].id, kPages[i].category,
				kPages[i].title);
		}
		return 0;
	}
	const char* page = NULL;
	if (argc == 3 && strcmp(argv[1], "--page") == 0)
		page = argv[2];
	else if (argc != 1) {
		fprintf(stderr, "usage: ControlPanel [--page <id> | --search <text> "
			"| --pages]\n");
		return 1;
	}

	ControlPanelApp app(page);
	app.Run();
	return 0;
}
