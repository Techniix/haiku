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
#include <be_apps/Tracker/Background.h>
#include <FilePanel.h>
#include <NodeInfo.h>
#include <fs_attr.h>
#include <Application.h>
#include <Box.h>
#include <ByteOrder.h>
#include <Button.h>
#include <CardLayout.h>
#include <Catalog.h>
#include <CheckBox.h>
#include <ColumnListView.h>
#include <ColumnTypes.h>
#include <ControlLook.h>
#include <Deskbar.h>
#include <Directory.h>
#include <File.h>
#include <FindDirectory.h>
#include <GroupView.h>
#include <Input.h>
#include <LayoutBuilder.h>
#include <ListView.h>
#include <DateFormat.h>
#include <FormattingConventions.h>
#include <Language.h>
#include <Locale.h>
#include <Beep.h>
#include <MediaFiles.h>
#include <LocaleRoster.h>
#include <NumberFormat.h>
#include <TimeFormat.h>
#include <MessageFilter.h>
#include <MenuField.h>
#include <MenuItem.h>
#include <MessageRunner.h>
#include <NetworkDevice.h>
#include <NetworkInterface.h>
#include <NetworkRoster.h>
#include <NodeMonitor.h>
#include <OutlineListView.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <Roster.h>
#include <Screen.h>
#include <ScrollBar.h>
#include <ScrollView.h>
#include <Slider.h>
#include <Spinner.h>
#include <SeparatorView.h>
#include <StringItem.h>
#include <StringList.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <TimeZone.h>
#include <Volume.h>
#include <VolumeRoster.h>
#include <Window.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <driver_settings.h>
#include <fs_info.h>
#include <net/if.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <AppServerLink.h>
#include <DecorInfo.h>
#include <syscalls.h>
#include <package/PackageRoster.h>
#include <DeskbarPrivate.h>
#include <tracker_private.h>
#include <MountServer.h>
// (the media private headers have a Notifications.h of their own)
#include <../notification/Notifications.h>
#include <Keymap.h>
#include <ShortcutKeyStyle.h>
#include <input_globals.h>
#include <StringForSize.h>
#include <RosterPrivate.h>
#include <FrontCopyInfo.h>
#include <MutableLocaleRoster.h>
#include <WindowPrivate.h>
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
#include "WaylandSwitch.h"
#include "LinuxKPIManage.h"
#include "RenguinView.h"
#include "DriversPage.h"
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
// piece 8: the boot menu and "Restart into", from BootMenu
static const uint32 kMsgBootMenuOption = 'bmop';
// piece 9
static const uint32 kMsgWaylandSwitch = 'wlsw';
// piece 10
static const uint32 kMsgScreenOff = 'pwso';
static const uint32 kMsgSwap = 'stSw';
static const uint32 kMsgMount = 'stMt';
// piece 11: Keyboard
static const uint32 kMsgKeyboardLayout = 'kbLy';
static const uint32 kMsgShortcutKey = 'kbSk';
static const uint32 kMsgRepeatRate = 'kbRr';
static const uint32 kMsgRepeatDelay = 'kbRd';
// piece 11: Mouse
static const uint32 kMsgMouseSpeed = 'msSp';
static const uint32 kMsgMouseAcceleration = 'msAc';
static const uint32 kMsgClickSpeed = 'msCk';
static const uint32 kMsgPrimaryButton = 'msPb';
static const uint32 kMsgFocusMode = 'msFm';
// piece 11: Notifications
static const uint32 kMsgNotificationSetting = 'ntSt';
static const uint32 kMsgSessionBus = 'ntBs';
// piece 11: Deskbar
static const uint32 kMsgDeskbarSwitch = 'dbSw';
static const uint32 kMsgDeskbarLocation = 'dbLc';
static const uint32 kMsgStartDeskbar = 'dbSt';
// piece 11: Tracker
static const uint32 kMsgTrackerSwitch = 'trSw';
// piece 11: Time
static const uint32 kMsgTimeRTC = 'tmRc';
// piece 11: Network
static const uint32 kMsgNetworkUse = 'nwUs';
// piece 11: Software
static const uint32 kMsgSoftwareGuard = 'swGd';
// Q-23 (working answer A): Appearance
static const uint32 kMsgAppearanceTextSize = 'apTs';
static const uint32 kMsgAppearanceDecor = 'apDc';
static const uint32 kMsgAppearanceArrows = 'apAr';
static const uint32 kMsgAppearanceSubpixel = 'apSp';
// A-25: Desktop background
static const uint32 kMsgBackgroundPicture = 'bgPc';
static const uint32 kMsgBackgroundChoose = 'bgCh';
static const uint32 kMsgBackgroundPlacement = 'bgPl';
static const uint32 kMsgBackgroundColour = 'bgCo';
static const uint32 kMsgBackgroundOutline = 'bgOl';
// A-25: Screen saver
static const uint32 kMsgSaverStart = 'ssSt';
static const uint32 kMsgSaverModule = 'ssMd';
static const uint32 kMsgLocaleLanguage = 'lcLg';
static const uint32 kMsgLocaleFormats = 'lcFm';
static const uint32 kMsgLocaleClock = 'lcCk';
static const uint32 kMsgLocaleNames = 'lcNm';
static const uint32 kMsgSoundsOn = 'snOn';
static const uint32 kMsgSoundsEvent = 'snEv';
static const uint32 kMsgSoundsFile = 'snFl';
static const uint32 kMsgSoundsChoose = 'snCh';
static const uint32 kMsgSoundsPlay = 'snPl';
static const uint32 kMsgSoftwareGuardOff = 'swGo';
static const uint32 kMsgSoftwareOpen = 'swOp';
static const uint32 kMsgSoftwareRefresh = 'swRf';
static const uint32 kMsgNetworkRefresh = 'nwRf';
static const uint32 kMsgTimeSyncAtBoot = 'tmSb';
static const uint32 kMsgTimeSyncNow = 'tmSn';
static const uint32 kMsgTimeSyncDone = 'tmSd';
static const uint32 kMsgTimeClock = 'tmCk';
static const uint32 kMsgTimeRefresh = 'tmRf';
// the Deskbar's clock (src/apps/deskbar/TimeView.h): each toggles
static const uint32 kDeskbarShowHideTime = 'ShTm';
static const uint32 kDeskbarShowSeconds = 'SwSc';
static const uint32 kDeskbarShowDayOfWeek = 'SwDw';
static const uint32 kDeskbarShowTimeZone = 'SwTz';
static const uint32 kDeskbarGetClockSettings = 'GCkS';
static const uint32 kMsgTrackerVolumes = 'trVo';
static const uint32 kMsgStartTracker = 'trSt';
static const uint32 kMsgXWaylandSwitch = 'xwsw';
static const uint32 kMsgBootDefault = 'bmdf';
static const uint32 kMsgBootSystems = 'bmsy';
static const uint32 kMsgRestartChoice = 'bmrc';
static const uint32 kMsgRestartNow = 'bmrs';
static const uint32 kMsgBootDefaults = 'bmrd';
// from other programs (tests)
static const uint32 kMsgSearch = 'cpSr';
static const uint32 kMsgShowPage = 'cpPg';
static const uint32 kMsgTestState = 'cpSt';
	// reply: "focus", "page", "sidebar", "sidebar_visible", "results",
	// "result_selected"
static const uint32 kMsgTestKey = 'cpKy';
static const uint32 kMsgTestColours = 'cpCl';
	// "byte": a key for the focused view, as typed
static const uint32 kMsgTestButton = 'cpBt';
	// "view": a button's name; reply: "found", "label", "enabled",
	// "target". With "invoke" true, the button is pressed as well.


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


/*!	An embedded preference view without the window insets of its own
	sides: the page around it has them already (batch 21, Control Panel
	audit: doubled insets made Displays wider than a 1024x600 screen
	allows at 24 pt).
*/
static BView*
without_side_insets(BView* view)
{
	if (BGroupLayout* layout = dynamic_cast<BGroupLayout*>(
			view->GetLayout())) {
		float left, top, right, bottom;
		layout->GetInsets(&left, &top, &right, &bottom);
		layout->SetInsets(0, top, 0, bottom);
	}
	return view;
}


//!	The heading every page starts with.
static BView*
page_heading(const PageInfo* page)
{
	BStringView* title = new BStringView("pageTitle", tr(page->title));
	BFont font(be_bold_font);
	font.SetSize(font.Size() * 1.4f);
	title->SetFont(&font);
	// batch 12: the description wraps (large-font audit)
	BView* description = new BPrivate::WrappingNote("pageDescription",
		tr(page->description));
	BGroupView* group = new BGroupView(B_VERTICAL, 2);
	BLayoutBuilder::Group<>(group)
		.Add(title)
		.Add(description);
	return group;
}


//!	A section's heading inside a page (relay A-25: Appearance's sections).
static BView*
section_heading(const char* name, const char* label)
{
	BStringView* heading = new BStringView(name, label);
	heading->SetFont(be_bold_font);
	return heading;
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
		fStreamer = new BPrivate::WrappingCheckBox("streamerMode", B_TRANSLATE(
			"Streamer mode"), new BMessage(kMsgStreamerOption));
		fContent = new BPrivate::WrappingCheckBox("streamerContent", B_TRANSLATE(
			"Notifications show only the application's name"),
			new BMessage(kMsgStreamerOption));
		fPause = new BPrivate::WrappingCheckBox("streamerPause", B_TRANSLATE(
			"Hold notifications until streamer mode ends"),
			new BMessage(kMsgStreamerOption));
		fWindows = new BPrivate::WrappingCheckBox("streamerWindows", B_TRANSLATE(
			"Keep windows hidden from captures while streaming"),
			new BMessage(kMsgStreamerOption));
		fPrivacy = new BPrivate::WrappingCheckBox("hideFromCapture", B_TRANSLATE(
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


/*!	Renga: sets one "key value" line of ~/config/settings/Renga/framebuffer
	(read by app_server at start, see <FrontCopyInfo.h>), keeping the
	others.
*/
static void
set_framebuffer_setting(const char* key, const char* value)
{
	char path[B_PATH_NAME_LENGTH];
	if (find_directory(B_USER_SETTINGS_DIRECTORY, -1, true, path,
			sizeof(path)) != B_OK) {
		return;
	}
	strlcat(path, "/Renga", sizeof(path));
	mkdir(path, 0755);
	strlcat(path, "/framebuffer", sizeof(path));

	std::string kept;
	size_t keyLength = strlen(key);
	FILE* in = fopen(path, "r");
	if (in != NULL) {
		char line[256];
		while (fgets(line, sizeof(line), in) != NULL) {
			if (strncmp(line, key, keyLength) == 0
				&& (line[keyLength] == ' ' || line[keyLength] == '\n'))
				continue;
			kept += line;
			if (kept[kept.size() - 1] != '\n')
				kept += '\n';
		}
		fclose(in);
	}

	FILE* out = fopen(path, "w");
	if (out != NULL) {
		fprintf(out, "%s%s %s\n", kept.c_str(), key, value);
		fclose(out);
	}
}


/*!	Renga (batch 7): "Write only changed pixels to the screen", how
	app_server copies its back buffer to the frame buffer
	(<FrontCopyInfo.h>): on is "changed" (the default), off is "stream".
	Saved in ~/config/settings/Renga/framebuffer and sent to app_server.
*/
class FrontCopySwitch : public BPrivate::WrappingCheckBox {
public:
	FrontCopySwitch()
		:
		BPrivate::WrappingCheckBox("frontCopy", B_TRANSLATE("Write only "
			"changed pixels to the "
			"screen (faster with the default display driver)"),
			new BMessage('fcSw'))
	{
	}

	virtual void AttachedToWindow()
	{
		BPrivate::WrappingCheckBox::AttachedToWindow();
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
			BPrivate::WrappingCheckBox::MessageReceived(message);
			return;
		}
		int32 mode = Value() != 0 ? B_FRONT_COPY_CHANGED : B_FRONT_COPY_STREAM;
		// the other lines (tear-free drawing) are kept
		set_framebuffer_setting("copy",
			mode == B_FRONT_COPY_CHANGED ? "changed" : "stream");
		BPrivate::AppServerLink link;
		link.StartMessage(AS_SET_FRONT_COPY_MODE);
		link.Attach<int32>(mode);
		int32 code;
		link.FlushWithReply(code);
	}
};


/*!	Renga (M-30, Kasen phase 1): "Tear-free drawing", app_server copies
	finished frames to the screen once per refresh (<FrontCopyInfo.h>). On
	by default; app_server keeps it off in safe mode and refuses to turn it
	on there, and then the switch goes back and says why.
*/
class TearFreeSwitch : public BPrivate::WrappingCheckBox {
public:
	TearFreeSwitch()
		:
		BPrivate::WrappingCheckBox("tearFree", B_TRANSLATE("Tear-free "
			"drawing (copy finished frames to the screen once per refresh)"),
			new BMessage('tfSw'))
	{
	}

	virtual void AttachedToWindow()
	{
		BPrivate::WrappingCheckBox::AttachedToWindow();
		SetTarget(this);
		BPrivate::AppServerLink link;
		link.StartMessage(AS_GET_FRONT_COPY_STATS);
		link.Attach<bool>(false);
		int32 code;
		front_copy_stats stats;
		if (link.FlushWithReply(code) == B_OK && code == B_OK
			&& link.Read(&stats, sizeof(stats)) == B_OK)
			SetValue(stats.pacing != B_TEAR_FREE_OFF);

		// Kasen phase 2: the compositor paces its own frames
		if (is_composited_desktop()) {
			SetValue(1);
			SetEnabled(false);
			SetToolTip(B_TRANSLATE("The composited desktop always draws "
				"tear-free."));
		}
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what != 'tfSw') {
			BPrivate::WrappingCheckBox::MessageReceived(message);
			return;
		}
		bool enabled = Value() != 0;
		BPrivate::AppServerLink link;
		link.StartMessage(AS_SET_TEAR_FREE);
		link.Attach<bool>(enabled);
		int32 code;
		if (link.FlushWithReply(code) != B_OK || code != B_OK) {
			SetValue(enabled ? 0 : 1);
			SetToolTip(B_TRANSLATE("Not available in safe mode or with this "
				"display driver."));
			return;
		}
		SetToolTip((const char*)NULL);
		set_framebuffer_setting("tearfree", enabled ? "on" : "off");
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

	/*!	Batch 21: the label in lines that fit the list: what the restore
		point was made for, then its date (a label is "<reason>, <date>"),
		each wrapped by words if still wider than the list (a restore
		point "Before replacing Renga packages" with its date and time was
		cut off at 24 pt).
	*/
	virtual void Update(BView* owner, const BFont* font)
	{
		BStringItem::Update(owner, font);
		fLines.MakeEmpty();
		BString text(Text());
		BString first = text;
		BString rest;
		int32 comma = text.FindFirst(", ");
		if (comma > 0) {
			text.CopyInto(first, 0, comma);
			text.CopyInto(rest, comma + 2, text.Length() - comma - 2);
		}
		float spacing = be_control_look->DefaultLabelSpacing();
		float available = owner->Bounds().Width() - 2 * spacing;
		if (available < 100)
			available = 1e6;
			// not laid out yet: the reason and the date only
		_Wrap(font, first, available);
		if (!rest.IsEmpty())
			_Wrap(font, rest, available);
		float width = 0;
		for (int32 i = 0; i < fLines.CountStrings(); i++)
			width = std::max(width, font->StringWidth(fLines.StringAt(i)));
		SetWidth(ceilf(width + 2 * spacing));
		font_height height;
		font->GetHeight(&height);
		fLineHeight = ceilf(height.ascent + height.descent + height.leading);
		fAscent = height.ascent;
		SetHeight(fLineHeight * fLines.CountStrings()
			+ be_control_look->DefaultItemSpacing() / 2);
	}

	virtual void DrawItem(BView* owner, BRect frame, bool complete)
	{
		rgb_color lowColor = owner->LowColor();
		if (IsSelected() || complete) {
			owner->SetLowColor(IsSelected()
				? ui_color(B_LIST_SELECTED_BACKGROUND_COLOR)
				: owner->ViewColor());
			owner->FillRect(frame, B_SOLID_LOW);
		}
		float spacing = be_control_look->DefaultLabelSpacing();
		float top = frame.top + be_control_look->DefaultItemSpacing() / 4;
		for (int32 i = 0; i < fLines.CountStrings(); i++) {
			owner->DrawString(fLines.StringAt(i).String(),
				BPoint(frame.left + spacing, top + i * fLineHeight + fAscent));
		}
		owner->SetLowColor(lowColor);
	}

private:
	void _Wrap(const BFont* font, const BString& text, float available)
	{
		BStringList words;
		text.Split(" ", true, words);
		BString line;
		for (int32 i = 0; i < words.CountStrings(); i++) {
			BString candidate = line;
			if (!candidate.IsEmpty())
				candidate << " ";
			candidate << words.StringAt(i);
			if (!line.IsEmpty() && font->StringWidth(candidate) > available) {
				fLines.Add(line);
				line = words.StringAt(i);
			} else
				line = candidate;
		}
		if (!line.IsEmpty())
			fLines.Add(line);
	}

	std::string	fName;
	bool		fHome;
	BStringList	fLines;
	float		fLineHeight = 0;
	float		fAscent = 0;
};


/*!	Boot and recovery: the restore points by date, the automatic recovery
	switch (through the Boot menu preferences' command line, which owns the
	kernel settings file), and the boot menu preferences for the rest.
	Renga (M-4 PR 5): also the old states of the user's own packages, a
	"Remove" button for the selected restore point (with a confirmation;
	"bootstate remove"), and how many restore points made before replacing
	Renga packages the automatic clean-up keeps.
*/
static BButton* legacy_button(const PageInfo* page, const char* label);


//! BootMenu's limits (src/preferences/bootmenu/BootMenu.cpp).
static const int32 kDefaultBootMenuTimeout = 5;
static const int32 kMaxBootMenuTimeout = 600;


class BootPage : public BGroupView {
public:
	BootPage()
		:
		BGroupView("boot", B_VERTICAL)
	{
		// batch 6: the switch for every boot loader write
		fBootState = new BPrivate::WrappingCheckBox("bootState", B_TRANSLATE(
			"Count starts and keep restore choices in the boot loader"),
			new BMessage(kMsgRecoveryOption));
		fRecovery = new BPrivate::WrappingCheckBox("autoRecovery", B_TRANSLATE(
			"After two failed starts, open the boot menu with the last "
			"working system selected"), new BMessage(kMsgRecoveryOption));
		fNativeMode = new BPrivate::WrappingCheckBox("nativeMode", B_TRANSLATE(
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
		// batch 21 (Control Panel audit): the spinner's long label as a
		// note that wraps above it (a BSpinner's label is one line, and
		// this one made the page scroll sideways from 15 pt)
		fKeepRenga = new BSpinner("keepRengaRestorePoints", NULL,
			new BMessage(kMsgKeepRengaRestorePoints));
		BPrivate::WrappingNote* keepLabel = new BPrivate::WrappingNote(
			"keepRengaRestorePointsLabel", B_TRANSLATE("Keep at most this "
				"many restore points made before replacing Renga packages:"));
		fKeepRenga->SetRange(0,
			BPackageKit::BPrivate::RengaBoundary::kMaxKeepRestorePoints);
		fKeepRenga->SetToolTip(B_TRANSLATE("The clean-up of old states "
			"keeps this many of the newest restore points made before Renga "
			"packages were replaced, and removes older ones. 0 removes them "
			"all at the next clean-up. The last working system is never "
			"removed."));
		fKeepRengaRunner = NULL;

		// piece 8: what the Boot menu app had alone
		fShowMenu = new BPrivate::WrappingCheckBox("showMenu", B_TRANSLATE(
			"Show the boot menu every time the computer starts"),
			new BMessage(kMsgBootMenuOption));
		fTimeoutLabel = new BPrivate::WrappingNote(
			"menuTimeoutLabel", B_TRANSLATE("Start the default entry after "
				"(seconds):"));
		fTimeout = new BSpinner("menuTimeout", NULL,
			new BMessage(kMsgBootMenuOption));
		fTimeout->SetRange(1, kMaxBootMenuTimeout);
		fDefaultMenu = new BPopUpMenu("defaultEntry");
		fDefaultField = new BMenuField("defaultEntry",
			B_TRANSLATE("Default entry:"), fDefaultMenu);
		fVolumeSystem = new BPrivate::WrappingCheckBox("volumeSystem",
			B_TRANSLATE("Show the system on each volume (\"Haiku - Renga\") "
				"in \"Select boot volume\""),
			new BMessage(kMsgBootMenuOption));
		fFound = new BPrivate::WrappingNote("systemsFound", B_TRANSLATE(
			"Looking for other operating systems" B_UTF8_ELLIPSIS));
		fRestartMenu = new BPopUpMenu("restartInto");
		fRestartField = new BMenuField("restartInto",
			B_TRANSLATE("Restart into:"), fRestartMenu);
		fRestart = new BButton("restartNow", B_TRANSLATE(
			"Restart" B_UTF8_ELLIPSIS), new BMessage(kMsgRestartNow));
		fDefaults = new BButton("bootDefaults", B_TRANSLATE(
			"Restore defaults"), new BMessage(kMsgBootDefaults));
		fSystemsThread = -1;

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("boot")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fShowMenu)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fTimeoutLabel)
				.AddGroup(B_HORIZONTAL)
					.Add(fTimeout)
					.AddGlue()
				.End()
				.AddGroup(B_HORIZONTAL)
					.Add(fDefaultField)
					.AddGlue()
				.End()
			.End()
			.Add(new BPrivate::WrappingNote("showMenuNote", B_TRANSLATE(
				"Without this, hold Shift or Space while the computer starts. "
				"The menu finds other systems and removable media by "
				"itself.")))
			.Add(fFound)
			.Add(fVolumeSystem)
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fBootState)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fRecovery)
			.End()
			// one control a row: side by side they made the page wider than
			// 1024x600 allows at 24 pt (fit_1024x600)
			.AddGroup(B_HORIZONTAL)
				.Add(fRestartField)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(fRestart)
				.AddGlue()
			.End()
			.Add(fNativeMode)
			.Add(new BPrivate::WrappingNote("pointsLabel", B_TRANSLATE(
				"Restore points (saved before every update; start one from "
				"the boot menu):")))
			.Add(scroll)
			.AddGroup(B_HORIZONTAL)
				.Add(fRemove)
				.AddGlue()
			.End()
			.Add(keepLabel)
			.AddGroup(B_HORIZONTAL)
				.Add(fKeepRenga)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(fDefaults)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("boot"), B_TRANSLATE(
					"Open the legacy Boot menu app" B_UTF8_ELLIPSIS)))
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
		fShowMenu->SetTarget(this);
		fTimeout->SetTarget(this);
		fVolumeSystem->SetTarget(this);
		fRestart->SetTarget(this);
		fDefaults->SetTarget(this);
		_FillMenus();
		// other systems: BootMenu --list reads every disk, so not at launch
		BMessenger* messenger = new BMessenger(this);
		fSystemsThread = spawn_thread(&_FindSystems, "find systems",
			B_LOW_PRIORITY, messenger);
		if (fSystemsThread < 0 || resume_thread(fSystemsThread) != B_OK)
			delete messenger;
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
			case kMsgBootMenuOption:
			{
				BControl* source = NULL;
				message->FindPointer("source", (void**)&source);
				if (source == fVolumeSystem) {
					_BootMenu("--set-volume-system",
						fVolumeSystem->Value() != 0 ? "on" : "off");
				} else {
					// the menu off is a timeout of 0 (BootMenu's own rule)
					BString seconds;
					seconds << (fShowMenu->Value() != 0
						? (fTimeout->Value() > 0 ? fTimeout->Value()
							: kDefaultBootMenuTimeout) : 0);
					_BootMenu("--set-timeout", seconds.String());
				}
				_Show();
				return;
			}
			case kMsgBootDefault:
				_BootMenu("--set-default", message->GetString("name", ""));
				_Show();
				return;
			case kMsgBootSystems:
				fSystemsThread = -1;
				fSystems.clear();
				for (int32 i = 0; message->HasString("name", i); i++) {
					fSystems.push_back(std::make_pair(
						std::string(message->GetString("name", i, "")),
						std::string(message->GetString("where", i, ""))));
				}
				fSystemsFound = true;
				_FillMenus();
				_Show();
				return;
			case kMsgRestartChoice:
				fRestartChoice = message->GetString("next", "menu");
				return;
			case kMsgRestartNow:
				_RestartInto();
				return;
			case kMsgBootDefaults:
				// as the Boot menu app's "Restore defaults"
				_BootMenu("--set-boot-state", "on");
				_BootMenu("--set-auto-recovery", "on");
				_BootMenu("--set-volume-system", "on");
				_BootMenu("--set-default", "renga");
				_BootMenu("--set-timeout", "0");
				_Show();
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
	//! BootMenu's command line, without a shell (names come from disks).
	static int _BootMenu(const char* option, const char* value)
	{
		const char* argv[] = { "/boot/system/preferences/BootMenu", option,
			value, NULL };
		return run_argv(argv);
	}

	static status_t _FindSystems(void* data)
	{
		BMessenger* messenger = (BMessenger*)data;
		std::string listed;
		run("/boot/system/preferences/BootMenu --list 2>/dev/null", &listed);
		BMessage found(kMsgBootSystems);
		size_t start = 0;
		while (start < listed.size()) {
			size_t end = listed.find('\n', start);
			if (end == std::string::npos)
				end = listed.size();
			std::string line = listed.substr(start, end - start);
			size_t tab = line.find('\t');
			if (tab != std::string::npos && tab > 0) {
				found.AddString("name", line.substr(0, tab).c_str());
				found.AddString("where", line.substr(tab + 1).c_str());
			}
			start = end + 1;
		}
		messenger->SendMessage(&found);
		delete messenger;
		return B_OK;
	}

	/*!	The default entry and "Restart into" menus, as the Boot menu app
		fills them; other systems once _FindSystems() reported them.
	*/
	void _FillMenus()
	{
		while (BMenuItem* item = fDefaultMenu->RemoveItem((int32)0))
			delete item;
		BMessage* message = new BMessage(kMsgBootDefault);
		message->AddString("name", "renga");
		fDefaultMenu->AddItem(new BMenuItem(B_TRANSLATE(
			"Renga (this system)"), message));
		for (size_t i = 0; i < fSystems.size(); i++) {
			message = new BMessage(kMsgBootDefault);
			message->AddString("name", fSystems[i].first.c_str());
			BString label;
			label.SetToFormat("%s (%s)", fSystems[i].first.c_str(),
				fSystems[i].second.c_str());
			fDefaultMenu->AddItem(new BMenuItem(label, message));
		}
		fDefaultMenu->SetTargetForItems(this);

		while (BMenuItem* item = fRestartMenu->RemoveItem((int32)0))
			delete item;
		message = new BMessage(kMsgRestartChoice);
		message->AddString("next", "menu");
		BMenuItem* item = new BMenuItem(B_TRANSLATE("Show the boot menu"),
			message);
		item->SetMarked(true);
		fRestartMenu->AddItem(item);
		fRestartChoice = "menu";
		for (size_t i = 0; i < fSystems.size(); i++) {
			message = new BMessage(kMsgRestartChoice);
			BString next("system:");
			next << fSystems[i].first.c_str();
			message->AddString("next", next);
			fRestartMenu->AddItem(new BMenuItem(fSystems[i].first.c_str(),
				message));
		}
		static char names[64][BootState::kNameLength];
		int count = BootState::list_restore_points(names, 64);
		if (count > 0)
			fRestartMenu->AddSeparatorItem();
		for (int i = 0; i < count; i++) {
			char label[160];
			BootState::restore_point_label(names[i], label, sizeof(label));
			message = new BMessage(kMsgRestartChoice);
			BString next("state:");
			next << names[i];
			message->AddString("next", next);
			fRestartMenu->AddItem(new BMenuItem(label, message));
		}
		fRestartMenu->SetTargetForItems(this);

		if (!fSystemsFound)
			return;
		BString found;
		if (fSystems.empty())
			found = B_TRANSLATE("No other operating systems found.");
		else {
			found.SetToFormat(B_TRANSLATE("Other operating systems found: "
				"%d"), (int)fSystems.size());
		}
		fFound->SetText(found);
	}

	void _RestartInto()
	{
		BMenuItem* marked = fRestartMenu->FindMarked();
		BString text;
		text.SetToFormat(B_TRANSLATE("Restart now into \"%s\"? This "
			"applies to the next start only."),
			marked != NULL ? marked->Label() : "");
		BAlert* alert = new BAlert(B_TRANSLATE("Restart into"), text,
			B_TRANSLATE("Cancel"), B_TRANSLATE("Restart"), NULL,
			B_WIDTH_AS_USUAL, B_WARNING_ALERT);
		alert->SetShortcut(0, B_ESCAPE);
		if (alert->Go() != 1)
			return;

		// "system:<name>" and "state:<directory>" as BootMenu takes them
		std::string choice(fRestartChoice.String());
		size_t colon = choice.find(':');
		std::string kind = choice.substr(0, colon);
		std::string name = colon != std::string::npos
			? choice.substr(colon + 1) : "";
		const char* argv[] = { "/boot/system/preferences/BootMenu",
			"--restart-into", kind.c_str(),
			colon != std::string::npos ? name.c_str() : NULL, NULL };
		std::string output;
		if (run_argv(argv, &output) != 0) {
			BString error;
			error.SetToFormat(B_TRANSLATE("The choice could not be saved: "
				"%s"), output.c_str());
			(new BAlert(B_TRANSLATE("Restart into"), error, B_TRANSLATE("OK"),
				NULL, NULL, B_WIDTH_AS_USUAL, B_STOP_ALERT))->Go(NULL);
			return;
		}
		printf("ControlPanel: next start \"%s\", restarting\n",
			fRestartChoice.String());
		BRoster roster;
		BRoster::Private(roster).ShutDown(true, true, false);
	}

	//! A line "<key> <value>" of BootMenu --show.
	static std::string _Value(const std::string& shown, const char* key)
	{
		std::string prefix = std::string(key) + " ";
		size_t start = shown.find(prefix);
		if (start == std::string::npos)
			return "";
		start += prefix.size();
		size_t end = shown.find('\n', start);
		return shown.substr(start, end == std::string::npos ? end
			: end - start);
	}

	void _Show()
	{
		std::string shown;
		run("/boot/system/preferences/BootMenu --show 2>/dev/null", &shown);
		fRecovery->SetValue(shown.find("auto_recovery off")
			== std::string::npos);
		bool bootState = shown.find("boot_state off") == std::string::npos;
		fBootState->SetValue(bootState);
		fRecovery->SetEnabled(bootState);
		fRestartField->SetEnabled(bootState);
		fRestart->SetEnabled(bootState);

		int32 timeout = atoi(_Value(shown, "timeout").c_str());
		bool show = timeout > 0;
		fShowMenu->SetValue(show);
		fTimeout->SetValue(show ? timeout : kDefaultBootMenuTimeout);
		fTimeout->SetEnabled(show);
		fTimeoutLabel->SetEnabled(show);
			// piece 12: the label greys with its spinner (piece 8's item)
		fDefaultField->SetEnabled(show);
		bool volumeSystem = _Value(shown, "volume_system") != "off";
		fVolumeSystem->SetValue(volumeSystem);
		std::string name = _Value(shown, "default");
		if (name.empty())
			name = "renga";
		bool marked = false;
		for (int32 i = 0; i < fDefaultMenu->CountItems(); i++) {
			BMenuItem* item = fDefaultMenu->ItemAt(i);
			if (strcasecmp(item->Message()->GetString("name", ""),
					name.c_str()) == 0) {
				item->SetMarked(true);
				marked = true;
				break;
			}
		}
		if (!marked) {
			// a default not found now (or before the search is done) is
			// kept and shown, as the Boot menu app does
			BMessage* message = new BMessage(kMsgBootDefault);
			message->AddString("name", name.c_str());
			BString label(name.c_str());
			if (fSystemsFound) {
				label.SetToFormat(B_TRANSLATE("%s (not found now)"),
					name.c_str());
			}
			BMenuItem* item = new BMenuItem(label, message);
			item->SetTarget(this);
			fDefaultMenu->AddItem(item);
			item->SetMarked(true);
		}
		fDefaults->SetEnabled(show || name != "renga" || !volumeSystem
			|| shown.find("auto_recovery off") != std::string::npos
			|| !bootState);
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
	BCheckBox*	fShowMenu;
	BSpinner*	fTimeout;
	BPrivate::WrappingNote*	fTimeoutLabel;
	BPopUpMenu*	fDefaultMenu;
	BMenuField*	fDefaultField;
	BCheckBox*	fVolumeSystem;
	BPrivate::WrappingNote* fFound;
	BPopUpMenu*	fRestartMenu;
	BMenuField*	fRestartField;
	BButton*	fRestart;
	BButton*	fDefaults;
	BString		fRestartChoice;
	thread_id	fSystemsThread;
	bool		fSystemsFound = false;
	std::vector<std::pair<std::string, std::string> > fSystems;
	BListView*	fPoints;
	BButton*	fRemove;
	BSpinner*	fKeepRenga;
	BMessageRunner* fKeepRengaRunner;
};


/*!	Audit piece 9: the Wayland and X11 switches, moved here from Displays
	(they are about Linux programs, not displays); WaylandSwitch.cpp keeps
	them as Screen has them.
*/
class WaylandSwitches : public BGroupView {
public:
	WaylandSwitches()
		:
		BGroupView("waylandSwitches", B_VERTICAL, B_USE_SMALL_SPACING)
	{
		fWayland = new BPrivate::WrappingCheckBox("wayland", B_TRANSLATE(
			"Show Wayland programs"), new BMessage(kMsgWaylandSwitch));
		fXWayland = new BPrivate::WrappingCheckBox("xwayland", B_TRANSLATE(
			"Run X11 programs (from the next login)"),
			new BMessage(kMsgXWaylandSwitch));
		BLayoutBuilder::Group<>(this)
			.Add(fWayland)
			.Add(fXWayland);
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fWayland->SetTarget(this);
		fXWayland->SetTarget(this);
		fWayland->SetValue(wayland_compositor_enabled());
		fXWayland->SetValue(xwayland_enabled());
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgWaylandSwitch:
				set_wayland_compositor_enabled(fWayland->Value() != 0);
				break;
			case kMsgXWaylandSwitch:
				xwayland_check_box_changed(fXWayland);
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	BCheckBox*	fWayland;
	BCheckBox*	fXWayland;
};


// ScreenSaver_settings (src/kits/screensaver/ScreenSaverSettings.cpp),
// shared by the Power and screen off and Screen saver pages: read and
// written as a whole and in place (the input_server filter watches its
// node; it also holds the lock password and the modules' states).
// ScreenSaverSettings.h: ENABLE_SAVER 0x01, the DPMS flags 0x02-0x08;
// the defaults of ScreenSaverSettings::Defaults().
static const int32 kSaverEnableFlag = 0x01;
static const int32 kSaverDpmsMask = 0x02 | 0x04 | 0x08;
static const int32 kSaverDefaultFlags = 0x01 | 0x02 | 0x04 | 0x08;
static const int32 kSaverDefaultFade = 900;
static const int32 kSaverDefaultOff = 300;


static BPath
saver_settings_path()
{
	BPath path;
	find_directory(B_USER_SETTINGS_DIRECTORY, &path);
	path.Append("ScreenSaver_settings");
	return path;
}


static void
saver_settings_load(BMessage& settings)
{
	BFile file(saver_settings_path().Path(), B_READ_ONLY);
	if (file.InitCheck() != B_OK || settings.Unflatten(&file) != B_OK)
		settings.MakeEmpty();
}


static void
saver_settings_save(const BMessage& settings)
{
	BFile file(saver_settings_path().Path(), B_READ_WRITE | B_CREATE_FILE
		| B_ERASE_FILE);
	if (file.InitCheck() != B_OK || settings.Flatten(&file) != B_OK)
		fprintf(stderr, "ControlPanel: the screen saver settings could "
			"not be saved\n");
}


static void
saver_settings_set(BMessage& settings, const char* name, int32 value)
{
	if (settings.ReplaceInt32(name, value) != B_OK)
		settings.AddInt32(name, value);
}


/*!	Audit piece 10: Power and screen off. The screen-off time is kept
	where ScreenSaver and screen_blanker read it (ScreenSaver_settings,
	src/kits/screensaver/ScreenSaverSettings.cpp): the DPMS flags and
	"timeoff"/"timesuspend"/"timestandby", in seconds after the screen
	saver starts ("timefade"). The file is read and written as a whole and
	in place (the input_server filter watches its node; it also holds the
	lock password and the modules' states), as ScreenSaver does.
	screen_blanker turns the screen off, so this needs the screen saver on.
*/
class PowerPage : public BGroupView {
public:
	PowerPage()
		:
		BGroupView("power", B_VERTICAL)
	{
		fMenu = new BPopUpMenu("screenOff");
		static const int32 kMinutes[] = { 0, 1, 2, 5, 10, 15, 20, 30, 60,
			120 };
		for (size_t i = 0; i < B_COUNT_OF(kMinutes); i++) {
			BMessage* message = new BMessage(kMsgScreenOff);
			message->AddInt32("minutes", kMinutes[i]);
			BString label;
			if (kMinutes[i] == 0)
				label = B_TRANSLATE("Never");
			else if (kMinutes[i] == 1)
				label = B_TRANSLATE("After 1 minute");
			else {
				label.SetToFormat(B_TRANSLATE("After %d minutes"),
					(int)kMinutes[i]);
			}
			fMenu->AddItem(new BMenuItem(label, message));
		}
		fField = new BMenuField("screenOff", NULL, fMenu);
		fNote = new BPrivate::WrappingNote("screenOffNote", "");
		BMessage* saver = new BMessage(kMsgShowPage);
		saver->AddString("id", "screensaver");
		fSaverButton = new BButton("goToScreenSaver", B_TRANSLATE(
			"Screen saver"), saver);
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("power")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("screenOffRow", B_TRANSLATE(
				"Turn the screen off:"), fField))
			.Add(fNote)
			.AddGroup(B_HORIZONTAL)
				.Add(fSaverButton)
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fMenu->SetTargetForItems(this);
		_Watch();
		_Show();
	}

	virtual void DetachedFromWindow()
	{
		stop_watching(this);
		BGroupView::DetachedFromWindow();
	}

	virtual void MessageReceived(BMessage* message)
	{
		if (message->what == B_NODE_MONITOR) {
			// ScreenSaver (or anyone) changed the file, or created it
			_Watch();
			_Show();
			return;
		}
		if (message->what != kMsgScreenOff) {
			BGroupView::MessageReceived(message);
			return;
		}
		int32 minutes = message->GetInt32("minutes", 0);
		BMessage settings;
		_Load(settings);
		int32 flags = settings.GetInt32("timeflags", kDefaultFlags);
		int32 fade = settings.GetInt32("timefade", kDefaultFade);
		if (minutes == 0)
			flags &= ~kDpmsMask;
		else {
			flags |= _Capabilities();
			// as ScreenSaver's sliders: the saver starts no later than
			// the screen turns off
			int32 off = minutes * 60;
			if (fade > off)
				fade = off;
			_Set(settings, "timefade", fade);
			_Set(settings, "timeoff", off - fade);
			_Set(settings, "timesuspend", off - fade);
			_Set(settings, "timestandby", off - fade);
		}
		_Set(settings, "timeflags", flags);
		_Save(settings);
		printf("ControlPanel: screen off %s\n", minutes == 0 ? "never"
			: BString().SetToFormat("after %d min", (int)minutes).String());
		_Show();
	}

private:
	static const int32 kSaverFlag = kSaverEnableFlag;
	static const int32 kDpmsMask = kSaverDpmsMask;
	static const int32 kDefaultFlags = kSaverDefaultFlags;
	static const int32 kDefaultFade = kSaverDefaultFade;
	static const int32 kDefaultOff = kSaverDefaultOff;

	static int32 _Capabilities()
	{
		uint32 capabilities = BScreen().DPMSCapabilites();
		int32 flags = 0;
		if ((capabilities & B_DPMS_STAND_BY) != 0)
			flags |= 0x02;
		if ((capabilities & B_DPMS_SUSPEND) != 0)
			flags |= 0x04;
		if ((capabilities & B_DPMS_OFF) != 0)
			flags |= 0x08;
		return flags;
	}

	static BPath _Path() { return saver_settings_path(); }
	static void _Load(BMessage& settings) { saver_settings_load(settings); }
	static void _Save(const BMessage& settings)
		{ saver_settings_save(settings); }

	//! The settings directory (the file appearing) and the file itself.
	void _Watch()
	{
		stop_watching(this);
		BPath directory;
		find_directory(B_USER_SETTINGS_DIRECTORY, &directory);
		node_ref ref;
		BNode node(directory.Path());
		if (node.GetNodeRef(&ref) == B_OK)
			watch_node(&ref, B_WATCH_DIRECTORY, this);
		BNode file(_Path().Path());
		if (file.GetNodeRef(&ref) == B_OK)
			watch_node(&ref, B_WATCH_STAT, this);
	}

	static void _Set(BMessage& settings, const char* name, int32 value)
		{ saver_settings_set(settings, name, value); }

	void _Show()
	{
		BMessage settings;
		_Load(settings);
		int32 flags = settings.GetInt32("timeflags", kDefaultFlags);
		int32 minutes = 0;
		if ((flags & kDpmsMask) != 0) {
			minutes = (settings.GetInt32("timefade", kDefaultFade)
				+ settings.GetInt32("timeoff", kDefaultOff) + 59) / 60;
		}
		// the matching choice; a time set elsewhere (ScreenSaver's slider)
		// is added to the menu as it is
		BMenuItem* best = NULL;
		for (int32 i = 0; i < fMenu->CountItems(); i++) {
			BMenuItem* item = fMenu->ItemAt(i);
			if (item->Message()->GetInt32("minutes", -1) == minutes)
				best = item;
		}
		if (best == NULL) {
			BMessage* message = new BMessage(kMsgScreenOff);
			message->AddInt32("minutes", minutes);
			BString label;
			label.SetToFormat(B_TRANSLATE("After %d minutes"), (int)minutes);
			best = new BMenuItem(label, message);
			best->SetTarget(this);
			fMenu->AddItem(best);
		}
		best->SetMarked(true);

		bool saver = (flags & kSaverFlag) != 0;
		bool capable = _Capabilities() != 0;
		fField->SetEnabled(saver && capable);
		BString note;
		if (!capable) {
			note = B_TRANSLATE("This display cannot be turned off by Renga "
				"(its driver has no power saving modes).");
		} else if (!saver) {
			note = B_TRANSLATE("The screen is turned off by the screen "
				"saver, which is off. Turn it on to choose a time.");
		} else {
			note = B_TRANSLATE("The screen saver starts first, at the time "
				"set on its page, or at this time if that is later.");
		}
		fNote->SetText(note);
	}

	BPopUpMenu*		fMenu;
	BMenuField*		fField;
	BPrivate::WrappingNote* fNote;
	BButton*		fSaverButton;
};


/*!	Audit piece 10b: Storage and memory, the settings of VirtualMemory and
	of the mount_server (also in Tracker's "Mount settings" window).
	- The swap file: the driver settings file "virtual_memory" that
	  VirtualMemory writes and the kernel reads at start (Settings.cpp,
	  same keys and format); the size limits are VirtualMemory's (85 % of
	  the volume's free space and the current swap file).
	- Mounting: mount_server's kGetAutomounterParams/kSetAutomounterParams
	  (MountServer.h); the server writes its own settings file.
*/
class StoragePage : public BGroupView {
public:
	StoragePage()
		:
		BGroupView("storage", B_VERTICAL)
	{
		fUsage = new BPrivate::WrappingNote("swapUsage", "");
		fEnabled = new BPrivate::WrappingCheckBox("swapEnabled",
			B_TRANSLATE("Use part of the disk as extra memory (a swap file)"),
			new BMessage(kMsgSwap));
		fAutomatic = new BPrivate::WrappingCheckBox("swapAutomatic",
			B_TRANSLATE("Choose its size automatically"),
			new BMessage(kMsgSwap));
		fSize = new BSpinner("swapSize", NULL, new BMessage(kMsgSwap));
		// room for six digits beside the arrows at every font size (at
		// 24 pt the spinner's own minimum clipped its text)
		fSize->SetExplicitMinSize(BSize(be_plain_font->StringWidth(
			"888888888888888888"), B_SIZE_UNSET));
		fVolumeMenu = new BPopUpMenu("swapVolume");
		fVolumeField = new BMenuField("swapVolume", NULL, fVolumeMenu);
		fSwapNote = new BPrivate::WrappingNote("swapNote", B_TRANSLATE(
			"Changes to the swap file take effect when Renga restarts."));

		fInsertedMenu = new BPopUpMenu("mountInserted");
		_AddMount(fInsertedMenu, B_TRANSLATE("All disks"), "autoMountAll");
		_AddMount(fInsertedMenu, B_TRANSLATE("Only Renga (BFS) disks"),
			"autoMountAllBFS");
		_AddMount(fInsertedMenu, B_TRANSLATE("Don't mount"), NULL);
		fInsertedField = new BMenuField("mountInserted", NULL, fInsertedMenu);
		fStartMenu = new BPopUpMenu("mountAtStart");
		_AddMount(fStartMenu, B_TRANSLATE("All disks"), "initialMountAll");
		_AddMount(fStartMenu, B_TRANSLATE("Only Renga (BFS) disks"),
			"initialMountAllBFS");
		_AddMount(fStartMenu, B_TRANSLATE("The disks mounted last time"),
			"initialMountRestore");
		_AddMount(fStartMenu, B_TRANSLATE("Only the system disk"), NULL);
		fStartField = new BMenuField("mountAtStart", NULL, fStartMenu);
		fEject = new BPrivate::WrappingCheckBox("ejectWhenUnmounting",
			B_TRANSLATE("Eject a disk's medium when it is unmounted"),
			new BMessage(kMsgMount));
		fMountNote = new BPrivate::WrappingNote("mountNote", "");

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("storage")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fEnabled)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fAutomatic)
				.Add(BPrivate::labeled_flow("swapSizeRow", B_TRANSLATE(
					"Size (MiB):"), fSize))
				.Add(BPrivate::labeled_flow("swapVolumeRow", B_TRANSLATE(
					"On the disk:"), fVolumeField))
			.End()
			.Add(fUsage)
			.Add(fSwapNote)
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("mountInsertedRow", B_TRANSLATE(
				"When a disk is connected, mount:"), fInsertedField))
			.Add(BPrivate::labeled_flow("mountAtStartRow", B_TRANSLATE(
				"When Renga starts, mount:"), fStartField))
			.Add(fEject)
			.Add(fMountNote)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("storage"), B_TRANSLATE(
					"Open the legacy Virtual memory app" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fEnabled->SetTarget(this);
		fAutomatic->SetTarget(this);
		fSize->SetTarget(this);
		fEject->SetTarget(this);
		fInsertedMenu->SetTargetForItems(this);
		fStartMenu->SetTargetForItems(this);
		_ReadSwap();
		_ShowSwap();
		_ReadMount();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSwap:
			{
				fSwapEnabled = fEnabled->Value() == B_CONTROL_ON;
				fSwapAutomatic = fAutomatic->Value() == B_CONTROL_ON;
				fSwapSize = (off_t)fSize->Value() * kMiB;
				BMenuItem* item = fVolumeMenu->FindMarked();
				if (item != NULL)
					fSwapVolume = item->Message()->GetInt32("device", -1);
				_ShowSwap();
				_WriteSwap();
				break;
			}
			case kMsgMount:
				_WriteMount();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	static const off_t kMiB = 1024 * 1024;

	static void _AddMount(BPopUpMenu* menu, const char* label,
		const char* key)
	{
		BMessage* message = new BMessage(kMsgMount);
		if (key != NULL)
			message->AddString("key", key);
		menu->AddItem(new BMenuItem(label, message));
	}

	static BString _Path()
	{
		BPath path;
		find_directory(B_USER_SETTINGS_DIRECTORY, &path);
		path.Append("kernel/drivers/virtual_memory");
		return path.Path();
	}

	//! VirtualMemory's Settings::ReadSwapSettings() and its defaults
	void _ReadSwap()
	{
		system_info info;
		get_system_info(&info);
		fSwapEnabled = true;
		fSwapAutomatic = true;
		fSwapSize = (off_t)info.max_pages * B_PAGE_SIZE;
		if (fSwapSize <= 1024 * kMiB)
			fSwapSize *= 2;
		fSwapVolume = dev_for_path("/boot");

		void* handle = load_driver_settings("virtual_memory");
		if (handle == NULL)
			return;
		const driver_settings* settings = get_driver_settings(handle);
		if (settings != NULL) {
			fSwapEnabled = get_driver_boolean_parameter(handle, "vm", true,
				false);
			fSwapAutomatic = get_driver_boolean_parameter(handle,
				"swap_auto", true, false);
			const char* size = get_driver_parameter(handle, "swap_size",
				NULL, NULL);
			if (size != NULL && atoll(size) > 0)
				fSwapSize = atoll(size);
			const char* name = get_driver_parameter(handle,
				"swap_volume_name", "", "");
			const char* device = get_driver_parameter(handle,
				"swap_volume_device", "", "");
			// the volume with the name, or else the device (score >= 4 in
			// VirtualMemory)
			BVolumeRoster roster;
			BVolume volume;
			while (roster.GetNextVolume(&volume) == B_OK) {
				fs_info fsInfo;
				if (!_Eligible(volume)
					|| fs_stat_dev(volume.Device(), &fsInfo) != 0)
					continue;
				if (strcmp(name, fsInfo.volume_name) == 0
					|| strcmp(device, fsInfo.device_name) == 0) {
					fSwapVolume = volume.Device();
					break;
				}
			}
		}
		unload_driver_settings(handle);
	}

	static bool _Eligible(BVolume& volume)
	{
		return volume.IsPersistent() && !volume.IsReadOnly()
			&& !volume.IsRemovable() && !volume.IsShared();
	}

	void _ShowSwap()
	{
		// the disks a swap file can go on
		while (BMenuItem* item = fVolumeMenu->RemoveItem((int32)0))
			delete item;
		BVolumeRoster roster;
		BVolume volume;
		while (roster.GetNextVolume(&volume) == B_OK) {
			if (!_Eligible(volume))
				continue;
			char name[B_FILE_NAME_LENGTH];
			if (volume.GetName(name) != B_OK || name[0] == '\0')
				strlcpy(name, B_TRANSLATE("Unnamed disk"), sizeof(name));
			BMessage* message = new BMessage(kMsgSwap);
			message->AddInt32("device", volume.Device());
			BMenuItem* item = new BMenuItem(name, message);
			item->SetTarget(this);
			item->SetMarked(volume.Device() == fSwapVolume);
			fVolumeMenu->AddItem(item);
		}

		// VirtualMemory's limits: up to 85 % of the free space, counting
		// the swap file there now
		BVolume swapVolume(fSwapVolume);
		BEntry swapFile;
		if (fSwapVolume == dev_for_path("/boot"))
			swapFile.SetTo("/var/swap");
		else {
			BDirectory root;
			swapVolume.GetRootDirectory(&root);
			swapFile.SetTo(&root, "swap");
		}
		off_t swapFileSize = 0;
		swapFile.GetSize(&swapFileSize);
		off_t freeSpace = swapVolume.FreeBytes() + swapFileSize;
		off_t safeSpace = freeSpace - (off_t)(0.15 * freeSpace);
		int32 maximum = (int32)std::max((off_t)2, safeSpace / kMiB);
		fSize->SetRange(1, maximum);
		fSize->SetValue((int32)std::min((off_t)maximum,
			std::max((off_t)1, fSwapSize / kMiB)));

		fEnabled->SetValue(fSwapEnabled ? B_CONTROL_ON : B_CONTROL_OFF);
		fAutomatic->SetValue(fSwapAutomatic ? B_CONTROL_ON : B_CONTROL_OFF);
		fAutomatic->SetEnabled(fSwapEnabled);
		fSize->SetEnabled(fSwapEnabled && !fSwapAutomatic);
		fVolumeField->SetEnabled(fSwapEnabled && !fSwapAutomatic);

		system_info info;
		get_system_info(&info);
		char used[64], size[64];
		string_for_size((info.max_swap_pages - info.free_swap_pages)
			* B_PAGE_SIZE, used, sizeof(used));
		string_for_size(info.max_swap_pages * B_PAGE_SIZE, size,
			sizeof(size));
		BString text;
		if (info.max_swap_pages == 0)
			text = B_TRANSLATE("No swap file is in use now.");
		else {
			text.SetToFormat(B_TRANSLATE("In use now: %s of %s."), used,
				size);
		}
		fUsage->SetText(text);
	}

	void _WriteSwap()
	{
		fs_info info;
		if (fs_stat_dev(fSwapVolume, &info) != 0) {
			fprintf(stderr, "ControlPanel: no volume for the swap file\n");
			return;
		}
		BPath directory;
		find_directory(B_USER_SETTINGS_DIRECTORY, &directory);
		directory.Append("kernel/drivers");
		create_directory(directory.Path(), 0755);
		BString text;
		text.SetToFormat("vm %s\nswap_auto %s\nswap_size %" B_PRIdOFF
			"\nswap_volume_name %s\nswap_volume_device %s\n"
			"swap_volume_filesystem %s\nswap_volume_capacity %" B_PRIdOFF
			"\n", fSwapEnabled ? "on" : "off", fSwapAutomatic ? "yes" : "no",
			fSwapSize, info.volume_name, info.device_name, info.fsh_name,
			info.total_blocks * info.block_size);
		BFile file(_Path().String(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		if (file.InitCheck() != B_OK
			|| file.Write(text.String(), text.Length()) != text.Length()) {
			fprintf(stderr, "ControlPanel: the swap settings could not be "
				"saved\n");
			return;
		}
		printf("ControlPanel: swap %s, %s, %" B_PRIdOFF " MiB on %s\n",
			fSwapEnabled ? "on" : "off", fSwapAutomatic ? "automatic"
				: "manual", fSwapSize / kMiB, info.volume_name);
	}

	static void _Mark(BPopUpMenu* menu, const BMessage& settings)
	{
		BMenuItem* marked = menu->ItemAt(menu->CountItems() - 1);
		for (int32 i = 0; i < menu->CountItems(); i++) {
			const char* key = menu->ItemAt(i)->Message()->GetString("key",
				NULL);
			if (key != NULL && settings.GetBool(key, false)) {
				marked = menu->ItemAt(i);
				break;
			}
		}
		marked->SetMarked(true);
	}

	void _ReadMount()
	{
		BMessenger server(kMountServerSignature);
		BMessage request(kGetAutomounterParams);
		BMessage reply;
		bool read = server.IsValid()
			&& server.SendMessage(&request, &reply, 2000000, 2000000) == B_OK;
		fInsertedField->SetEnabled(read);
		fStartField->SetEnabled(read);
		fEject->SetEnabled(read);
		if (!read) {
			fMountNote->SetText(B_TRANSLATE("The mount server is not "
				"running, so these settings cannot be read now."));
			return;
		}
		fMountNote->SetText(B_TRANSLATE("The system disk is always "
			"mounted. Tracker's \"Mount settings\" window has the same "
			"settings."));
		_Mark(fInsertedMenu, reply);
		_Mark(fStartMenu, reply);
		fEject->SetValue(reply.GetBool("ejectWhenUnmounting", false)
			? B_CONTROL_ON : B_CONTROL_OFF);
	}

	void _WriteMount()
	{
		BMessage message(kSetAutomounterParams);
		const char* kKeys[] = { "autoMountAll", "autoMountAllBFS",
			"initialMountAll", "initialMountAllBFS", "initialMountRestore" };
		for (size_t i = 0; i < B_COUNT_OF(kKeys); i++)
			message.AddBool(kKeys[i], false);
		BPopUpMenu* menus[] = { fInsertedMenu, fStartMenu };
		for (size_t i = 0; i < B_COUNT_OF(menus); i++) {
			BMenuItem* item = menus[i]->FindMarked();
			const char* key = item != NULL
				? item->Message()->GetString("key", NULL) : NULL;
			if (key != NULL)
				message.ReplaceBool(key, true);
		}
		message.AddBool("ejectWhenUnmounting",
			fEject->Value() == B_CONTROL_ON);
		status_t status = BMessenger(kMountServerSignature).SendMessage(
			&message);
		printf("ControlPanel: mount settings sent: %s\n", strerror(status));
	}

	BPrivate::WrappingNote*		fUsage;
	BPrivate::WrappingCheckBox*	fEnabled;
	BPrivate::WrappingCheckBox*	fAutomatic;
	BSpinner*					fSize;
	BPopUpMenu*					fVolumeMenu;
	BMenuField*					fVolumeField;
	BPrivate::WrappingNote*		fSwapNote;
	BPopUpMenu*					fInsertedMenu;
	BMenuField*					fInsertedField;
	BPopUpMenu*					fStartMenu;
	BMenuField*					fStartField;
	BPrivate::WrappingCheckBox*	fEject;
	BPrivate::WrappingNote*		fMountNote;

	bool						fSwapEnabled;
	bool						fSwapAutomatic;
	off_t						fSwapSize;
	dev_t						fSwapVolume;
};


/*!	A keymap that can be changed and saved as Keymap's "Key_map" file
	(src/preferences/keymap/Keymap.cpp, Save(): the key_map big-endian,
	the characters' size and the characters, and the "keymap:name"
	attribute), then used with _restore_key_map_() as Keymap::Use() does.
*/
class KeymapFile : public BKeymap {
public:
	key_map& EditableMap() { return fKeys; }

	static BPath CurrentPath()
	{
		BPath path;
		find_directory(B_USER_SETTINGS_DIRECTORY, &path);
		path.Append("Key_map");
		return path;
	}

	//! The keymap in use: "Key_map", or the built-in default.
	status_t SetToInUse()
	{
		if (SetTo(CurrentPath().Path()) == B_OK)
			return B_OK;
		return SetToCurrent();
	}

	status_t SaveAndUse(const char* name)
	{
		BFile file(CurrentPath().Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		status_t status = file.InitCheck();
		if (status != B_OK)
			return status;
		key_map keys = fKeys;
		for (uint32 i = 0; i < sizeof(keys) / 4; i++)
			((uint32*)&keys)[i] = B_HOST_TO_BENDIAN_INT32(((uint32*)&keys)[i]);
		uint32 size = B_HOST_TO_BENDIAN_INT32(fCharsSize);
		if (file.Write(&keys, sizeof(keys)) != (ssize_t)sizeof(keys)
			|| file.Write(&size, sizeof(size)) != (ssize_t)sizeof(size)
			|| file.Write(fChars, fCharsSize) != (ssize_t)fCharsSize)
			return B_IO_ERROR;
		const BString attribute(name);
		file.WriteAttrString("keymap:name", &attribute);
		file.Unset();
		status = _restore_key_map_();
		if (status == B_OK)
			set_keyboard_locks(modifiers());
		return status;
	}

	static BString InUseName()
	{
		BString name;
		BNode node(CurrentPath().Path());
		if (node.InitCheck() != B_OK
			|| node.ReadAttrString("keymap:name", &name) != B_OK)
			name = "US-International";
				// Keymap's kDefaultKeymapName
		return name;
	}
};


/*!	Control Panel audit piece 11 (decision 13: Keyboard first): the
	keyboard layout and the shortcut key (Keymap), and key repeat
	(Input's keyboard part). Editing single keys, the modifier keys and
	dead keys stay in the Keymap app (its button).
*/
class KeyboardPage : public BGroupView {
public:
	KeyboardPage()
		:
		BGroupView("keyboard", B_VERTICAL)
	{
		fLayoutMenu = new BPopUpMenu("keyboardLayout");
		fLayoutField = new BMenuField("keyboardLayout", NULL, fLayoutMenu);
		BPath path;
		find_directory(B_SYSTEM_DATA_DIRECTORY, &path);
		path.Append("Keymaps");
		BDirectory directory(path.Path());
		BEntry entry;
		std::vector<BString> names;
		while (directory.GetNextEntry(&entry) == B_OK) {
			char name[B_FILE_NAME_LENGTH];
			if (entry.GetName(name) == B_OK)
				names.push_back(name);
		}
		std::sort(names.begin(), names.end(),
			[](const BString& a, const BString& b) {
				return a.ICompare(b) < 0; });
		for (size_t i = 0; i < names.size(); i++) {
			BMessage* message = new BMessage(kMsgKeyboardLayout);
			message->AddString("name", names[i]);
			fLayoutMenu->AddItem(new BMenuItem(names[i], message));
		}

		fShortcutMenu = new BPopUpMenu("shortcutKey");
		BMessage* ctrl = new BMessage(kMsgShortcutKey);
		ctrl->AddInt32("style", BPrivate::SHORTCUT_KEYS_CTRL);
		fShortcutMenu->AddItem(new BMenuItem(B_TRANSLATE(
			"Ctrl (as on Windows and Linux)"), ctrl));
		BMessage* alt = new BMessage(kMsgShortcutKey);
		alt->AddInt32("style", BPrivate::SHORTCUT_KEYS_ALT);
		fShortcutMenu->AddItem(new BMenuItem(B_TRANSLATE(
			"Alt (as on Haiku and BeOS)"), alt));
		fShortcutField = new BMenuField("shortcutKey", NULL, fShortcutMenu);

		// Input's ranges (src/preferences/input/KeyboardView.cpp)
		fRate = new BSlider("repeatRate", B_TRANSLATE("Key repeat rate"),
			new BMessage(kMsgRepeatRate), 20, 300, B_HORIZONTAL);
		fRate->SetHashMarks(B_HASH_MARKS_BOTTOM);
		fRate->SetHashMarkCount(5);
		fRate->SetLimitLabels(B_TRANSLATE("Slow"), B_TRANSLATE("Fast"));
		fDelay = new BSlider("repeatDelay", B_TRANSLATE(
			"Delay until key repeat"), new BMessage(kMsgRepeatDelay), 250000,
			1000000, B_HORIZONTAL);
		fDelay->SetHashMarks(B_HASH_MARKS_BOTTOM);
		fDelay->SetHashMarkCount(4);
		fDelay->SetLimitLabels(B_TRANSLATE("Short"), B_TRANSLATE("Long"));
		BTextControl* test = new BTextControl("typingTest",
			B_TRANSLATE("Try it here:"), "", NULL);

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("keyboard")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("keyboardLayoutRow", B_TRANSLATE(
				"Keyboard layout:"), fLayoutField))
			.Add(BPrivate::labeled_flow("shortcutKeyRow", B_TRANSLATE(
				"Shortcut key:"), fShortcutField))
			.Add(new BPrivate::WrappingNote("shortcutKeyNote", B_TRANSLATE(
				"The key held for shortcuts such as copy (C) and paste (V). "
				"The other key of the two takes the first one's place.")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fRate)
			.Add(fDelay)
			.Add(test)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("keyboard"), B_TRANSLATE(
					"Edit keys and modifier keys" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fLayoutMenu->SetTargetForItems(this);
		fShortcutMenu->SetTargetForItems(this);
		fRate->SetTarget(this);
		fDelay->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgKeyboardLayout:
			{
				// the shortcut key in use is kept, as Keymap does for the
				// system's layouts
				KeymapFile current;
				current.SetToInUse();
				BPrivate::shortcut_key_style style
					= BPrivate::get_shortcut_key_style(current.Map());
				const char* name = message->GetString("name", "");
				BPath path;
				find_directory(B_SYSTEM_DATA_DIRECTORY, &path);
				path.Append("Keymaps");
				path.Append(name);
				KeymapFile layout;
				status_t status = layout.SetTo(path.Path());
				if (status == B_OK) {
					BPrivate::set_shortcut_key_style(layout.EditableMap(),
						style);
					status = layout.SaveAndUse(name);
				}
				printf("ControlPanel: keyboard layout %s: %s\n", name,
					strerror(status));
				_Show();
				break;
			}
			case kMsgShortcutKey:
			{
				KeymapFile current;
				current.SetToInUse();
				BPrivate::set_shortcut_key_style(current.EditableMap(),
					(BPrivate::shortcut_key_style)message->GetInt32("style",
						BPrivate::kDefaultShortcutKeyStyle));
				status_t status = current.SaveAndUse(
					KeymapFile::InUseName());
				printf("ControlPanel: shortcut key %s: %s\n",
					message->GetInt32("style", 0)
						== BPrivate::SHORTCUT_KEYS_CTRL ? "Ctrl" : "Alt",
					strerror(status));
				_Show();
				break;
			}
			case kMsgRepeatRate:
				set_key_repeat_rate(fRate->Value());
				break;
			case kMsgRepeatDelay:
			{
				// Input's four steps
				int32 delay = fDelay->Value();
				delay = delay < 375000 ? 250000 : delay < 625000 ? 500000
					: delay < 875000 ? 750000 : 1000000;
				fDelay->SetValue(delay);
				set_key_repeat_delay(delay);
				break;
			}
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	void _Show()
	{
		BString name = KeymapFile::InUseName();
		BMenuItem* item = fLayoutMenu->FindItem(name.String());
		if (item != NULL)
			item->SetMarked(true);
		else if (BMenuItem* marked = fLayoutMenu->FindMarked())
			marked->SetMarked(false);

		KeymapFile current;
		current.SetToInUse();
		BPrivate::shortcut_key_style style
			= BPrivate::get_shortcut_key_style(current.Map());
		for (int32 i = 0; i < fShortcutMenu->CountItems(); i++) {
			BMenuItem* choice = fShortcutMenu->ItemAt(i);
			choice->SetMarked(choice->Message()->GetInt32("style", -1)
				== style);
		}

		int32 rate;
		if (get_key_repeat_rate(&rate) == B_OK)
			fRate->SetValue(rate);
		bigtime_t delay;
		if (get_key_repeat_delay(&delay) == B_OK)
			fDelay->SetValue(delay);
	}

	BPopUpMenu*		fLayoutMenu;
	BMenuField*		fLayoutField;
	BPopUpMenu*		fShortcutMenu;
	BMenuField*		fShortcutField;
	BSlider*		fRate;
	BSlider*		fDelay;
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
		// the label on its own line, wrapping like the check boxes, keeps
		// the page narrow at large fonts
		BView* interTouchLabel = new BPrivate::WrappingNote("interTouchLabel",
			B_TRANSLATE("Synaptics touchpads over SMBus (InterTouch):"));
		fInterTouch = new BMenuField("interTouch", NULL, menu);
		fInterTouch->SetToolTip(B_TRANSLATE("Automatic uses SMBus for the "
			"touchpads known to work with it; otherwise they stay on PS/2."));

		fPrecision = new BPrivate::WrappingCheckBox("precisionTouchpad",
			B_TRANSLATE("Precision Touchpads over I2C"),
			new BMessage(kMsgPrecision));
		fPrecision->SetToolTip(B_TRANSLATE("Several fingers: two finger "
			"scrolling and tapping. Off, the touchpad works as a mouse."));
		fElan = new BPrivate::WrappingCheckBox("elanTouchpad",
			B_TRANSLATE("Elan I2C touchpads"), new BMessage(kMsgElan));
		fElan->SetToolTip(B_TRANSLATE("The Elan protocol, for the touchpads "
			"of Chromebooks and other laptops."));
		fThinkPad = new BPrivate::WrappingCheckBox("thinkpadKeys",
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


/*!	Control Panel audit piece 11 (decision 13: Mouse after Keyboard):
	pointer speed, acceleration, double-click speed, the primary button and
	the focus mode, from Input's mouse part. They are set for every
	pointing device (Input sets them for the device chosen in its list);
	the values shown are the first one's. Input's sliders and their
	conversions (src/preferences/input/InputMouse.cpp, SettingsView.cpp)
	are used as they are. Touchpads and the rarer settings stay in Input
	(its button).
*/
class MousePage : public BGroupView {
public:
	MousePage()
		:
		BGroupView("mouse", B_VERTICAL)
	{
		fSpeed = _Slider("mouseSpeed", B_TRANSLATE("Pointer speed"),
			kMsgMouseSpeed, B_TRANSLATE("Slow"), B_TRANSLATE("Fast"));
		fAcceleration = _Slider("mouseAcceleration", B_TRANSLATE(
			"Pointer acceleration"), kMsgMouseAcceleration,
			B_TRANSLATE("Slow"), B_TRANSLATE("Fast"));
		fClick = _Slider("doubleClickSpeed", B_TRANSLATE(
			"Double-click speed"), kMsgClickSpeed, B_TRANSLATE("Slow"),
			B_TRANSLATE("Fast"));

		fPrimaryMenu = new BPopUpMenu("primaryButton");
		BMessage* left = new BMessage(kMsgPrimaryButton);
		left->AddBool("right", false);
		fPrimaryMenu->AddItem(new BMenuItem(B_TRANSLATE("Left"), left));
		BMessage* right = new BMessage(kMsgPrimaryButton);
		right->AddBool("right", true);
		fPrimaryMenu->AddItem(new BMenuItem(B_TRANSLATE(
			"Right (left-handed)"), right));
		fPrimaryField = new BMenuField("primaryButton", NULL, fPrimaryMenu);

		fFocusMenu = new BPopUpMenu("focusMode");
		const struct {
			const char*	label;
			mode_mouse	mode;
		} kModes[] = {
			{ B_TRANSLATE("Click to focus and raise"), B_NORMAL_MOUSE },
			{ B_TRANSLATE("Click to focus"), B_CLICK_TO_FOCUS_MOUSE },
			{ B_TRANSLATE("Focus follows the pointer"),
				B_FOCUS_FOLLOWS_MOUSE },
		};
		for (size_t i = 0; i < B_COUNT_OF(kModes); i++) {
			BMessage* message = new BMessage(kMsgFocusMode);
			message->AddInt32("mode", kModes[i].mode);
			fFocusMenu->AddItem(new BMenuItem(kModes[i].label, message));
		}
		fFocusField = new BMenuField("focusMode", NULL, fFocusMenu);
		fNote = new BPrivate::WrappingNote("mouseNote", "");

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("mouse")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fSpeed)
			.Add(fAcceleration)
			.Add(fClick)
			.Add(BPrivate::labeled_flow("primaryButtonRow", B_TRANSLATE(
				"Primary button:"), fPrimaryField))
			.Add(BPrivate::labeled_flow("focusModeRow", B_TRANSLATE(
				"Window focus:"), fFocusField))
			.Add(fNote)
			.Add(new LaptopInputView())
				// relay M-22 item c (PR #210): the laptop input drivers'
				// switches
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("mouse"), B_TRANSLATE(
					"Touchpad and more pointer settings" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fSpeed->SetTarget(this);
		fAcceleration->SetTarget(this);
		fClick->SetTarget(this);
		fPrimaryMenu->SetTargetForItems(this);
		fFocusMenu->SetTargetForItems(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		std::vector<BString> devices = _Devices();
		switch (message->what) {
			case kMsgMouseSpeed:
			{
				// slow = 8192, fast = 524287 (Input)
				int32 speed = (int32)pow(2, fSpeed->Value() * 6.0 / 1000)
					* 8192;
				for (size_t i = 0; i < devices.size(); i++)
					set_mouse_speed(devices[i].String(), speed);
				break;
			}
			case kMsgMouseAcceleration:
			{
				int32 factor = (int32)pow(fAcceleration->Value() * 4.0 / 1000,
					2) * 16384;
				for (size_t i = 0; i < devices.size(); i++)
					set_mouse_acceleration(devices[i].String(), factor);
				break;
			}
			case kMsgClickSpeed:
			{
				bigtime_t speed = 1000000LL - fClick->Value() * 1000;
				for (size_t i = 0; i < devices.size(); i++)
					set_click_speed(devices[i].String(), speed);
				break;
			}
			case kMsgPrimaryButton:
			{
				bool right = message->GetBool("right", false);
				for (size_t i = 0; i < devices.size(); i++) {
					mouse_map map;
					if (get_mouse_map(devices[i].String(), &map) != B_OK)
						continue;
					map.button[0] = right ? B_SECONDARY_MOUSE_BUTTON
						: B_PRIMARY_MOUSE_BUTTON;
					map.button[1] = right ? B_PRIMARY_MOUSE_BUTTON
						: B_SECONDARY_MOUSE_BUTTON;
					set_mouse_map(devices[i].String(), &map);
				}
				printf("ControlPanel: primary button %s on %zu device(s)\n",
					right ? "right" : "left", devices.size());
				break;
			}
			case kMsgFocusMode:
				set_mouse_mode((mode_mouse)message->GetInt32("mode",
					B_NORMAL_MOUSE));
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	BSlider* _Slider(const char* name, const char* label, uint32 what,
		const char* low, const char* high)
	{
		BSlider* slider = new BSlider(name, label, new BMessage(what), 0,
			1000, B_HORIZONTAL);
		slider->SetHashMarks(B_HASH_MARKS_BOTTOM);
		slider->SetHashMarkCount(7);
		slider->SetLimitLabels(low, high);
		return slider;
	}

	//! The names of the pointing devices input_server has.
	static std::vector<BString> _Devices()
	{
		std::vector<BString> names;
		BList devices;
		if (get_input_devices(&devices) != B_OK)
			return names;
		for (int32 i = 0; i < devices.CountItems(); i++) {
			BInputDevice* device = (BInputDevice*)devices.ItemAt(i);
			if (device->Type() == B_POINTING_DEVICE)
				names.push_back(device->Name());
			delete device;
		}
		return names;
	}

	void _Show()
	{
		std::vector<BString> devices = _Devices();
		bool have = !devices.empty();
		fSpeed->SetEnabled(have);
		fAcceleration->SetEnabled(have);
		fClick->SetEnabled(have);
		fPrimaryField->SetEnabled(have);
		fNote->SetText(have ? B_TRANSLATE("These apply to every mouse and "
				"touchpad.") : B_TRANSLATE("No mouse or touchpad was found."));
		if (have) {
			const char* name = devices[0].String();
			int32 speed;
			if (get_mouse_speed(name, &speed) == B_OK && speed > 0) {
				fSpeed->SetValue(int32((log(speed / 8192.0) / log(2)) * 1000
					/ 6));
			}
			int32 factor;
			if (get_mouse_acceleration(name, &factor) == B_OK)
				fAcceleration->SetValue(int32(sqrt(factor / 16384.0) * 1000
					/ 4));
			bigtime_t click;
			if (get_click_speed(name, &click) == B_OK)
				fClick->SetValue(int32((1000000LL - click) / 1000));
			mouse_map map;
			if (get_mouse_map(name, &map) == B_OK) {
				fPrimaryMenu->ItemAt(map.button[0] == B_SECONDARY_MOUSE_BUTTON
					? 1 : 0)->SetMarked(true);
			}
		}
		mode_mouse mode = mouse_mode();
		for (int32 i = 0; i < fFocusMenu->CountItems(); i++) {
			BMenuItem* item = fFocusMenu->ItemAt(i);
			item->SetMarked(item->Message()->GetInt32("mode", -1) == mode);
		}
	}

	BSlider*		fSpeed;
	BSlider*		fAcceleration;
	BSlider*		fClick;
	BPopUpMenu*		fPrimaryMenu;
	BMenuField*		fPrimaryField;
	BPopUpMenu*		fFocusMenu;
	BMenuField*		fFocusField;
	BPrivate::WrappingNote* fNote;
};


/*!	Control Panel audit piece 11 (decision 13: Notifications, with its
	D-Bus part): the General tab of the Notifications preferences.
	- On/off, duration, width and position: the general keys of the
	  notification_server's settings file (kSettingsFile, a flattened
	  message the server watches); the file is read whole and the
	  per-application entries ("app_usage") are kept.
	- D-Bus: the session bus and its notifications, ~/config/settings/
	  Renga/dbus, written and applied as GeneralView.cpp does (the bus is
	  started or asked to quit at once).
	Per-application muting stays in the Notifications app (its button).
*/
class NotificationsPage : public BGroupView {
public:
	NotificationsPage()
		:
		BGroupView("notifications", B_VERTICAL)
	{
		fEnabled = new BPrivate::WrappingCheckBox("notificationsEnabled",
			B_TRANSLATE("Show notifications"),
			new BMessage(kMsgNotificationSetting));
		fDuration = new BSlider("notificationDuration", B_TRANSLATE(
			"How long they stay (seconds)"),
			new BMessage(kMsgNotificationSetting), kMinimumTimeout,
			kMaximumTimeout, B_HORIZONTAL);
		fDuration->SetHashMarks(B_HASH_MARKS_BOTTOM);
		fDuration->SetHashMarkCount(10);
		BString low, high;
		low << kMinimumTimeout;
		high << kMaximumTimeout;
		fDuration->SetLimitLabels(low.String(), high.String());
		fWidth = new BSlider("notificationWidth", B_TRANSLATE("Width"),
			new BMessage(kMsgNotificationSetting),
			(int32)(kMinimumWidth / kWidthStep),
			(int32)(kMaximumWidth / kWidthStep), B_HORIZONTAL);
		fWidth->SetHashMarks(B_HASH_MARKS_BOTTOM);
		fWidth->SetHashMarkCount(15);
		fWidth->SetLimitLabels(B_TRANSLATE("Narrow"), B_TRANSLATE("Wide"));

		fPositionMenu = new BPopUpMenu("notificationPosition");
		const struct {
			const char*	label;
			uint32		position;
		} kPositions[] = {
			{ B_TRANSLATE("Next to the Deskbar"), B_FOLLOW_DESKBAR },
			{ B_TRANSLATE("Lower right"), B_FOLLOW_BOTTOM | B_FOLLOW_RIGHT },
			{ B_TRANSLATE("Lower left"), B_FOLLOW_BOTTOM | B_FOLLOW_LEFT },
			{ B_TRANSLATE("Upper right"), B_FOLLOW_TOP | B_FOLLOW_RIGHT },
			{ B_TRANSLATE("Upper left"), B_FOLLOW_TOP | B_FOLLOW_LEFT },
		};
		for (size_t i = 0; i < B_COUNT_OF(kPositions); i++) {
			BMessage* message = new BMessage(kMsgNotificationSetting);
			message->AddInt32("position", (int32)kPositions[i].position);
			fPositionMenu->AddItem(new BMenuItem(kPositions[i].label,
				message));
		}
		fPositionField = new BMenuField("notificationPosition", NULL,
			fPositionMenu);

		fBus = new BPrivate::WrappingCheckBox("sessionBus", B_TRANSLATE(
			"Desktop services for Linux and ported programs (D-Bus)"),
			new BMessage(kMsgSessionBus));
		fBusNotifications = new BPrivate::WrappingCheckBox(
			"sessionBusNotifications", B_TRANSLATE("Show their notifications"),
			new BMessage(kMsgSessionBus));

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("notifications")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fEnabled)
			.Add(fDuration)
			.Add(fWidth)
			.Add(BPrivate::labeled_flow("notificationPositionRow",
				B_TRANSLATE("Where they appear:"), fPositionField))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fBus)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fBusNotifications)
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("notifications"), B_TRANSLATE(
					"Choose which programs may notify" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fEnabled->SetTarget(this);
		fDuration->SetTarget(this);
		fWidth->SetTarget(this);
		fPositionMenu->SetTargetForItems(this);
		fBus->SetTarget(this);
		fBusNotifications->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgNotificationSetting:
				_Save();
				_Show();
				break;
			case kMsgSessionBus:
			{
				bool enabled = fBus->Value() == B_CONTROL_ON;
				bool wasEnabled = !_BusSetting("disabled", false);
				_WriteBus(enabled,
					fBusNotifications->Value() == B_CONTROL_ON);
				if (enabled != wasEnabled) {
					if (enabled)
						be_roster->Launch(kBusSignature);
					else {
						BMessenger(kBusSignature).SendMessage(
							B_QUIT_REQUESTED);
					}
				}
				_Show();
				break;
			}
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	static constexpr const char* kBusSignature
		= "application/x-vnd.Renga-SessionBus";

	static BPath _Path()
	{
		BPath path;
		find_directory(B_USER_SETTINGS_DIRECTORY, &path);
		path.Append(kSettingsFile);
		return path;
	}

	static void _Load(BMessage& settings)
	{
		BFile file(_Path().Path(), B_READ_ONLY);
		if (file.InitCheck() != B_OK || settings.Unflatten(&file) != B_OK)
			settings.MakeEmpty();
	}

	void _Save()
	{
		BMessage settings;
		_Load(settings);
		settings.RemoveName(kAutoStartName);
		settings.RemoveName(kTimeoutName);
		settings.RemoveName(kWidthName);
		settings.RemoveName(kNotificationPositionName);
		settings.AddBool(kAutoStartName, fEnabled->Value() == B_CONTROL_ON);
		settings.AddInt32(kTimeoutName, fDuration->Value());
		settings.AddFloat(kWidthName, (float)(fWidth->Value() * kWidthStep));
		BMenuItem* item = fPositionMenu->FindMarked();
		settings.AddInt32(kNotificationPositionName, item != NULL
			? item->Message()->GetInt32("position", B_FOLLOW_DESKBAR)
			: (int32)kDefaultNotificationPosition);
		if (!settings.HasInt32(kIconSizeName))
			settings.AddInt32(kIconSizeName, (int32)kDefaultIconSize);
		BPath path = _Path();
		BPath directory;
		if (path.GetParent(&directory) == B_OK)
			create_directory(directory.Path(), 0755);
		BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
		status_t status = file.InitCheck();
		if (status == B_OK)
			status = settings.Flatten(&file);
		printf("ControlPanel: notification settings saved: %s\n",
			strerror(status));
	}

	//! GeneralView.cpp's bus_setting() and write_bus_settings()
	static bool _BusSetting(const char* name, bool defaultValue)
	{
		BPath path;
		if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
			|| path.Append("Renga/dbus") != B_OK)
			return defaultValue;
		FILE* file = fopen(path.Path(), "r");
		if (file == NULL)
			return defaultValue;
		char line[128];
		bool value = defaultValue;
		size_t length = strlen(name);
		while (fgets(line, sizeof(line), file) != NULL) {
			if (strncmp(line, name, length) == 0 && line[length] == ' ')
				value = strstr(line + length, "true") != NULL;
		}
		fclose(file);
		return value;
	}

	static void _WriteBus(bool enabled, bool notifications)
	{
		BPath path;
		if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
			|| path.Append("Renga") != B_OK)
			return;
		create_directory(path.Path(), 0755);
		path.Append("dbus");
		FILE* file = fopen(path.Path(), "w");
		if (file == NULL)
			return;
		fprintf(file, "# Notifications preferences: the D-Bus session bus\n"
			"disabled %s\nnotifications %s\n", enabled ? "false" : "true",
			notifications ? "true" : "false");
		fclose(file);
	}

	void _Show()
	{
		BMessage settings;
		_Load(settings);
		bool enabled = settings.GetBool(kAutoStartName, kDefaultAutoStart);
		fEnabled->SetValue(enabled ? B_CONTROL_ON : B_CONTROL_OFF);
		fDuration->SetValue(settings.GetInt32(kTimeoutName, kDefaultTimeout));
		fWidth->SetValue((int32)(settings.GetFloat(kWidthName, kDefaultWidth)
			/ kWidthStep));
		int32 position = settings.GetInt32(kNotificationPositionName,
			(int32)kDefaultNotificationPosition);
		for (int32 i = 0; i < fPositionMenu->CountItems(); i++) {
			BMenuItem* item = fPositionMenu->ItemAt(i);
			item->SetMarked(item->Message()->GetInt32("position", -1)
				== position);
		}
		fDuration->SetEnabled(enabled);
		fWidth->SetEnabled(enabled);
		fPositionField->SetEnabled(enabled);

		bool bus = !_BusSetting("disabled", false);
		fBus->SetValue(bus ? B_CONTROL_ON : B_CONTROL_OFF);
		fBusNotifications->SetValue(_BusSetting("notifications", true)
			? B_CONTROL_ON : B_CONTROL_OFF);
		fBusNotifications->SetEnabled(bus);
	}

	BPrivate::WrappingCheckBox*	fEnabled;
	BSlider*					fDuration;
	BSlider*					fWidth;
	BPopUpMenu*					fPositionMenu;
	BMenuField*					fPositionField;
	BPrivate::WrappingCheckBox*	fBus;
	BPrivate::WrappingCheckBox*	fBusNotifications;
};


/*!	Control Panel audit piece 11 (decision 13: Deskbar after
	Notifications): the Deskbar's options, set in the running Deskbar with
	the messages its preferences window sends (each with its new value,
	"be:value"; the Deskbar honours it since this piece) and read with
	kMsgGetDeskbarSettings. Where the Deskbar is: BDeskbar's location.
	The recent items' counts and the icon size stay in the Deskbar's own
	window (its button).
*/
class DeskbarPage : public BGroupView {
public:
	DeskbarPage()
		:
		BGroupView("deskbar", B_VERTICAL)
	{
		// (its name shows while no place is marked: the Deskbar is not up)
		fLocationMenu = new BPopUpMenu(B_TRANSLATE("Unavailable"));
		const struct {
			const char*			label;
			deskbar_location	location;
		} kLocations[] = {
			{ B_TRANSLATE("Along the top"), B_DESKBAR_TOP },
			{ B_TRANSLATE("Along the bottom"), B_DESKBAR_BOTTOM },
			{ B_TRANSLATE("Top right corner"), B_DESKBAR_RIGHT_TOP },
			{ B_TRANSLATE("Top left corner"), B_DESKBAR_LEFT_TOP },
			{ B_TRANSLATE("Bottom right corner"), B_DESKBAR_RIGHT_BOTTOM },
			{ B_TRANSLATE("Bottom left corner"), B_DESKBAR_LEFT_BOTTOM },
		};
		for (size_t i = 0; i < B_COUNT_OF(kLocations); i++) {
			BMessage* message = new BMessage(kMsgDeskbarLocation);
			message->AddInt32("location", kLocations[i].location);
			fLocationMenu->AddItem(new BMenuItem(kLocations[i].label,
				message));
		}
		fLocationField = new BMenuField("deskbarLocation", NULL,
			fLocationMenu);

		BLayoutBuilder::Group<> layout(this);
		layout.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("deskbar")))
			.Add(new BSeparatorView(B_HORIZONTAL));
		fNote = new BPrivate::WrappingNote("deskbarNote", "");
		fStartButton = new BButton("startDeskbar", B_TRANSLATE(
			"Start the Deskbar"), new BMessage(kMsgStartDeskbar));
		layout.AddGroup(B_HORIZONTAL)
				.Add(fNote, 1.0f)
				.Add(fStartButton)
			.End()
			.Add(BPrivate::labeled_flow("deskbarLocationRow", B_TRANSLATE(
				"Where it is:"), fLocationField));
		_Add(layout, "alwaysOnTop", B_TRANSLATE("Always on top"), 'TTop');
		_Add(layout, "autoRaise", B_TRANSLATE(
			"Come to the front when the pointer touches it"), 'AtRs');
		_Add(layout, "autoHide", B_TRANSLATE(
			"Hide it until the pointer touches its edge"), 'AtHd');
		layout.Add(new BSeparatorView(B_HORIZONTAL));
		_Add(layout, "showSearch", B_TRANSLATE("Search at the top of the "
			"menu"), 'DStS');
		_Add(layout, "searchCalculator", B_TRANSLATE("Calculator and unit "
			"conversion in the search"), 'DStC', true);
		_Add(layout, "searchFiles", B_TRANSLATE("Find files by name in the "
			"search"), 'DStF', true);
		_Add(layout, "showRestartInto", B_TRANSLATE("\"Restart into\" in "
			"the Shutdown menu"), 'DStR');
		_Add(layout, "rengaStartButton", B_TRANSLATE("Renga start button "
			"(off: the classic leaf)"), 'DStB');
		layout.Add(new BSeparatorView(B_HORIZONTAL));
		_Add(layout, "sortRunningApps", B_TRANSLATE(
			"Sort running programs by name"), 'SAps');
		_Add(layout, "trackerAlwaysFirst", B_TRANSLATE("Tracker always "
			"first"), 'TkFt');
		_Add(layout, "superExpando", B_TRANSLATE("Show each program's "
			"windows under it (expanders)"), 'SprE');
		_Add(layout, "expandNewTeams", B_TRANSLATE("Expand new programs"),
			'ExTm', true);
		_Add(layout, "hideLabels", B_TRANSLATE("Hide program names"),
			'hLbs');
		_Add(layout, "appRecentDocuments", B_TRANSLATE("Recent documents "
			"in each program's menu"), 'DStJ');
		_Add(layout, "switcherLinuxPrograms", B_TRANSLATE("Window switcher "
			"lists Linux programs"), 'DStW');
		layout.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("deskbar"), B_TRANSLATE(
					"Recent items and icon size" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fLocationMenu->SetTargetForItems(this);
		fStartButton->SetTarget(this);
		for (size_t i = 0; i < fSwitches.size(); i++)
			fSwitches[i]->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgDeskbarSwitch:
			{
				BControl* source = NULL;
				message->FindPointer("source", (void**)&source);
				if (source == NULL)
					break;
				// the Deskbar's own message, with the new value
				BMessage set(message->GetInt32("deskbar", 0));
				set.AddInt32("be:value", source->Value());
				status_t status = BMessenger(kDeskbarSignature).SendMessage(
					&set);
				printf("ControlPanel: Deskbar %s %s: %s\n", source->Name(),
					source->Value() == B_CONTROL_ON ? "on" : "off",
					strerror(status));
				snooze(100000);
				_Show();
				break;
			}
			case kMsgStartDeskbar:
			{
				status_t status = be_roster->Launch(kDeskbarSignature);
				printf("ControlPanel: start the Deskbar: %s\n",
					strerror(status));
				for (int i = 0; i < 40; i++) {
					BMessage request(kMsgGetDeskbarSettings);
					BMessage reply;
					if (BMessenger(kDeskbarSignature).SendMessage(&request,
							&reply, 500000, 500000) == B_OK)
						break;
					snooze(250000);
				}
				_Show();
				break;
			}
			case kMsgDeskbarLocation:
			{
				BDeskbar deskbar;
				bool expanded = deskbar.IsExpanded();
				deskbar.SetLocation((deskbar_location)message->GetInt32(
					"location", B_DESKBAR_RIGHT_TOP), expanded);
				snooze(100000);
				_Show();
				break;
			}
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	void _Add(BLayoutBuilder::Group<>& layout, const char* name,
		const char* label, uint32 deskbarWhat, bool indent = false)
	{
		BMessage* message = new BMessage(kMsgDeskbarSwitch);
		message->AddInt32("deskbar", deskbarWhat);
		BPrivate::WrappingCheckBox* box = new BPrivate::WrappingCheckBox(name,
			label, message);
		fSwitches.push_back(box);
		if (indent) {
			layout.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(box)
			.End();
		} else
			layout.Add(box);
	}

	void _Show()
	{
		BMessage request(kMsgGetDeskbarSettings);
		BMessage reply;
		bool read = BMessenger(kDeskbarSignature).SendMessage(&request,
			&reply, 2000000, 2000000) == B_OK;
		for (size_t i = 0; i < fSwitches.size(); i++) {
			BControl* box = fSwitches[i];
			box->SetEnabled(read);
			box->SetValue(reply.GetBool(box->Name(), false)
				? B_CONTROL_ON : B_CONTROL_OFF);
		}
		fLocationField->SetEnabled(read);
		fNote->SetText(read ? "" : B_TRANSLATE("The Deskbar is not running, "
			"so its options cannot be shown or changed."));
		if (read != fNote->IsHidden()) {
			if (read) {
				fNote->Hide();
				fStartButton->Hide();
			} else {
				fNote->Show();
				fStartButton->Show();
			}
		}
		if (!read)
			return;
		// the dependent options, as in the Deskbar's window
		_Enable("autoRaise", !reply.GetBool("alwaysOnTop", false));
		_Enable("searchCalculator", reply.GetBool("showSearch", false));
		_Enable("searchFiles", reply.GetBool("showSearch", false));
		_Enable("expandNewTeams", reply.GetBool("superExpando", false));
		deskbar_location location = BDeskbar().Location();
		for (int32 i = 0; i < fLocationMenu->CountItems(); i++) {
			BMenuItem* item = fLocationMenu->ItemAt(i);
			item->SetMarked(item->Message()->GetInt32("location", -1)
				== location);
		}
	}

	void _Enable(const char* name, bool enabled)
	{
		for (size_t i = 0; i < fSwitches.size(); i++) {
			if (strcmp(fSwitches[i]->Name(), name) == 0)
				fSwitches[i]->SetEnabled(enabled);
		}
	}

	BPopUpMenu*					fLocationMenu;
	BMenuField*					fLocationField;
	std::vector<BControl*>		fSwitches;
	BPrivate::WrappingNote*		fNote;
	BButton*					fStartButton;
};


/*!	Control Panel audit piece 11 (decision 13: Tracker after Deskbar):
	Tracker's options. Tracker keeps them in its own process, so the page
	asks it (kGetTrackerSettings) and sets each through its settings
	window's own control (kSetTrackerSetting), which applies it as a click
	does. The page's switches are named after those controls. The space
	bar colours stay in Tracker's window (its button); disk mounting is on
	"Storage".
*/
class TrackerPage : public BGroupView {
public:
	TrackerPage()
		:
		BGroupView("tracker", B_VERTICAL)
	{
		fVolumesMenu = new BPopUpMenu(B_TRANSLATE("Unavailable"));
		BMessage* disks = new BMessage(kMsgTrackerVolumes);
		disks->AddString("control", "showDisksIcon");
		fVolumesMenu->AddItem(new BMenuItem(B_TRANSLATE("One Disks icon"),
			disks));
		BMessage* volumes = new BMessage(kMsgTrackerVolumes);
		volumes->AddString("control", "volumesOnDesktop");
		fVolumesMenu->AddItem(new BMenuItem(B_TRANSLATE("An icon for each "
			"volume"), volumes));
		fVolumesField = new BMenuField("desktopVolumes", NULL, fVolumesMenu);

		fNote = new BPrivate::WrappingNote("trackerNote", "");
		fStartButton = new BButton("startTracker", B_TRANSLATE(
			"Start Tracker"), new BMessage(kMsgStartTracker));

		BLayoutBuilder::Group<> layout(this);
		layout.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("tracker")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.AddGroup(B_HORIZONTAL)
				.Add(fNote, 1.0f)
				.Add(fStartButton)
			.End()
			.Add(BPrivate::labeled_flow("desktopVolumesRow", B_TRANSLATE(
				"Disks on the desktop:"), fVolumesField));
		_Add(layout, "sharedVolumesOnDesktop", B_TRANSLATE(
			"Show shared volumes on the desktop too"), true);
		_Add(layout, "spaceBars", B_TRANSLATE("Show how full each volume "
			"is under its icon"));
		_Add(layout, "prefetch", B_TRANSLATE("Prepare folder menus in the "
			"background"));
		layout.Add(new BSeparatorView(B_HORIZONTAL));
		_Add(layout, "singleWindowBrowse", B_TRANSLATE("Open folders in "
			"the same window"));
		_Add(layout, "showNavigator", B_TRANSLATE("Show the navigator "
			"(back, forward and the path)"), true);
		_Add(layout, "fullPathInTitle", B_TRANSLATE("Show the folder's "
			"location in the title"));
		_Add(layout, "foldersFirst", B_TRANSLATE("List folders first"));
		_Add(layout, "hideDotFiles", B_TRANSLATE("Hide files whose names "
			"start with a dot"));
		_Add(layout, "typeAheadFiltering", B_TRANSLATE("Typing a name "
			"filters the window"));
		_Add(layout, "imageThumbnails", B_TRANSLATE("Show pictures as "
			"thumbnails"));
		_Add(layout, "folderSizes", B_TRANSLATE("Show folder sizes"));
		_Add(layout, "outlineSelection", B_TRANSLATE("Outline the "
			"selection rectangle only"));
		layout.Add(new BSeparatorView(B_HORIZONTAL));
		_Add(layout, "keepBoth", B_TRANSLATE("Offer \"Keep both\" when "
			"names collide"));
		_Add(layout, "openTerminal", B_TRANSLATE("\"Open Terminal here\" "
			"in folder menus"));
		_Add(layout, "quickLook", B_TRANSLATE("Quick Look with the space "
			"bar"));
		_Add(layout, "batchRename", B_TRANSLATE("Rename several items at "
			"once"));
		layout.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("tracker"), B_TRANSLATE(
					"Space bar colours" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fVolumesMenu->SetTargetForItems(this);
		fStartButton->SetTarget(this);
		for (size_t i = 0; i < fSwitches.size(); i++)
			fSwitches[i]->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgTrackerSwitch:
			{
				BControl* source = NULL;
				message->FindPointer("source", (void**)&source);
				if (source != NULL)
					_Set(source->Name(), source->Value());
				break;
			}
			case kMsgTrackerVolumes:
				_Set(message->GetString("control", ""), B_CONTROL_ON);
				break;
			case kMsgStartTracker:
			{
				status_t status = be_roster->Launch(kTrackerSignature);
				printf("ControlPanel: start Tracker: %s\n",
					strerror(status));
				for (int i = 0; i < 40 && !_Read(NULL); i++)
					snooze(250000);
				_Show();
				break;
			}
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	void _Add(BLayoutBuilder::Group<>& layout, const char* name,
		const char* label, bool indent = false)
	{
		BPrivate::WrappingCheckBox* box = new BPrivate::WrappingCheckBox(name,
			label, new BMessage(kMsgTrackerSwitch));
		fSwitches.push_back(box);
		if (indent) {
			layout.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(box)
			.End();
		} else
			layout.Add(box);
	}

	void _Set(const char* control, int32 value)
	{
		BMessage set(BPrivate::kSetTrackerSetting);
		set.AddString("name", control);
		set.AddInt32("value", value);
		BMessage reply;
		status_t status = BMessenger(kTrackerSignature).SendMessage(&set,
			&reply, 2000000, 2000000);
		if (status == B_OK)
			status = reply.GetInt32("status", B_ERROR);
		printf("ControlPanel: Tracker %s %" B_PRId32 ": %s\n", control,
			value, strerror(status));
		snooze(100000);
		_Show();
	}

	bool _Read(BMessage* settings)
	{
		BMessage request(BPrivate::kGetTrackerSettings);
		BMessage reply;
		if (BMessenger(kTrackerSignature).SendMessage(&request, &reply,
				2000000, 2000000) != B_OK
			|| reply.GetInt32("status", B_ERROR) != B_OK) {
			return false;
		}
		if (settings != NULL)
			*settings = reply;
		return true;
	}

	void _Show()
	{
		BMessage settings;
		bool read = _Read(&settings);
		for (size_t i = 0; i < fSwitches.size(); i++) {
			BControl* box = fSwitches[i];
			BString enabled(box->Name());
			enabled << ":enabled";
			box->SetEnabled(read && settings.GetBool(enabled.String(),
				false));
			box->SetValue(settings.GetInt32(box->Name(), B_CONTROL_OFF));
		}
		fVolumesField->SetEnabled(read);
		for (int32 i = 0; i < fVolumesMenu->CountItems(); i++) {
			BMenuItem* item = fVolumesMenu->ItemAt(i);
			item->SetMarked(read && settings.GetInt32(
				item->Message()->GetString("control", ""), 0) != 0);
		}
		fNote->SetText(read ? "" : B_TRANSLATE("Tracker is not running, so "
			"its options cannot be shown or changed."));
		if (read != fNote->IsHidden()) {
			if (read) {
				fNote->Hide();
				fStartButton->Hide();
			} else {
				fNote->Show();
				fStartButton->Show();
			}
		}
	}

	BPopUpMenu*					fVolumesMenu;
	BMenuField*					fVolumesField;
	std::vector<BControl*>		fSwitches;
	BPrivate::WrappingNote*		fNote;
	BButton*					fStartButton;
};


/*!	Control Panel audit piece 11 (decision 13: Time after Tracker): the
	time zone (shown; choosing one stays in the Time window with its map
	of zones), what the hardware clock keeps (RTC_time_settings and the
	kernel, as Time's zone tab does), setting the clock from the internet
	at startup ("networktime settings", other entries kept) and now (Time
	--update), and the Deskbar's clock (its own messages, which toggle: a
	switch is sent only when the Deskbar's state differs).
*/
class TimePage : public BGroupView {
public:
	TimePage()
		:
		BGroupView("time", B_VERTICAL),
		fSyncThread(-1)
	{
		fZone = new BStringView("timeZone", "");
		fRTCMenu = new BPopUpMenu("rtcMode");
		BMessage* local = new BMessage(kMsgTimeRTC);
		local->AddBool("gmt", false);
		fRTCMenu->AddItem(new BMenuItem(B_TRANSLATE("Local time"), local));
		BMessage* gmt = new BMessage(kMsgTimeRTC);
		gmt->AddBool("gmt", true);
		fRTCMenu->AddItem(new BMenuItem(B_TRANSLATE("Universal time (UTC), "
			"as Linux uses"), gmt));
		BMenuField* rtcField = new BMenuField("rtcMode", NULL, fRTCMenu);

		fSyncAtBoot = new BPrivate::WrappingCheckBox("syncAtBoot",
			B_TRANSLATE("Set the clock from the internet at startup"),
			new BMessage(kMsgTimeSyncAtBoot));
		fSyncNow = new BButton("syncNow", B_TRANSLATE(
			"Set the clock from the internet now"),
			new BMessage(kMsgTimeSyncNow));
		fSyncResult = new BPrivate::WrappingNote("syncResult", "");

		fShowClock = _ClockBox("showClock", B_TRANSLATE(
			"Show the clock in the Deskbar"));
		fShowSeconds = _ClockBox("showSeconds", B_TRANSLATE("With seconds"));
		fShowDayOfWeek = _ClockBox("showDayOfWeek", B_TRANSLATE(
			"With the day of the week"));
		fShowTimeZone = _ClockBox("showTimeZone", B_TRANSLATE(
			"With the time zone"));

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("time")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("timeZoneRow", B_TRANSLATE(
				"Time zone:"), fZone))
			.Add(BPrivate::labeled_flow("rtcModeRow", B_TRANSLATE(
				"The computer's hardware clock keeps:"), rtcField))
			.Add(fSyncAtBoot)
			.AddGroup(B_HORIZONTAL)
				.Add(fSyncNow)
				.AddGlue()
			.End()
			.Add(fSyncResult)
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fShowClock)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fShowSeconds)
				.Add(fShowDayOfWeek)
				.Add(fShowTimeZone)
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("time"), B_TRANSLATE(
					"Date, time and time zone" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual ~TimePage()
	{
		delete fRefresh;
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fRTCMenu->SetTargetForItems(this);
		fSyncAtBoot->SetTarget(this);
		fSyncNow->SetTarget(this);
		fShowClock->SetTarget(this);
		fShowSeconds->SetTarget(this);
		fShowDayOfWeek->SetTarget(this);
		fShowTimeZone->SetTarget(this);
		_Show();
		// the zone and the clock can change elsewhere (the Time window,
		// the Deskbar's menu)
		BMessage refresh(kMsgTimeRefresh);
		fRefresh = new BMessageRunner(BMessenger(this), &refresh, 2000000);
	}

	virtual void DetachedFromWindow()
	{
		delete fRefresh;
		fRefresh = NULL;
		BGroupView::DetachedFromWindow();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgTimeRTC:
			{
				bool gmt = message->GetBool("gmt", false);
				BPath path;
				if (find_directory(B_USER_SETTINGS_DIRECTORY, &path, true)
						== B_OK) {
					path.Append("RTC_time_settings");
					BFile file(path.Path(), B_CREATE_FILE | B_ERASE_FILE
						| B_WRITE_ONLY);
					if (file.InitCheck() == B_OK)
						file.Write(gmt ? "gmt" : "local", gmt ? 3 : 5);
				}
				status_t status = _kern_set_real_time_clock_is_gmt(gmt);
				printf("ControlPanel: hardware clock keeps %s: %s\n",
					gmt ? "UTC" : "local time", strerror(status));
				_Show();
				break;
			}
			case kMsgTimeSyncAtBoot:
			{
				BMessage settings;
				_ReadNetworkTime(settings);
				bool on = fSyncAtBoot->Value() == B_CONTROL_ON;
				if (settings.ReplaceBool("synchronize at boot", on) != B_OK)
					settings.AddBool("synchronize at boot", on);
				status_t status = _WriteNetworkTime(settings);
				printf("ControlPanel: synchronize at boot %d: %s\n", on,
					strerror(status));
				_Show();
				break;
			}
			case kMsgTimeSyncNow:
			{
				if (fSyncThread >= 0)
					break;
				fSyncNow->SetEnabled(false);
				fSyncResult->SetText(B_TRANSLATE("Asking the time servers"
					B_UTF8_ELLIPSIS));
				BMessenger* target = new BMessenger(this);
				fSyncThread = spawn_thread(_SyncThread, "time sync",
					B_NORMAL_PRIORITY, target);
				if (fSyncThread < 0 || resume_thread(fSyncThread) != B_OK) {
					delete target;
					fSyncThread = -1;
					fSyncNow->SetEnabled(true);
				}
				break;
			}
			case kMsgTimeSyncDone:
			{
				fSyncThread = -1;
				fSyncNow->SetEnabled(true);
				BString output = message->GetString("output", "");
				printf("ControlPanel: time sync: %s\n", output.String());
				fSyncResult->SetText(output.StartsWith("Synchronization "
						"successful")
					? B_TRANSLATE("The clock was set from the internet.")
					: B_TRANSLATE("The clock could not be set from the "
						"internet. Check the network, or the servers in the "
						"Time window."));
				break;
			}
			case kMsgTimeClock:
			{
				BControl* source = NULL;
				message->FindPointer("source", (void**)&source);
				BMessage clock;
				if (source == NULL || !_ReadClock(clock))
					break;
				bool want = source->Value() == B_CONTROL_ON;
				if (clock.GetBool(source->Name(), !want) != want) {
					uint32 what = source == fShowClock
							? kDeskbarShowHideTime
						: source == fShowSeconds ? kDeskbarShowSeconds
						: source == fShowDayOfWeek ? kDeskbarShowDayOfWeek
						: kDeskbarShowTimeZone;
					BMessenger(kDeskbarSignature).SendMessage(what);
					printf("ControlPanel: Deskbar clock %s %d\n",
						source->Name(), want);
				}
				snooze(150000);
				_Show();
				break;
			}
			case kMsgTimeRefresh:
				_Show();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	BPrivate::WrappingCheckBox* _ClockBox(const char* name, const char* label)
	{
		return new BPrivate::WrappingCheckBox(name, label,
			new BMessage(kMsgTimeClock));
	}

	static status_t _SyncThread(void* data)
	{
		BMessenger* target = (BMessenger*)data;
		BString output;
		// at most 20 s: without a network, resolving the servers' names
		// can take minutes (seen in the harness)
		FILE* pipe = popen("timeout 20 /boot/system/preferences/Time "
			"--update 2>&1", "r");
		if (pipe != NULL) {
			char line[256];
			while (fgets(line, sizeof(line), pipe) != NULL)
				output << line;
			pclose(pipe);
		}
		output.Trim();
		BMessage done(kMsgTimeSyncDone);
		done.AddString("output", output);
		target->SendMessage(&done);
		delete target;
		return B_OK;
	}

	static status_t _NetworkTimePath(BPath& path)
	{
		status_t status = find_directory(B_USER_SETTINGS_DIRECTORY, &path);
		if (status == B_OK)
			status = path.Append("networktime settings");
		return status;
	}

	//! The Time preferences' file, or its defaults (NetworkTimeView.cpp)
	static void _ReadNetworkTime(BMessage& settings)
	{
		BPath path;
		BFile file;
		if (_NetworkTimePath(path) == B_OK
			&& file.SetTo(path.Path(), B_READ_ONLY) == B_OK
			&& settings.Unflatten(&file) == B_OK) {
			return;
		}
		settings.MakeEmpty();
		settings.AddString("server", "pool.ntp.org");
		settings.AddString("server", "de.pool.ntp.org");
		settings.AddString("server", "time.nist.gov");
		settings.AddInt32("default server", 0);
		settings.AddBool("synchronize at boot", true);
		settings.AddBool("try all servers", true);
	}

	static status_t _WriteNetworkTime(const BMessage& settings)
	{
		BPath path;
		status_t status = _NetworkTimePath(path);
		if (status != B_OK)
			return status;
		BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE
			| B_ERASE_FILE);
		status = file.InitCheck();
		if (status == B_OK)
			status = settings.Flatten(&file);
		return status;
	}

	bool _ReadClock(BMessage& clock)
	{
		BMessage request(kDeskbarGetClockSettings);
		return BMessenger(kDeskbarSignature).SendMessage(&request, &clock,
			1000000, 1000000) == B_OK && clock.HasBool("showClock");
	}

	void _Show()
	{
		BTimeZone zone;
		BString zoneText;
		if (BLocaleRoster::Default()->GetDefaultTimeZone(&zone) == B_OK) {
			int32 offset = zone.OffsetFromGMT();
			zoneText.SetToFormat("%s (UTC%c%02d:%02d)", zone.ID().String(),
				offset < 0 ? '-' : '+', (int)(labs(offset) / 3600),
				(int)(labs(offset) % 3600 / 60));
		} else
			zoneText = B_TRANSLATE("Unknown");
		if (zoneText != fZone->Text())
			fZone->SetText(zoneText);

		bool gmt = false;
		_kern_get_real_time_clock_is_gmt(&gmt);
		fRTCMenu->ItemAt(gmt ? 1 : 0)->SetMarked(true);

		BMessage settings;
		_ReadNetworkTime(settings);
		fSyncAtBoot->SetValue(settings.GetBool("synchronize at boot", true)
			? B_CONTROL_ON : B_CONTROL_OFF);

		BMessage clock;
		bool read = _ReadClock(clock);
		bool shown = read && clock.GetBool("showClock", false);
		fShowClock->SetEnabled(read);
		fShowClock->SetValue(shown ? B_CONTROL_ON : B_CONTROL_OFF);
		BControl* parts[] = { fShowSeconds, fShowDayOfWeek, fShowTimeZone };
		for (size_t i = 0; i < B_COUNT_OF(parts); i++) {
			parts[i]->SetEnabled(shown);
			parts[i]->SetValue(clock.GetBool(parts[i]->Name(), false)
				? B_CONTROL_ON : B_CONTROL_OFF);
		}
	}

	BStringView*				fZone;
	BPopUpMenu*					fRTCMenu;
	BPrivate::WrappingCheckBox*	fSyncAtBoot;
	BButton*					fSyncNow;
	BPrivate::WrappingNote*		fSyncResult;
	BPrivate::WrappingCheckBox*	fShowClock;
	BPrivate::WrappingCheckBox*	fShowSeconds;
	BPrivate::WrappingCheckBox*	fShowDayOfWeek;
	BPrivate::WrappingCheckBox*	fShowTimeZone;
	BMessageRunner*				fRefresh = NULL;
	thread_id					fSyncThread;
};


/*!	Control Panel audit piece 11 (decision 13: Network after Time): each
	network connection with its state (connected and its address, the
	Wi-Fi network's name, no cable, getting an address, off) and a switch
	to use it or not (IFF_UP, as the Network window's "Disable" button).
	Choosing a Wi-Fi network, the addresses and the network services stay
	in the Network window, behind the page's button. The list follows the
	devices every 2 s.
*/
class NetworkPage : public BGroupView {
public:
	NetworkPage()
		:
		BGroupView("network", B_VERTICAL),
		fRefresh(NULL)
	{
		fList = new BGroupView("networkConnections", B_VERTICAL);
		fEmpty = new BPrivate::WrappingNote("networkNone", B_TRANSLATE(
			"No network devices were found."));
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("network")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fEmpty)
			.Add(fList)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("network"), B_TRANSLATE(
					"Wi-Fi, addresses and services" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		_Show();
		BMessage refresh(kMsgNetworkRefresh);
		fRefresh = new BMessageRunner(BMessenger(this), &refresh, 2000000);
	}

	virtual void DetachedFromWindow()
	{
		delete fRefresh;
		fRefresh = NULL;
		BGroupView::DetachedFromWindow();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgNetworkUse:
			{
				BControl* source = NULL;
				message->FindPointer("source", (void**)&source);
				const char* name = message->GetString("interface", "");
				BNetworkInterface interface(name);
				if (source == NULL || !interface.Exists())
					break;
				uint32 flags = interface.Flags();
				if (source->Value() == B_CONTROL_ON)
					flags |= IFF_UP;
				else
					flags &= ~IFF_UP;
				status_t status = interface.SetFlags(flags);
				if (source->Value() == B_CONTROL_ON)
					fStarted[name] = system_time();
				printf("ControlPanel: network %s %s: %s\n", name,
					source->Value() == B_CONTROL_ON ? "on" : "off",
					strerror(status));
				_Show();
				break;
			}
			case kMsgNetworkRefresh:
				_Show();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	struct Row {
		BString						name;
		BPrivate::WrappingCheckBox*	use;
		BPrivate::WrappingNote*		state;
	};

	//! the interfaces to show: not the loopback
	static void _Interfaces(std::vector<BString>& names)
	{
		BNetworkRoster& roster = BNetworkRoster::Default();
		BNetworkInterface interface;
		uint32 cookie = 0;
		while (roster.GetNextInterface(&cookie, interface) == B_OK) {
			if ((interface.Flags() & IFF_LOOPBACK) != 0)
				continue;
			names.push_back(interface.Name());
		}
		std::sort(names.begin(), names.end());
	}

	static BString _Label(const BString& name)
	{
		BNetworkDevice device(name.String());
		BString shortName(name);
		shortName.RemoveFirst("/dev/net/");
		BString label;
		label.SetToFormat(device.IsWireless() ? B_TRANSLATE("Use Wi-Fi (%s)")
			: B_TRANSLATE("Use the wired connection (%s)"), shortName.String());
		return label;
	}

	BString _State(BNetworkInterface& interface)
	{
		uint32 flags = interface.Flags();
		if ((flags & IFF_UP) == 0)
			return B_TRANSLATE("Off.");
		// just turned on: the link takes a moment (no "no cable" then)
		std::map<BString, bigtime_t>::iterator started
			= fStarted.find(interface.Name());
		if (started != fStarted.end()) {
			if (!interface.HasLink()
				&& system_time() - started->second < 10000000)
				return B_TRANSLATE("Starting" B_UTF8_ELLIPSIS);
			if (interface.HasLink())
				fStarted.erase(started);
		}
		BNetworkDevice device(interface.Name());
		BString network;
		if (device.IsWireless()) {
			BNetworkAddress address;
			uint32 cookie = 0;
			wireless_network wireless;
			if (device.GetNextAssociatedNetwork(cookie, address) == B_OK
				&& device.GetNetwork(address, wireless) == B_OK)
				network = wireless.name;
		}
		if (!interface.HasLink()) {
			return device.IsWireless()
				? B_TRANSLATE("Not connected to a Wi-Fi network.")
				: B_TRANSLATE("No cable, or nothing at its other end.");
		}
		if ((flags & IFF_CONFIGURING) != 0)
			return B_TRANSLATE("Getting an address" B_UTF8_ELLIPSIS);
		BString addresses;
		for (int32 i = 0; i < interface.CountAddresses(); i++) {
			BNetworkInterfaceAddress address;
			if (interface.GetAddressAt(i, address) != B_OK
				|| address.Address().IsEmpty()
				|| address.Address().IsLinkLocal())
				continue;
			if (!addresses.IsEmpty())
				addresses << ", ";
			addresses << address.Address().ToString(false);
		}
		BString state;
		if (!network.IsEmpty()) {
			state.SetToFormat(B_TRANSLATE("Connected to \"%s\"."),
				network.String());
		} else
			state = B_TRANSLATE("Connected.");
		if (!addresses.IsEmpty()) {
			BString text;
			text.SetToFormat(B_TRANSLATE("Address: %s"), addresses.String());
			state << " " << text;
		} else
			state << " " << B_TRANSLATE("No address yet.");
		return state;
	}

	void _Show()
	{
		std::vector<BString> names;
		_Interfaces(names);
		bool same = names.size() == fRows.size();
		for (size_t i = 0; same && i < names.size(); i++)
			same = names[i] == fRows[i].name;
		if (!same) {
			for (size_t i = 0; i < fRows.size(); i++) {
				fRows[i].use->RemoveSelf();
				delete fRows[i].use;
				fRows[i].state->RemoveSelf();
				delete fRows[i].state;
			}
			fRows.clear();
			for (size_t i = 0; i < names.size(); i++) {
				BString shortName(names[i]);
				shortName.RemoveFirst("/dev/net/");
				BMessage* message = new BMessage(kMsgNetworkUse);
				message->AddString("interface", names[i]);
				Row row;
				row.name = names[i];
				BString useName("useNetwork_");
				useName << shortName;
				BString stateName("networkState_");
				stateName << shortName;
				row.use = new BPrivate::WrappingCheckBox(useName.String(),
					_Label(names[i]).String(), message);
				row.state = new BPrivate::WrappingNote(stateName.String(),
					"");
				fList->GroupLayout()->AddView(row.use);
				BGroupView* indent = new BGroupView(B_VERTICAL);
				indent->GroupLayout()->SetInsets(B_USE_DEFAULT_SPACING, 0, 0,
					0);
				indent->GroupLayout()->AddView(row.state);
				fList->GroupLayout()->AddView(indent);
				if (Window() != NULL)
					row.use->SetTarget(this);
				fRows.push_back(row);
			}
		}
		if (names.empty() != fEmpty->IsHidden()) {
			if (names.empty())
				fEmpty->Show();
			else
				fEmpty->Hide();
		}
		for (size_t i = 0; i < fRows.size(); i++) {
			BNetworkInterface interface(fRows[i].name.String());
			fRows[i].use->SetValue((interface.Flags() & IFF_UP) != 0
				? B_CONTROL_ON : B_CONTROL_OFF);
			BString state = _State(interface);
			if (state != fRows[i].state->Text())
				fRows[i].state->SetText(state);
		}
	}

	BGroupView*					fList;
	BPrivate::WrappingNote*		fEmpty;
	std::vector<Row>			fRows;
	BMessageRunner*				fRefresh;
	std::map<BString, bigtime_t>	fStarted;
};


/*!	Control Panel audit piece 11 (decision 13: Software after Network):
	checking for updates and getting more software (buttons for
	SoftwareUpdater and HaikuDepot), the package boundary's switch
	("Protect Renga's packages", RengaBoundary; turning it off asks first,
	Cancel by default, as in the Repositories window) and where software
	comes from (the configured repositories, shown). Adding, removing or
	turning off repositories stays in the Repositories window, behind the
	page's button.
*/
class SoftwarePage : public BGroupView {
public:
	SoftwarePage()
		:
		BGroupView("software", B_VERTICAL),
		fRefresh(NULL)
	{
		BMessage* updater = new BMessage(kMsgSoftwareOpen);
		updater->AddString("path", "/boot/system/apps/SoftwareUpdater");
		BMessage* depot = new BMessage(kMsgSoftwareOpen);
		depot->AddString("path", "/boot/system/apps/HaikuDepot");
		fUpdates = new BButton("checkUpdates", B_TRANSLATE(
			"Check for updates" B_UTF8_ELLIPSIS), updater);
		fDepot = new BButton("getSoftware", B_TRANSLATE(
			"Get more software" B_UTF8_ELLIPSIS), depot);
		fGuard = new BPrivate::WrappingCheckBox("rengaGuard", B_TRANSLATE(
			"Protect Renga's packages from replacement by other sources"),
			new BMessage(kMsgSoftwareGuard));
		fGuardNote = new BPrivate::WrappingNote("rengaGuardNote",
			B_TRANSLATE("Updates then keep Renga's own builds of its "
				"packages, even where Haiku or HaikuPorts has a newer "
				"one."));
		fSources = new BPrivate::WrappingNote("softwareSources", "");

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("software")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			// (one per row: side by side they are too wide at 24 pt)
			.AddGroup(B_HORIZONTAL)
				.Add(fUpdates)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(fDepot)
				.AddGlue()
			.End()
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fGuard)
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(fGuardNote)
			.End()
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fSources)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("software"), B_TRANSLATE(
					"Change where software comes from" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fUpdates->SetTarget(this);
		fDepot->SetTarget(this);
		fGuard->SetTarget(this);
		_Show();
		// the Repositories window and Renga Depot change the same things
		BMessage refresh(kMsgSoftwareRefresh);
		fRefresh = new BMessageRunner(BMessenger(this), &refresh, 2000000);
	}

	virtual void DetachedFromWindow()
	{
		delete fRefresh;
		fRefresh = NULL;
		BGroupView::DetachedFromWindow();
	}

	virtual void MessageReceived(BMessage* message)
	{
		using BPackageKit::BPrivate::RengaBoundary;
		switch (message->what) {
			case kMsgSoftwareOpen:
			{
				entry_ref ref;
				status_t status = get_ref_for_path(message->GetString("path",
					""), &ref);
				if (status == B_OK)
					status = be_roster->Launch(&ref);
				printf("ControlPanel: open %s: %s\n",
					message->GetString("path", ""), strerror(status));
				break;
			}
			case kMsgSoftwareGuard:
			{
				if (fGuard->Value() == B_CONTROL_ON) {
					_WriteGuard(true);
					break;
				}
				// asked first, Cancel by default; the switch shows "on"
				// until the answer
				fGuard->SetValue(B_CONTROL_ON);
				BAlert* alert = new BAlert(B_TRANSLATE(
						"Protect Renga's packages"),
					B_TRANSLATE("Updates may then replace Renga's packages "
						"with Haiku's or HaikuPorts' builds. A restore point "
						"is still made before each such replacement."),
					B_TRANSLATE("Turn off"), B_TRANSLATE("Cancel"), NULL,
					B_WIDTH_AS_USUAL, B_WARNING_ALERT);
				alert->SetShortcut(1, B_ESCAPE);
				alert->Go(new BInvoker(new BMessage(kMsgSoftwareGuardOff),
					this));
				break;
			}
			case kMsgSoftwareGuardOff:
				if (message->GetInt32("which", 1) == 0)
					_WriteGuard(false);
				break;
			case kMsgSoftwareRefresh:
				_Show();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	void _WriteGuard(bool enabled)
	{
		using BPackageKit::BPrivate::RengaBoundary;
		status_t status = RengaBoundary::WriteGuardSetting(enabled);
		printf("ControlPanel: protect Renga's packages %d: %s\n", enabled,
			strerror(status));
		if (status != B_OK) {
			BString text(B_TRANSLATE("The setting could not be saved: "
				"%error%"));
			text.ReplaceFirst("%error%", strerror(status));
			BAlert* alert = new BAlert(B_TRANSLATE(
				"Protect Renga's packages"), text.String(), B_TRANSLATE("OK"),
				NULL, NULL, B_WIDTH_AS_USUAL, B_STOP_ALERT);
			alert->Go(NULL);
		}
		_Show();
	}

	void _Show()
	{
		using BPackageKit::BPrivate::RengaBoundary;
		fGuard->SetValue(RengaBoundary::IsGuardEnabled()
			? B_CONTROL_ON : B_CONTROL_OFF);

		BPackageKit::BPackageRoster roster;
		BStringList names;
		BString list;
		if (roster.GetRepositoryNames(names) == B_OK) {
			names.Sort();
			for (int32 i = 0; i < names.CountStrings(); i++) {
				if (!list.IsEmpty())
					list << ", ";
				list << names.StringAt(i);
			}
		}
		BString sources;
		if (list.IsEmpty())
			sources = B_TRANSLATE("No repositories are set up.");
		else {
			sources = B_TRANSLATE("Software comes from these repositories: "
				"%list%.");
			sources.ReplaceFirst("%list%", list);
		}
		if (sources != fSources->Text())
			fSources->SetText(sources);
	}

	BButton*					fUpdates;
	BButton*					fDepot;
	BPrivate::WrappingCheckBox*	fGuard;
	BPrivate::WrappingNote*		fGuardNote;
	BPrivate::WrappingNote*		fSources;
	BMessageRunner*				fRefresh;
};


// the Appearance preferences' private calls (src/preferences/appearance)
extern void _set_system_font_(const char* which, font_family family,
	font_style style, float size);
extern status_t _get_system_default_font_(const char* which,
	font_family family, font_style style, float* _size);
extern void set_subpixel_antialiasing(bool subpix);
extern status_t get_subpixel_antialiasing(bool* subpix);


/*!	Control Panel audit, after decision 13's pages (Q-23, working answer
	A): the Appearance preferences' everyday settings. Text size (the
	plain, bold, fixed and menu fonts, each keeping its family and style),
	window borders (the decorator, DecorInfoUtility), scroll bar arrows
	(scroll_bar_info) and smoothing text for LCD screens (subpixel
	antialiasing). Colours, the fonts themselves, the controls' look and
	the finer text rendering stay in the Appearance window, behind the
	page's button. The current sizes come from app_server's saved font
	settings, since be_plain_font does not follow changes in a running
	program.

	Relay A-25: the page has two sections, "Text" and "Windows". Kasen's
	window settings (shadows, rounded corners, transparency, animations,
	tear-free drawing from M-30, and its decorator choice, which replaces
	"Window borders") are added to the "appearanceWindows" group with
	their features, each with its index entry; none is shown before it
	works. Snapping and tiling stay on "Windows and workspaces".
*/
class AppearancePage : public BGroupView {
public:
	AppearancePage()
		:
		BGroupView("appearance", B_VERTICAL)
	{
		fSizeMenu = new BPopUpMenu("textSize");
		font_family family;
		font_style style;
		float standard = 12;
		_get_system_default_font_("plain", family, style, &standard);
		const int kSizes[] = { 10, 11, 12, 13, 14, 16, 18, 20, 24 };
		for (size_t i = 0; i < B_COUNT_OF(kSizes); i++) {
			BString label;
			if (kSizes[i] == (int)standard) {
				label.SetToFormat(B_TRANSLATE("%d points (standard)"),
					kSizes[i]);
			} else
				label.SetToFormat(B_TRANSLATE("%d points"), kSizes[i]);
			BMessage* message = new BMessage(kMsgAppearanceTextSize);
			message->AddFloat("size", kSizes[i]);
			fSizeMenu->AddItem(new BMenuItem(label, message));
		}
		BMenuField* sizeField = new BMenuField("textSize", NULL, fSizeMenu);

		fDecorMenu = new BPopUpMenu("windowBorders");
		for (int32 i = 0; i < fDecors.CountDecorators(); i++) {
			DecorInfo* decor = fDecors.DecoratorAt(i);
			if (decor == NULL)
				continue;
			BString label(decor->Name());
			label.RemoveLast("Decorator").Trim();
			BMessage* message = new BMessage(kMsgAppearanceDecor);
			message->AddString("decor", decor->ShortcutName());
			fDecorMenu->AddItem(new BMenuItem(label, message));
		}
		BMenuField* decorField = new BMenuField("windowBorders", NULL,
			fDecorMenu);

		fArrowsMenu = new BPopUpMenu("scrollArrows");
		BMessage* single = new BMessage(kMsgAppearanceArrows);
		single->AddBool("double", false);
		fArrowsMenu->AddItem(new BMenuItem(B_TRANSLATE("One at each end"),
			single));
		BMessage* both = new BMessage(kMsgAppearanceArrows);
		both->AddBool("double", true);
		fArrowsMenu->AddItem(new BMenuItem(B_TRANSLATE("Two at each end"),
			both));
		BMenuField* arrowsField = new BMenuField("scrollArrows", NULL,
			fArrowsMenu);

		fSubpixel = new BPrivate::WrappingCheckBox("subpixelText",
			B_TRANSLATE("Smooth text for LCD screens (subpixel)"),
			new BMessage(kMsgAppearanceSubpixel));

		// the "Windows" section: where Kasen's settings go (A-25)
		fWindows = new BGroupView("appearanceWindows", B_VERTICAL);
		BLayoutBuilder::Group<>(fWindows)
			.Add(BPrivate::labeled_flow("windowBordersRow", B_TRANSLATE(
				"Window borders:"), decorField))
			.Add(BPrivate::labeled_flow("scrollArrowsRow", B_TRANSLATE(
				"Scroll bar arrows:"), arrowsField));

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("appearance")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(section_heading("appearanceTextHeading", B_TRANSLATE(
				"Text")))
			.Add(BPrivate::labeled_flow("textSizeRow", B_TRANSLATE(
				"Text size:"), sizeField))
			.AddGroup(B_VERTICAL)
				.SetInsets(B_USE_DEFAULT_SPACING, 0, 0, 0)
				.Add(new BPrivate::WrappingNote("textSizeNote", B_TRANSLATE(
					"Window titles change at once; programs that are open "
					"show the new size when they start again.")))
			.End()
			.Add(fSubpixel)
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(section_heading("appearanceWindowsHeading", B_TRANSLATE(
				"Windows")))
			.Add(fWindows)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("appearance"), B_TRANSLATE(
					"Colours, fonts and more" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fSizeMenu->SetTargetForItems(this);
		fDecorMenu->SetTargetForItems(this);
		fArrowsMenu->SetTargetForItems(this);
		fSubpixel->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgAppearanceTextSize:
			{
				float size = message->GetFloat("size", 12);
				BMessage fonts;
				_ReadFonts(fonts);
				const char* kWhich[] = { "plain", "bold", "fixed" };
				for (size_t i = 0; i < B_COUNT_OF(kWhich); i++) {
					BString familyKey(kWhich[i]), styleKey(kWhich[i]);
					familyKey << " family";
					styleKey << " style";
					font_family family;
					font_style style;
					strlcpy(family, fonts.GetString(familyKey.String(), ""),
						sizeof(family));
					strlcpy(style, fonts.GetString(styleKey.String(), ""),
						sizeof(style));
					if (family[0] == '\0') {
						const BFont* font = i == 0 ? be_plain_font
							: i == 1 ? be_bold_font : be_fixed_font;
						font->GetFamilyAndStyle(&family, &style);
					}
					_set_system_font_(kWhich[i], family, style, size);
				}
				menu_info menu;
				if (get_menu_info(&menu) == B_OK)
					_set_system_font_("menu", menu.f_family, menu.f_style, size);
				printf("ControlPanel: text size %g\n", size);
				snooze(200000);
				_Show();
				break;
			}
			case kMsgAppearanceDecor:
			{
				DecorInfo* decor = fDecors.FindDecorator(
					message->GetString("decor", ""));
				status_t status = decor != NULL
					? fDecors.SetDecorator(decor) : B_ENTRY_NOT_FOUND;
				printf("ControlPanel: window borders %s: %s\n",
					message->GetString("decor", ""), strerror(status));
				_Show();
				break;
			}
			case kMsgAppearanceArrows:
			{
				scroll_bar_info info;
				get_scroll_bar_info(&info);
				info.double_arrows = message->GetBool("double", false);
				status_t status = set_scroll_bar_info(&info);
				printf("ControlPanel: double scroll arrows %d: %s\n",
					info.double_arrows, strerror(status));
				_Show();
				break;
			}
			case kMsgAppearanceSubpixel:
				set_subpixel_antialiasing(fSubpixel->Value() == B_CONTROL_ON);
				_Show();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	//! app_server's saved system fonts (DesktopSettings.cpp)
	static bool _ReadFonts(BMessage& fonts)
	{
		BPath path;
		BFile file;
		return find_directory(B_USER_SETTINGS_DIRECTORY, &path) == B_OK
			&& path.Append("system/app_server/fonts") == B_OK
			&& file.SetTo(path.Path(), B_READ_ONLY) == B_OK
			&& fonts.Unflatten(&file) == B_OK;
	}

	void _Show()
	{
		BMessage fonts;
		float size = be_plain_font->Size();
		if (_ReadFonts(fonts))
			size = fonts.GetFloat("plain size", size);
		for (int32 i = 0; i < fSizeMenu->CountItems(); i++) {
			BMenuItem* item = fSizeMenu->ItemAt(i);
			item->SetMarked(item->Message()->GetFloat("size", 0) == size);
		}

		DecorInfo* current = fDecors.CurrentDecorator();
		for (int32 i = 0; i < fDecorMenu->CountItems(); i++) {
			BMenuItem* item = fDecorMenu->ItemAt(i);
			item->SetMarked(current != NULL
				&& current->ShortcutName() == item->Message()->GetString(
					"decor", ""));
		}

		scroll_bar_info info;
		if (get_scroll_bar_info(&info) == B_OK)
			fArrowsMenu->ItemAt(info.double_arrows ? 1 : 0)->SetMarked(true);

		bool subpixel = false;
		get_subpixel_antialiasing(&subpixel);
		fSubpixel->SetValue(subpixel ? B_CONTROL_ON : B_CONTROL_OFF);
	}

	DecorInfoUtility			fDecors;
	BGroupView*					fWindows;
	BPopUpMenu*					fSizeMenu;
	BPopUpMenu*					fDecorMenu;
	BPopUpMenu*					fArrowsMenu;
	BPrivate::WrappingCheckBox*	fSubpixel;
};


/*!	Control Panel audit (relay A-25, Q-23 option A): the Backgrounds
	preferences' everyday settings for the desktop: the picture, how it
	is placed, the colour around it, and outlined icon labels. They apply
	to every workspace; a picture per workspace, Tracker folder
	backgrounds and a position in pixels stay in Backgrounds, behind the
	page's button. The page writes the same attribute Backgrounds writes
	(B_BACKGROUND_INFO on the Desktop folder, one entry for all
	workspaces) and asks Tracker to show it.
*/
class BackgroundsPage : public BGroupView {
public:
	BackgroundsPage()
		:
		BGroupView("backgrounds", B_VERTICAL),
		fPanel(NULL)
	{
		fPictureMenu = new BPopUpMenu("backgroundPicture");
		BMenuField* pictureField = new BMenuField("backgroundPicture", NULL,
			fPictureMenu);
		fChoose = new BButton("backgroundChoose",
			B_TRANSLATE("Choose a picture" B_UTF8_ELLIPSIS),
			new BMessage(kMsgBackgroundChoose));

		fPlacementMenu = new BPopUpMenu("backgroundPlacement");
		struct { const char* label; int32 mode; } kPlacements[] = {
			{ B_TRANSLATE("Fill the screen"), B_BACKGROUND_MODE_SCALED },
			{ B_TRANSLATE("Centred"), B_BACKGROUND_MODE_CENTERED },
			{ B_TRANSLATE("Tiled"), B_BACKGROUND_MODE_TILED },
			{ B_TRANSLATE("At a set position"),
				B_BACKGROUND_MODE_USE_ORIGIN },
		};
		for (size_t i = 0; i < B_COUNT_OF(kPlacements); i++) {
			BMessage* message = new BMessage(kMsgBackgroundPlacement);
			message->AddInt32("mode", kPlacements[i].mode);
			fPlacementMenu->AddItem(new BMenuItem(kPlacements[i].label,
				message));
		}
		BMenuField* placementField = new BMenuField("backgroundPlacement",
			NULL, fPlacementMenu);

		fColourMenu = new BPopUpMenu("backgroundColour");
		// literal colour: the desktop colours offered, not the page's own
		struct { const char* label; rgb_color colour; } kColours[] = {
			{ B_TRANSLATE("Blue (standard)"), { 51, 102, 152, 255 } },
			{ B_TRANSLATE("Dark blue"), { 24, 44, 76, 255 } },
			{ B_TRANSLATE("Teal"), { 32, 106, 112, 255 } },
			{ B_TRANSLATE("Green"), { 46, 104, 64, 255 } },
			{ B_TRANSLATE("Purple"), { 86, 60, 120, 255 } },
			{ B_TRANSLATE("Grey"), { 96, 96, 100, 255 } },
			{ B_TRANSLATE("Dark grey"), { 40, 40, 44, 255 } },
			{ B_TRANSLATE("Black"), { 0, 0, 0, 255 } },
		};
		for (size_t i = 0; i < B_COUNT_OF(kColours); i++) {
			BMessage* message = new BMessage(kMsgBackgroundColour);
			message->AddData("colour", B_RGB_COLOR_TYPE, &kColours[i].colour,
				sizeof(rgb_color));
			fColourMenu->AddItem(new BMenuItem(kColours[i].label, message));
		}
		fCustomColour = new BMenuItem(B_TRANSLATE("Your own colour"), NULL);
		fCustomColour->SetEnabled(false);
		fColourMenu->AddItem(fCustomColour);
		BMenuField* colourField = new BMenuField("backgroundColour", NULL,
			fColourMenu);

		fOutline = new BPrivate::WrappingCheckBox("backgroundOutline",
			B_TRANSLATE("Outline icon labels on the desktop"),
			new BMessage(kMsgBackgroundOutline));
		fNote = new BPrivate::WrappingNote("backgroundNote", "");

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("backgrounds")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("backgroundPictureRow", B_TRANSLATE(
				"Picture:"), pictureField))
			.AddGroup(B_HORIZONTAL)
				.Add(fChoose)
				.AddGlue()
			.End()
			.Add(BPrivate::labeled_flow("backgroundPlacementRow",
				B_TRANSLATE("Placement:"), placementField))
			.Add(BPrivate::labeled_flow("backgroundColourRow", B_TRANSLATE(
				"Colour:"), colourField))
			.Add(fOutline)
			.Add(fNote)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("backgrounds"), B_TRANSLATE(
					"A picture for each workspace and more" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual ~BackgroundsPage()
	{
		delete fPanel;
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fChoose->SetTarget(this);
		fPlacementMenu->SetTargetForItems(this);
		fColourMenu->SetTargetForItems(this);
		fOutline->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgBackgroundPicture:
				_Write(message->GetString("path", ""), -1, -1);
				break;
			case kMsgBackgroundChoose:
			{
				if (fPanel == NULL) {
					BMessenger target(this);
					fPanel = new BFilePanel(B_OPEN_PANEL, &target, NULL,
						B_FILE_NODE, false);
					BPath artwork;
					if (find_directory(B_SYSTEM_DATA_DIRECTORY, &artwork)
							== B_OK
						&& artwork.Append("artwork") == B_OK)
						fPanel->SetPanelDirectory(artwork.Path());
				}
				fPanel->Show();
				break;
			}
			case B_REFS_RECEIVED:
			{
				entry_ref ref;
				if (message->FindRef("refs", &ref) == B_OK) {
					BPath path(&ref);
					_Write(path.Path(), -1, -1);
				}
				break;
			}
			case kMsgBackgroundPlacement:
				_Write(NULL, message->GetInt32("mode", -1), -1);
				break;
			case kMsgBackgroundOutline:
				_Write(NULL, -1, fOutline->Value() == B_CONTROL_ON ? 1 : 0);
				break;
			case kMsgBackgroundColour:
			{
				const void* data;
				ssize_t size;
				if (message->FindData("colour", B_RGB_COLOR_TYPE, &data, &size)
						== B_OK && size == sizeof(rgb_color)) {
					rgb_color colour = *(const rgb_color*)data;
					BScreen screen;
					for (int32 i = 0; i < count_workspaces(); i++)
						screen.SetDesktopColor(colour, i, true);
					printf("ControlPanel: desktop colour %d,%d,%d\n",
						colour.red, colour.green, colour.blue);
				}
				_Show();
				break;
			}
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	static bool _DesktopNode(BNode& node)
	{
		BPath path;
		return find_directory(B_DESKTOP_DIRECTORY, &path) == B_OK
			&& node.SetTo(path.Path()) == B_OK;
	}

	//! Backgrounds' attribute on the Desktop folder (may be empty)
	static BMessage _Read()
	{
		BMessage info;
		BNode node;
		attr_info attrInfo;
		if (_DesktopNode(node)
			&& node.GetAttrInfo(B_BACKGROUND_INFO, &attrInfo) == B_OK
			&& attrInfo.size > 0) {
			char* buffer = new(std::nothrow) char[attrInfo.size];
			if (buffer != NULL
				&& node.ReadAttr(B_BACKGROUND_INFO, B_MESSAGE_TYPE, 0, buffer,
					attrInfo.size) == attrInfo.size)
				info.Unflatten(buffer, attrInfo.size);
			delete[] buffer;
		}
		return info;
	}

	/*!	Writes one entry for every workspace, keeping what is not given
		(NULL, -1) from the entry for the current workspace.
	*/
	void _Write(const char* picture, int32 mode, int32 outline)
	{
		BMessage old = _Read();
		int32 index = _CurrentEntry(old);
		BString path = picture != NULL ? BString(picture)
			: BString(old.GetString(B_BACKGROUND_IMAGE, index, ""));
		if (mode < 0) {
			mode = old.GetInt32(B_BACKGROUND_MODE, index,
				B_BACKGROUND_MODE_SCALED);
		}
		bool outlined = outline >= 0 ? outline == 1
			: old.GetBool(B_BACKGROUND_ERASE_TEXT, index, true);
		BPoint offset = old.GetPoint(B_BACKGROUND_ORIGIN, index,
			BPoint(0, 0));

		BMessage info;
		info.AddBool(B_BACKGROUND_ERASE_TEXT, outlined);
		info.AddString(B_BACKGROUND_IMAGE, path);
		info.AddInt32(B_BACKGROUND_WORKSPACES, (int32)B_ALL_WORKSPACES);
		info.AddPoint(B_BACKGROUND_ORIGIN, offset);
		info.AddInt32(B_BACKGROUND_MODE, mode);
		info.AddInt32("be:bgndimginfoset", 0);

		status_t status = B_ERROR;
		BNode node;
		ssize_t size = info.FlattenedSize();
		char* buffer = new(std::nothrow) char[size];
		if (buffer != NULL && _DesktopNode(node)
			&& info.Flatten(buffer, size) == B_OK) {
			ssize_t written = node.WriteAttr(B_BACKGROUND_INFO,
				B_MESSAGE_TYPE, 0, buffer, size);
			status = written == size ? B_OK
				: written < 0 ? (status_t)written : B_IO_ERROR;
		}
		delete[] buffer;
		BMessenger("application/x-vnd.Be-TRAK").SendMessage(
			B_RESTORE_BACKGROUND_IMAGE);
		printf("ControlPanel: desktop background \"%s\", mode %d, outline "
			"%d: %s\n", path.String(), (int)mode, outlined, strerror(status));
		_Show();
	}

	//! The entry that covers the current workspace, or 0
	static int32 _CurrentEntry(const BMessage& info)
	{
		uint32 bit = 1UL << current_workspace();
		int32 workspaces;
		for (int32 i = 0; info.FindInt32(B_BACKGROUND_WORKSPACES, i,
				&workspaces) == B_OK; i++) {
			if (((uint32)workspaces & bit) != 0)
				return i;
		}
		return 0;
	}

	static bool _IsPicture(const BEntry& entry)
	{
		BNode node(&entry);
		BNodeInfo nodeInfo(&node);
		char type[B_MIME_TYPE_LENGTH];
		if (nodeInfo.GetType(type) == B_OK)
			return strncmp(type, "image/", 6) == 0;
		BString name(entry.Name());
		name.ToLower();
		return name.EndsWith(".png") || name.EndsWith(".jpg")
			|| name.EndsWith(".jpeg") || name.EndsWith(".gif")
			|| name.EndsWith(".bmp") || name.EndsWith(".webp");
	}

	void _AddPicture(const char* path, const char* current)
	{
		BMessage* message = new BMessage(kMsgBackgroundPicture);
		message->AddString("path", path);
		BString label(BPath(path).Leaf());
		int32 dot = label.FindLast('.');
		if (dot > 0)
			label.Truncate(dot);
		BMenuItem* item = new BMenuItem(label, message);
		item->SetTarget(this);
		item->SetMarked(strcmp(path, current) == 0);
		fPictureMenu->AddItem(item);
	}

	void _Show()
	{
		BMessage info = _Read();
		int32 index = _CurrentEntry(info);
		BString current = info.GetString(B_BACKGROUND_IMAGE, index, "");

		// pictures: none, the system's and the user's artwork, and the
		// current one wherever it is
		fPictureMenu->RemoveItems(0, fPictureMenu->CountItems(), true);
		BMessage* none = new BMessage(kMsgBackgroundPicture);
		none->AddString("path", "");
		BMenuItem* noneItem = new BMenuItem(B_TRANSLATE("None, only the "
			"colour"), none);
		noneItem->SetTarget(this);
		noneItem->SetMarked(current.IsEmpty());
		fPictureMenu->AddItem(noneItem);
		bool listed = current.IsEmpty();
		const directory_which kFolders[] = { B_SYSTEM_DATA_DIRECTORY,
			B_SYSTEM_NONPACKAGED_DATA_DIRECTORY, B_USER_DATA_DIRECTORY,
			B_USER_NONPACKAGED_DATA_DIRECTORY };
		std::vector<std::string> paths;
		for (size_t i = 0; i < B_COUNT_OF(kFolders); i++) {
			BPath folder;
			if (find_directory(kFolders[i], &folder) != B_OK
				|| folder.Append("artwork") != B_OK)
				continue;
			BDirectory directory(folder.Path());
			BEntry entry;
			while (directory.GetNextEntry(&entry, true) == B_OK) {
				BPath path(&entry);
				if (entry.IsFile() && _IsPicture(entry)
					&& std::find(paths.begin(), paths.end(),
						std::string(path.Path())) == paths.end())
					paths.push_back(path.Path());
			}
		}
		std::sort(paths.begin(), paths.end());
		for (size_t i = 0; i < paths.size(); i++) {
			_AddPicture(paths[i].c_str(), current.String());
			listed |= current == paths[i].c_str();
		}
		if (!listed)
			_AddPicture(current.String(), current.String());

		int32 mode = info.GetInt32(B_BACKGROUND_MODE, index,
			B_BACKGROUND_MODE_SCALED);
		for (int32 i = 0; i < fPlacementMenu->CountItems(); i++) {
			BMenuItem* item = fPlacementMenu->ItemAt(i);
			item->SetMarked(item->Message()->GetInt32("mode", -1) == mode);
		}
		fPlacementMenu->SetEnabled(!current.IsEmpty());

		rgb_color colour = BScreen().DesktopColor();
		bool preset = false;
		for (int32 i = 0; i < fColourMenu->CountItems(); i++) {
			BMenuItem* item = fColourMenu->ItemAt(i);
			const void* data;
			ssize_t size;
			bool match = item->Message() != NULL
				&& item->Message()->FindData("colour", B_RGB_COLOR_TYPE,
					&data, &size) == B_OK
				&& ((const rgb_color*)data)->red == colour.red
				&& ((const rgb_color*)data)->green == colour.green
				&& ((const rgb_color*)data)->blue == colour.blue;
			item->SetMarked(match);
			preset |= match;
		}
		fCustomColour->SetMarked(!preset);

		fOutline->SetValue(info.GetBool(B_BACKGROUND_ERASE_TEXT, index, true)
			? B_CONTROL_ON : B_CONTROL_OFF);

		int32 entries = 0;
		int32 workspaces;
		while (info.FindInt32(B_BACKGROUND_WORKSPACES, entries, &workspaces)
				== B_OK)
			entries++;
		fNote->SetText(entries > 1 ? B_TRANSLATE("Your workspaces have "
			"different backgrounds. A change here gives every workspace this "
			"one.") : B_TRANSLATE("These apply to every workspace."));
	}

	BPopUpMenu*					fPictureMenu;
	BButton*					fChoose;
	BPopUpMenu*					fPlacementMenu;
	BPopUpMenu*					fColourMenu;
	BMenuItem*					fCustomColour;
	BPrivate::WrappingCheckBox*	fOutline;
	BPrivate::WrappingNote*		fNote;
	BFilePanel*					fPanel;
};


/*!	Control Panel audit (relay A-25, Q-23 option A): the ScreenSaver
	preferences' everyday settings: when the screen saver starts (or
	never) and which one runs. It shares ScreenSaver_settings with the
	Power and screen off page (PowerPage's file helpers): the time the
	screen turns off stays where it was when the start time changes, and
	the saver still starts no later than the screen turns off, as
	ScreenSaver's sliders keep it. A password, screen corners and each
	saver's own options stay in ScreenSaver, behind the page's button.
*/
class ScreenSaverPage : public BGroupView {
public:
	ScreenSaverPage()
		:
		BGroupView("screensaver", B_VERTICAL)
	{
		fStartMenu = new BPopUpMenu("saverStart");
		static const int32 kMinutes[] = { 0, 1, 2, 5, 10, 15, 20, 30, 60 };
		for (size_t i = 0; i < B_COUNT_OF(kMinutes); i++) {
			BMessage* message = new BMessage(kMsgSaverStart);
			message->AddInt32("minutes", kMinutes[i]);
			BString label;
			if (kMinutes[i] == 0)
				label = B_TRANSLATE("Never");
			else if (kMinutes[i] == 1)
				label = B_TRANSLATE("After 1 minute");
			else {
				label.SetToFormat(B_TRANSLATE("After %d minutes"),
					(int)kMinutes[i]);
			}
			fStartMenu->AddItem(new BMenuItem(label, message));
		}
		BMenuField* startField = new BMenuField("saverStart", NULL,
			fStartMenu);

		fModuleMenu = new BPopUpMenu("saverModule");
		fModuleField = new BMenuField("saverModule", NULL, fModuleMenu);
		fNote = new BPrivate::WrappingNote("saverNote", "");

		BMessage* power = new BMessage(kMsgShowPage);
		power->AddString("id", "power");
		BButton* powerButton = new BButton("goToPower", B_TRANSLATE(
			"Power and screen off"), power);

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("screensaver")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("saverStartRow", B_TRANSLATE(
				"Start the screen saver:"), startField))
			.Add(BPrivate::labeled_flow("saverModuleRow", B_TRANSLATE(
				"Screen saver:"), fModuleField))
			.Add(fNote)
			.AddGroup(B_HORIZONTAL)
				.Add(powerButton)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("screensaver"), B_TRANSLATE(
					"Password, corners and more"
					B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fStartMenu->SetTargetForItems(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSaverStart:
			{
				int32 minutes = message->GetInt32("minutes", 0);
				BMessage settings;
				saver_settings_load(settings);
				int32 flags = settings.GetInt32("timeflags",
					kSaverDefaultFlags);
				int32 fade = settings.GetInt32("timefade", kSaverDefaultFade);
				int32 offAfter = settings.GetInt32("timeoff",
					kSaverDefaultOff);
				if (minutes == 0)
					flags &= ~kSaverEnableFlag;
				else {
					flags |= kSaverEnableFlag;
					int32 newFade = minutes * 60;
					if ((flags & kSaverDpmsMask) != 0) {
						// keep the moment the screen turns off; the saver
						// starts no later than that
						int32 off = fade + offAfter;
						if (newFade > off)
							off = newFade;
						saver_settings_set(settings, "timeoff", off - newFade);
						saver_settings_set(settings, "timesuspend",
							off - newFade);
						saver_settings_set(settings, "timestandby",
							off - newFade);
					}
					saver_settings_set(settings, "timefade", newFade);
				}
				saver_settings_set(settings, "timeflags", flags);
				saver_settings_save(settings);
				printf("ControlPanel: screen saver %s\n", minutes == 0
					? "never" : BString().SetToFormat("after %d min",
						(int)minutes).String());
				_Show();
				break;
			}
			case kMsgSaverModule:
			{
				BMessage settings;
				saver_settings_load(settings);
				const char* name = message->GetString("module", "");
				if (settings.ReplaceString("modulename", name) != B_OK)
					settings.AddString("modulename", name);
				saver_settings_save(settings);
				printf("ControlPanel: screen saver module \"%s\"\n", name);
				_Show();
				break;
			}
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	void _Show()
	{
		BMessage settings;
		saver_settings_load(settings);
		int32 flags = settings.GetInt32("timeflags", kSaverDefaultFlags);
		int32 minutes = (flags & kSaverEnableFlag) == 0 ? 0
			: (settings.GetInt32("timefade", kSaverDefaultFade) + 59) / 60;
		BMenuItem* match = NULL;
		for (int32 i = 0; i < fStartMenu->CountItems(); i++) {
			BMenuItem* item = fStartMenu->ItemAt(i);
			if (item->Message() != NULL
				&& item->Message()->GetInt32("minutes", -1) == minutes)
				match = item;
		}
		if (match == NULL) {
			// a time set in ScreenSaver: shown as it is
			BMessage* message = new BMessage(kMsgSaverStart);
			message->AddInt32("minutes", minutes);
			match = new BMenuItem(BString().SetToFormat(B_TRANSLATE(
				"After %d minutes"), (int)minutes), message);
			match->SetTarget(this);
			fStartMenu->AddItem(match);
		}
		match->SetMarked(true);

		// the savers: "Blackness" and the add-ons, as ScreenSaver lists them
		BString current = settings.GetString("modulename", "");
		fModuleMenu->RemoveItems(0, fModuleMenu->CountItems(), true);
		BMessage* blank = new BMessage(kMsgSaverModule);
		blank->AddString("module", "");
		BMenuItem* blankItem = new BMenuItem(B_TRANSLATE("Blackness"), blank);
		blankItem->SetTarget(this);
		blankItem->SetMarked(current.IsEmpty());
		fModuleMenu->AddItem(blankItem);
		const directory_which kFolders[] = {
			B_USER_NONPACKAGED_ADDONS_DIRECTORY, B_USER_ADDONS_DIRECTORY,
			B_SYSTEM_NONPACKAGED_ADDONS_DIRECTORY, B_SYSTEM_ADDONS_DIRECTORY };
		std::vector<std::string> names;
		for (size_t i = 0; i < B_COUNT_OF(kFolders); i++) {
			BPath folder;
			if (find_directory(kFolders[i], &folder) != B_OK
				|| folder.Append("Screen Savers") != B_OK)
				continue;
			BDirectory directory(folder.Path());
			BEntry entry;
			while (directory.GetNextEntry(&entry, true) == B_OK) {
				if (entry.IsFile() && std::find(names.begin(), names.end(),
						std::string(entry.Name())) == names.end())
					names.push_back(entry.Name());
			}
		}
		std::sort(names.begin(), names.end());
		for (size_t i = 0; i < names.size(); i++) {
			BMessage* message = new BMessage(kMsgSaverModule);
			message->AddString("module", names[i].c_str());
			BMenuItem* item = new BMenuItem(names[i].c_str(), message);
			item->SetTarget(this);
			item->SetMarked(current == names[i].c_str());
			fModuleMenu->AddItem(item);
		}
		fModuleField->SetEnabled(minutes != 0);

		fNote->SetText(minutes == 0 ? B_TRANSLATE("With no screen saver, the "
			"screen is not turned off either: that needs the screen saver "
			"on.") : B_TRANSLATE("The time the screen turns off is set on "
			"\"Power and screen off\"."));
	}

	BPopUpMenu*					fStartMenu;
	BPopUpMenu*					fModuleMenu;
	BMenuField*					fModuleField;
	BPrivate::WrappingNote*		fNote;
};


/*!	Relay A-25: the Locale page. The language Renga's programs use (the
	first of the preferred languages; the rest of the list stays as it is),
	the region whose formats dates, times, numbers and money use, the
	24-hour clock, and translated program and folder names. The full list
	of fallback languages and the month and day names stay in Locale.
*/
class LocalePage : public BGroupView {
public:
	LocalePage()
		:
		BGroupView("locale", B_VERTICAL)
	{
		fLanguageMenu = new BPopUpMenu("localeLanguage");
		BMenuField* languageField = new BMenuField("localeLanguage", NULL,
			fLanguageMenu);
		BPrivate::WrappingNote* languageNote = new BPrivate::WrappingNote(
			"localeLanguageNote", B_TRANSLATE("Programs started from now on "
				"use it; programs already running keep their language."));

		fFormatsMenu = new BPopUpMenu("localeFormats");
		BMenuField* formatsField = new BMenuField("localeFormats", NULL,
			fFormatsMenu);
		fOtherMenu = new BMenu(B_TRANSLATE("Other languages"));
		_BuildOtherRegions();
		fFormatsMenu->AddSeparatorItem();
		fFormatsMenu->AddItem(fOtherMenu);

		fClock = new BPrivate::WrappingCheckBox("localeClock",
			B_TRANSLATE("Use the 24-hour clock"),
			new BMessage(kMsgLocaleClock));
		fExamples = new BPrivate::WrappingNote("localeExamples", "");

		fNames = new BPrivate::WrappingCheckBox("localeNames",
			B_TRANSLATE("Show program and folder names in my language"),
			new BMessage(kMsgLocaleNames));
		BPrivate::WrappingNote* namesNote = new BPrivate::WrappingNote(
			"localeNamesNote", B_TRANSLATE("The Deskbar and Tracker show the "
				"change the next time they start."));

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("locale")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(BPrivate::labeled_flow("localeLanguageRow", B_TRANSLATE(
				"Language:"), languageField))
			.Add(languageNote)
			.Add(BPrivate::labeled_flow("localeFormatsRow", B_TRANSLATE(
				"Formats:"), formatsField))
			.Add(fClock)
			.Add(fExamples)
			.Add(fNames)
			.Add(namesNote)
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("locale"), B_TRANSLATE(
					"More languages and formats" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fClock->SetTarget(this);
		fNames->SetTarget(this);
		_SetTargets(fOtherMenu);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgLocaleLanguage:
			{
				const char* code = message->GetString("code", NULL);
				if (code == NULL)
					break;
				BMessage old;
				BLocaleRoster::Default()->GetPreferredLanguages(&old);
				BMessage languages;
				languages.AddString("language", code);
				const char* other;
				for (int32 i = 0; old.FindString("language", i, &other)
						== B_OK; i++) {
					if (strcmp(other, code) != 0)
						languages.AddString("language", other);
				}
				BPrivate::MutableLocaleRoster::Default()
					->SetPreferredLanguages(&languages);
				printf("ControlPanel: language \"%s\"\n", code);
				_Show();
				break;
			}
			case kMsgLocaleFormats:
			{
				const char* id = message->GetString("id", NULL);
				if (id == NULL)
					break;
				BFormattingConventions conventions(id);
				BPrivate::MutableLocaleRoster::Default()
					->SetDefaultFormattingConventions(conventions);
				printf("ControlPanel: formats \"%s\"\n", id);
				_Show();
				break;
			}
			case kMsgLocaleClock:
			{
				BFormattingConventions conventions;
				BLocale::Default()->GetFormattingConventions(&conventions);
				conventions.SetExplicitUse24HourClock(
					fClock->Value() == B_CONTROL_ON);
				BPrivate::MutableLocaleRoster::Default()
					->SetDefaultFormattingConventions(conventions);
				_Show();
				break;
			}
			case kMsgLocaleNames:
				BPrivate::MutableLocaleRoster::Default()
					->SetFilesystemTranslationPreferred(
						fNames->Value() == B_CONTROL_ON);
				_Show();
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	//! A language's name in its own words, or in the current language
	//! where the font has no glyphs for them.
	static BString _LanguageName(const char* code)
	{
		BLanguage language(code);
		BString name;
		language.GetNativeName(name);
		int32 length = name.CountChars();
		if (length > 0) {
			bool* hasGlyphs = new bool[length];
			be_plain_font->GetHasGlyphs(name.String(), length, hasGlyphs);
			for (int32 i = 0; i < length; i++) {
				if (!hasGlyphs[i]) {
					language.GetName(name);
					break;
				}
			}
			delete[] hasGlyphs;
		}
		if (name.IsEmpty())
			name = code;
		return name;
	}

	static BMenuItem* _RegionItem(const char* id)
	{
		BFormattingConventions conventions(id);
		BString name;
		conventions.GetName(name);
		if (name.IsEmpty())
			name = id;
		BMessage* message = new BMessage(kMsgLocaleFormats);
		message->AddString("id", id);
		return new BMenuItem(name, message);
	}

	//! "Other languages": a submenu for each language, with its regions,
	//! as Locale's "Formatting" list has them. Built once.
	void _BuildOtherRegions()
	{
		BMessage available;
		BLocaleRoster::Default()->GetAvailableLanguages(&available);
		std::map<std::string, BMenu*> byLanguage;
		const char* id;
		for (int32 i = 0; available.FindString("language", i, &id) == B_OK;
				i++) {
			BFormattingConventions conventions(id);
			if (conventions.LanguageCode() == NULL)
				continue;
			std::string language = conventions.LanguageCode();
			if (language.empty())
				continue;
			BMenu*& submenu = byLanguage[language];
			if (submenu == NULL) {
				BLanguage lang(language.c_str());
				BString name;
				lang.GetName(name);
				submenu = new BMenu(name.IsEmpty() ? language.c_str()
					: name.String());
			}
			submenu->AddItem(_RegionItem(id));
		}
		std::vector<BMenu*> menus;
		for (std::map<std::string, BMenu*>::iterator it = byLanguage.begin();
				it != byLanguage.end(); ++it) {
			_SortItems(it->second);
			menus.push_back(it->second);
		}
		std::sort(menus.begin(), menus.end(), [](BMenu* a, BMenu* b) {
			return strcasecmp(a->Name(), b->Name()) < 0; });
		for (size_t i = 0; i < menus.size(); i++)
			fOtherMenu->AddItem(menus[i]);
	}

	static void _SortItems(BMenu* menu)
	{
		menu->SortItems([](const BMenuItem* a, const BMenuItem* b) {
			return strcasecmp(a->Label(), b->Label()); });
	}

	void _SetTargets(BMenu* menu)
	{
		for (int32 i = 0; i < menu->CountItems(); i++) {
			BMenuItem* item = menu->ItemAt(i);
			item->SetMarked(false);
			if (item->Submenu() != NULL)
				_SetTargets(item->Submenu());
			else
				item->SetTarget(this);
		}
	}

	void _Show()
	{
		BLocaleRoster::Default()->Refresh();

		// the language: English and the languages Renga is translated
		// into (the system's own catalogs), and the current one
		BMessage preferred;
		BLocaleRoster::Default()->GetPreferredLanguages(&preferred);
		BString current = preferred.GetString("language", "en");
		BMessage catalogs;
		BLocaleRoster::Default()->GetAvailableCatalogs(&catalogs,
			"x-vnd.Haiku-libbe");
		std::vector<std::string> codes;
		codes.push_back("en");
		codes.push_back(current.String());
		const char* code;
		for (int32 i = 0; catalogs.FindString("language", i, &code) == B_OK;
				i++)
			codes.push_back(code);
		std::sort(codes.begin(), codes.end());
		codes.erase(std::unique(codes.begin(), codes.end()), codes.end());
		fLanguageMenu->RemoveItems(0, fLanguageMenu->CountItems(), true);
		for (size_t i = 0; i < codes.size(); i++) {
			BMessage* message = new BMessage(kMsgLocaleLanguage);
			message->AddString("code", codes[i].c_str());
			BMenuItem* item = new BMenuItem(
				_LanguageName(codes[i].c_str()), message);
			item->SetTarget(this);
			item->SetMarked(current == codes[i].c_str());
			fLanguageMenu->AddItem(item);
		}
		_SortItems(fLanguageMenu);

		// the formats: the regions of the language, and the current one,
		// before "Other languages"
		BFormattingConventions conventions;
		BLocale::Default()->GetFormattingConventions(&conventions);
		BString currentId = conventions.ID();
		BString language = BLanguage(current.String()).Code();
		while (fFormatsMenu->CountItems() > 0
			&& fFormatsMenu->ItemAt(0)->Submenu() == NULL
			&& dynamic_cast<BSeparatorItem*>(fFormatsMenu->ItemAt(0)) == NULL)
			delete fFormatsMenu->RemoveItem((int32)0);
		_SetTargets(fOtherMenu);
		BMessage available;
		BLocaleRoster::Default()->GetAvailableLanguages(&available);
		std::vector<BMenuItem*> regions;
		bool haveCurrent = false;
		const char* id;
		for (int32 i = 0; available.FindString("language", i, &id) == B_OK;
				i++) {
			BFormattingConventions candidate(id);
			const char* candidateLanguage = candidate.LanguageCode();
			if ((candidateLanguage == NULL || language != candidateLanguage)
				&& currentId != id)
				continue;
			BMenuItem* item = _RegionItem(id);
			item->SetTarget(this);
			if (currentId == id) {
				item->SetMarked(true);
				haveCurrent = true;
			}
			regions.push_back(item);
		}
		if (!haveCurrent) {
			BMenuItem* item = _RegionItem(currentId.String());
			item->SetTarget(this);
			item->SetMarked(true);
			regions.push_back(item);
		}
		std::sort(regions.begin(), regions.end(),
			[](BMenuItem* a, BMenuItem* b) {
				return strcasecmp(a->Label(), b->Label()) < 0; });
		for (size_t i = 0; i < regions.size(); i++)
			fFormatsMenu->AddItem(regions[i], i);

		fClock->SetValue(conventions.Use24HourClock()
			? B_CONTROL_ON : B_CONTROL_OFF);
		fNames->SetValue(BLocaleRoster::Default()
			->IsFilesystemTranslationPreferred()
			? B_CONTROL_ON : B_CONTROL_OFF);

		// examples, in the formats chosen
		time_t now = time(NULL);
		BString date, clock, number, money;
		BDateFormat().Format(date, now, B_LONG_DATE_FORMAT);
		BTimeFormat().Format(clock, now, B_SHORT_TIME_FORMAT);
		BNumberFormat numberFormat;
		numberFormat.Format(number, 1234.56);
		numberFormat.FormatMonetary(money, 1234.56);
		BString examples(B_TRANSLATE("Examples: %date%, %time%; %number%; "
			"%money%"));
		examples.ReplaceFirst("%date%", date);
		examples.ReplaceFirst("%time%", clock);
		examples.ReplaceFirst("%number%", number);
		examples.ReplaceFirst("%money%", money);
		fExamples->SetText(examples);
	}

	BPopUpMenu*					fLanguageMenu;
	BPopUpMenu*					fFormatsMenu;
	BMenu*						fOtherMenu;
	BPrivate::WrappingCheckBox*	fClock;
	BPrivate::WrappingNote*		fExamples;
	BPrivate::WrappingCheckBox*	fNames;
};


/*!	Relay A-25: the System sounds page. Whether events play sounds at
	all, and the sound of each event (BMediaFiles' B_SOUNDS, as Sounds
	sets them), with a button to hear it.

	Turning the sounds off keeps a copy of each event's sound
	(~/config/settings/Renga/event_sounds) and sets every event to none;
	the media add-on server plays nothing for an event without a sound.
	Turning them on puts the copies back on the events that still have
	none. (The gain BMediaFiles keeps for an event is not used when the
	sound plays, so it cannot mute them.)
*/
class SoundsPage : public BGroupView {
public:
	SoundsPage()
		:
		BGroupView("sounds", B_VERTICAL),
		fPanel(NULL)
	{
		fOn = new BPrivate::WrappingCheckBox("soundsOn",
			B_TRANSLATE("Play sounds for events"), new BMessage(kMsgSoundsOn));
		fNote = new BPrivate::WrappingNote("soundsNote", "");

		fEventMenu = new BPopUpMenu("soundsEvent");
		BMenuField* eventField = new BMenuField("soundsEvent", NULL,
			fEventMenu);
		fFileMenu = new BPopUpMenu("soundsFile");
		fFileField = new BMenuField("soundsFile", NULL, fFileMenu);
		fPlay = new BButton("soundsPlay", B_TRANSLATE("Play"),
			new BMessage(kMsgSoundsPlay));

		BMessage* audio = new BMessage(kMsgShowPage);
		audio->AddString("id", "audio");
		BButton* audioButton = new BButton("goToAudio", B_TRANSLATE(
			"Audio"), audio);

		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(find_page("sounds")))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fOn)
			.Add(fNote)
			.Add(BPrivate::labeled_flow("soundsEventRow", B_TRANSLATE(
				"Event:"), eventField))
			.Add(BPrivate::labeled_flow("soundsFileRow", B_TRANSLATE(
				"Sound:"), fFileField))
			.AddGroup(B_HORIZONTAL)
				.Add(fPlay)
				.Add(audioButton)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(legacy_button(find_page("sounds"), B_TRANSLATE(
					"All events in a list" B_UTF8_ELLIPSIS)))
				.AddGlue()
			.End()
			.AddGlue();
	}

	virtual ~SoundsPage()
	{
		delete fPanel;
	}

	virtual void AttachedToWindow()
	{
		BGroupView::AttachedToWindow();
		fOn->SetTarget(this);
		fPlay->SetTarget(this);
		_Show();
	}

	virtual void MessageReceived(BMessage* message)
	{
		switch (message->what) {
			case kMsgSoundsOn:
				if (fOn->Value() == B_CONTROL_ON)
					_TurnOn();
				else
					_TurnOff();
				_Show();
				break;
			case kMsgSoundsEvent:
				fEvent = message->GetString("event", "");
				_Show();
				break;
			case kMsgSoundsFile:
				_SetSound(fEvent, message->GetString("path", ""));
				_Show();
				break;
			case kMsgSoundsChoose:
			{
				if (fPanel == NULL) {
					BMessenger target(this);
					fPanel = new BFilePanel(B_OPEN_PANEL, &target, NULL,
						B_FILE_NODE, false);
					BPath sounds;
					if (find_directory(B_SYSTEM_SOUNDS_DIRECTORY, &sounds)
							== B_OK)
						fPanel->SetPanelDirectory(sounds.Path());
				}
				fPanel->Show();
				break;
			}
			case B_REFS_RECEIVED:
			{
				entry_ref ref;
				if (message->FindRef("refs", &ref) == B_OK) {
					_SetSound(fEvent, BPath(&ref).Path());
					_Show();
				}
				break;
			}
			case kMsgSoundsPlay:
				system_beep(fEvent.String());
				break;
			default:
				BGroupView::MessageReceived(message);
		}
	}

private:
	//! The events and their sounds' paths ("" for none).
	static void _Events(std::vector<std::pair<BString, BString> >& events)
	{
		BMediaFiles files;
		files.RewindRefs(BMediaFiles::B_SOUNDS);
		BString name;
		entry_ref ref;
		while (files.GetNextRef(&name, &ref) == B_OK) {
			BPath path(&ref);
			events.push_back(std::make_pair(name,
				BString(path.InitCheck() == B_OK ? path.Path() : "")));
		}
		std::sort(events.begin(), events.end(),
			[](const std::pair<BString, BString>& a,
				const std::pair<BString, BString>& b) {
				return a.first.ICompare(b.first) < 0; });
	}

	static void _SetSound(const char* event, const char* path)
	{
		if (event == NULL || event[0] == '\0')
			return;
		entry_ref ref;
		if (path != NULL && path[0] != '\0')
			get_ref_for_path(path, &ref);
		BMediaFiles().SetRefFor(BMediaFiles::B_SOUNDS, event, ref);
		printf("ControlPanel: sound for \"%s\": \"%s\"\n", event,
			path != NULL ? path : "");
	}

	static bool _SavedPath(BPath& path)
	{
		if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) != B_OK
			|| path.Append("Renga") != B_OK)
			return false;
		create_directory(path.Path(), 0755);
		return path.Append("event_sounds") == B_OK;
	}

	void _TurnOff()
	{
		std::vector<std::pair<BString, BString> > events;
		_Events(events);
		BMessage saved;
		for (size_t i = 0; i < events.size(); i++) {
			if (events[i].second.IsEmpty())
				continue;
			saved.AddString("event", events[i].first);
			saved.AddString("path", events[i].second);
		}
		BPath path;
		if (!saved.IsEmpty() && _SavedPath(path)) {
			BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE
				| B_ERASE_FILE);
			saved.Flatten(&file);
		}
		for (size_t i = 0; i < events.size(); i++) {
			if (!events[i].second.IsEmpty())
				_SetSound(events[i].first, "");
		}
	}

	void _TurnOn()
	{
		BPath path;
		BMessage saved;
		if (_SavedPath(path)) {
			BFile file(path.Path(), B_READ_ONLY);
			saved.Unflatten(&file);
		}
		std::vector<std::pair<BString, BString> > events;
		_Events(events);
		const char* event;
		for (int32 i = 0; saved.FindString("event", i, &event) == B_OK;
				i++) {
			const char* sound = saved.GetString("path", i, "");
			BEntry entry(sound);
			if (!entry.Exists())
				continue;
			for (size_t j = 0; j < events.size(); j++) {
				if (events[j].first == event && events[j].second.IsEmpty())
					_SetSound(event, sound);
			}
		}
	}

	void _Show()
	{
		std::vector<std::pair<BString, BString> > events;
		_Events(events);
		bool any = false;
		BString current;
		bool found = false;
		for (size_t i = 0; i < events.size(); i++) {
			if (!events[i].second.IsEmpty())
				any = true;
			if (events[i].first == fEvent) {
				current = events[i].second;
				found = true;
			}
		}
		if (!found && !events.empty()) {
			// the first time: the plain beep, or the first event
			fEvent = events[0].first;
			current = events[0].second;
			for (size_t i = 0; i < events.size(); i++) {
				if (events[i].first == "Beep") {
					fEvent = events[i].first;
					current = events[i].second;
				}
			}
		}
		// with no sound anywhere and none kept, there is nothing to turn
		// on: the switch waits for a sound to be chosen below
		BMessage saved;
		BPath savedPath;
		if (!any && _SavedPath(savedPath)) {
			BFile file(savedPath.Path(), B_READ_ONLY);
			saved.Unflatten(&file);
		}
		bool kept = saved.HasString("event");
		fOn->SetValue(any ? B_CONTROL_ON : B_CONTROL_OFF);
		fOn->SetEnabled(any || kept);
		if (any) {
			fNote->SetText(B_TRANSLATE("Alerts, start-up and other events "
				"play the sounds chosen below; how loud is set on Audio."));
		} else if (kept) {
			fNote->SetText(B_TRANSLATE("No event plays a sound. Turning "
				"sounds on gives the events back the sounds they had."));
		} else {
			fNote->SetText(B_TRANSLATE("No event has a sound yet: choose "
				"one for an event below."));
		}

		fEventMenu->RemoveItems(0, fEventMenu->CountItems(), true);
		for (size_t i = 0; i < events.size(); i++) {
			BMessage* message = new BMessage(kMsgSoundsEvent);
			message->AddString("event", events[i].first);
			BMenuItem* item = new BMenuItem(events[i].first, message);
			item->SetTarget(this);
			item->SetMarked(events[i].first == fEvent);
			fEventMenu->AddItem(item);
		}

		// the sounds: none, the sound folders' files, the current one
		fFileMenu->RemoveItems(0, fFileMenu->CountItems(), true);
		std::vector<std::pair<BString, BString> > sounds;
		const directory_which kFolders[] = {
			B_USER_NONPACKAGED_SOUNDS_DIRECTORY, B_USER_SOUNDS_DIRECTORY,
			B_SYSTEM_NONPACKAGED_SOUNDS_DIRECTORY, B_SYSTEM_SOUNDS_DIRECTORY };
		for (size_t i = 0; i < B_COUNT_OF(kFolders); i++) {
			BPath folder;
			if (find_directory(kFolders[i], &folder) != B_OK)
				continue;
			BDirectory directory(folder.Path());
			BEntry entry;
			while (directory.GetNextEntry(&entry, true) == B_OK) {
				if (!entry.IsFile())
					continue;
				BPath file;
				entry.GetPath(&file);
				bool known = false;
				for (size_t j = 0; j < sounds.size(); j++)
					known |= sounds[j].first == file.Leaf();
				if (!known)
					sounds.push_back(std::make_pair(BString(file.Leaf()),
						BString(file.Path())));
			}
		}
		std::sort(sounds.begin(), sounds.end(),
			[](const std::pair<BString, BString>& a,
				const std::pair<BString, BString>& b) {
				return a.first.ICompare(b.first) < 0; });
		bool currentListed = current.IsEmpty();
		for (size_t i = 0; i < sounds.size(); i++)
			currentListed |= sounds[i].second == current;
		if (!currentListed)
			sounds.insert(sounds.begin(), std::make_pair(
				BString(BPath(current.String()).Leaf()), current));

		BMessage* none = new BMessage(kMsgSoundsFile);
		none->AddString("path", "");
		BMenuItem* noneItem = new BMenuItem(B_TRANSLATE("None"), none);
		noneItem->SetTarget(this);
		noneItem->SetMarked(current.IsEmpty());
		fFileMenu->AddItem(noneItem);
		for (size_t i = 0; i < sounds.size(); i++) {
			BMessage* message = new BMessage(kMsgSoundsFile);
			message->AddString("path", sounds[i].second);
			BMenuItem* item = new BMenuItem(sounds[i].first, message);
			item->SetTarget(this);
			item->SetMarked(sounds[i].second == current);
			fFileMenu->AddItem(item);
		}
		fFileMenu->AddSeparatorItem();
		BMenuItem* other = new BMenuItem(B_TRANSLATE("Other sound file"
			B_UTF8_ELLIPSIS), new BMessage(kMsgSoundsChoose));
		other->SetTarget(this);
		fFileMenu->AddItem(other);
		fFileField->SetEnabled(!events.empty());
		fPlay->SetEnabled(!current.IsEmpty());
	}

	BPrivate::WrappingCheckBox*	fOn;
	BPrivate::WrappingNote*		fNote;
	BPopUpMenu*					fEventMenu;
	BPopUpMenu*					fFileMenu;
	BMenuField*					fFileField;
	BButton*					fPlay;
	BFilePanel*					fPanel;
	BString						fEvent;
};


/*!	Control Panel audit piece 7 (decision 6): a page that fully replaces a
	preference app, which then opens the page when started plainly, offers
	the app itself; it is started with "--legacy".
*/
static BButton*
legacy_button(const PageInfo* page, const char* label)
{
	BMessage* open = new BMessage(kMsgOpenPreference);
	open->AddString("id", page->id);
	open->AddString("target", page->program);
	open->AddBool("legacy", true);
	// one name per page ("openLegacy_audio"): FindView() takes the first
	BString name("openLegacy_");
	name << page->id;
	BButton* button = new BButton(name.String(), label, open);
	button->SetEnabled(page->program != NULL
		&& access(page->program, X_OK) == 0);
	return button;
}


//! The program the button of \a setting opens: its own, or else its page's.
static const char*
setting_target(const SettingInfo& setting)
{
	if (setting.program != NULL)
		return setting.program;
	const PageInfo* page = find_page(setting.page);
	return page != NULL ? page->program : NULL;
}


/*!	A page whose settings are kept by another program. Control Panel audit
	piece 6 (decision 5, review 2 finding 2): one button per listed setting,
	labelled with the setting ("Change the keyboard layout…"), opening the
	program that holds it. Before, the settings were plain bullets that
	looked clickable, and the one button was named after the program file
	("Open Keymap…"). A button whose program is missing says so instead of
	only being greyed out. Each button is named after its setting, so that
	tests find it.
*/
class PreferencePage : public BGroupView {
public:
	PreferencePage(const PageInfo* page)
		:
		BGroupView(page->id, B_VERTICAL)
	{
		BLayoutBuilder::Group<> builder(this);
		builder
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(page_heading(page))
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(new BPrivate::WrappingNote("ownWindow", B_TRANSLATE(
				"These settings open in their own window.")));
		for (size_t s = 0; s < sizeof(kSettings) / sizeof(kSettings[0]);
				s++) {
			const SettingInfo& setting = kSettings[s];
			if (strcmp(setting.page, page->id) != 0 || setting.action == NULL)
				continue;
			const char* target = setting_target(setting);
			BMessage* open = new BMessage(kMsgOpenPreference);
			open->AddString("id", page->id);
			if (target != NULL)
				open->AddString("target", target);
			BButton* button = new BButton(setting.name, tr(setting.action),
				open);
			bool available = target != NULL && access(target, X_OK) == 0;
			button->SetEnabled(available);
			builder
				.AddGroup(B_HORIZONTAL)
					.Add(button)
					.AddGlue()
				.End();
			if (!available) {
				BString name(setting.name);
				name << " missing";
				builder.Add(new BPrivate::WrappingNote(name.String(),
					B_TRANSLATE("Not installed on this system.")));
			}
		}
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
/*!	The screen the window is laid out for: the real one, or the size given
	to --fit (a test of the layout at screen sizes the machine does not
	have).
*/
static BRect sFitScreen;


static BRect
screen_frame()
{
	if (sFitScreen.IsValid())
		return sFitScreen;
	return BScreen().Frame();
}


class PageScroller : public BView {
public:
	PageScroller(BView* page, float maxWidth, bool horizontal)
		:
		BView(page->Name(), B_WILL_DRAW | B_FRAME_EVENTS),
		fPage(page),
		fMaxWidth(maxWidth),
		fHorizontal(horizontal)
	{
		SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
		AddChild(page);
	}

	virtual void AttachedToWindow()
	{
		BView::AttachedToWindow();
		// the page's width as laid out in the window (a tab view, for
		// one, measures its tabs only once attached): the Control Panel
		// audit's check that no page scrolls sideways or is cut off
		float width = fPage->MinSize().width;
		bool wide = width > fMaxWidth;
		if (sFitScreen.IsValid() || (wide && !fHorizontal)) {
			printf("ControlPanel: %s %s %.0f %.0f\n",
				!wide ? "fits" : fHorizontal ? "hscroll" : "clipped",
				fPage->Name(), width, fMaxWidth);
		}
		_Layout();
	}

	virtual void FrameResized(float width, float height)
	{
		BView::FrameResized(width, height);
		_Layout();
	}

	virtual void DoLayout()
	{
		// the page's size can change after it is laid out (rows that wrap
		// get taller): lay it out again whenever its layout changed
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
		BRect screen = screen_frame();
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
		// its views at that size now (as ScreenFitScroller, batch 21)
		fPage->Layout(true);
		height = BPrivate::fit_children(fPage, width, height);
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
	bool	fHorizontal;
};


/*!	A page in its scroll view; a horizontal scroll bar only for a page
	wider than \a maxWidth (a very large font on a small screen).
*/
static BView*
scrolling(BView* page, float maxWidth)
{
	float width = page->MinSize().width;
	bool horizontal = width > maxWidth;
	if (horizontal && !sFitScreen.IsValid()) {
		printf("ControlPanel: hscroll %s %.0f %.0f\n", page->Name(), width,
			maxWidth);
	}
	BScrollView* scroll = new BScrollView(page->Name(),
		new PageScroller(page, maxWidth, horizontal), 0, horizontal, true,
		B_NO_BORDER);
	return scroll;
}


// #pragma mark - window


/*!	Piece 12: a page's icon is its program's (the app it replaces or
	opens), so each page shows the HVIF icon that program already has;
	the two pages without a program take the nearest app's.
*/
static const char*
page_icon_program(const PageInfo* page)
{
	if (strcmp(page->id, "power") == 0)
		return "/boot/system/apps/PowerStatus";
	if (strcmp(page->id, "workspaces") == 0)
		return "/boot/system/apps/Workspaces";
	return page->program;
}


static BBitmap*
program_icon(const char* program)
{
	if (program == NULL)
		return NULL;
	entry_ref ref;
	if (get_ref_for_path(program, &ref) != B_OK)
		return NULL;
	BSize size = be_control_look->ComposeIconSize(B_MINI_ICON);
	BBitmap* icon = new BBitmap(BRect(0, 0, size.width - 1, size.height - 1),
		B_RGBA32);
	if (icon->InitCheck() != B_OK || BNodeInfo::GetTrackerIcon(&ref, icon,
			(icon_size)size.IntegerWidth()) != B_OK) {
		delete icon;
		return NULL;
	}
	return icon;
}


class PageItem : public BStringItem {
public:
	PageItem(const PageInfo* page, uint32 level)
		:
		BStringItem(page != NULL ? tr(page->title) : "", level),
		fPage(page),
		fIcon(page != NULL ? program_icon(page_icon_program(page)) : NULL)
	{
	}

	PageItem(const char* category)
		:
		BStringItem(tr(category), 0),
		fPage(NULL),
		fIcon(NULL)
	{
	}

	//! A preference app under "Legacy settings" (piece 7).
	PageItem(const char* name, const char* program)
		:
		BStringItem(name, 1),
		fPage(NULL),
		fProgram(program),
		fIcon(program_icon(program))
	{
	}

	virtual ~PageItem()
	{
		delete fIcon;
	}

	const PageInfo* Page() const { return fPage; }
	const char* Program() const { return fProgram.String(); }
	bool IsCategory() const { return fPage == NULL && fProgram.IsEmpty(); }
	bool HasIcon() const { return fIcon != NULL; }

	//! Piece 12: the narrow sidebar shows the icons alone.
	static void SetCompact(bool compact) { sCompact = compact; }
	static bool IsCompact() { return sCompact; }

	virtual void Update(BView* owner, const BFont* font)
	{
		BStringItem::Update(owner, font);
		BSize size = be_control_look->ComposeIconSize(B_MINI_ICON);
		if (Height() < size.height + 4)
			SetHeight(size.height + 4);
	}

	virtual void DrawItem(BView* owner, BRect frame, bool complete)
	{
		if (IsCategory()) {
			if (!sCompact)
				BStringItem::DrawItem(owner, frame, complete);
			else if (complete || IsSelected())
				owner->FillRect(frame, B_SOLID_LOW);
			return;
		}
		// the list view has set the text's colour as the high colour
		// (the selected item's own): fill with the low colour instead
		rgb_color lowColor = owner->LowColor();
		if (complete || IsSelected()) {
			owner->SetLowColor(IsSelected()
				? ui_color(B_LIST_SELECTED_BACKGROUND_COLOR)
				: owner->ViewColor());
			owner->FillRect(frame, B_SOLID_LOW);
			owner->SetLowColor(lowColor);
		}
		BSize size = be_control_look->ComposeIconSize(B_MINI_ICON);
		float spacing = be_control_look->DefaultLabelSpacing();
		if (fIcon != NULL) {
			BPoint where(frame.left + spacing / 2,
				floorf(frame.top + (frame.Height() - size.height) / 2));
			owner->SetDrawingMode(B_OP_ALPHA);
			owner->SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
			owner->DrawBitmap(fIcon, where);
			owner->SetDrawingMode(B_OP_COPY);
		}
		if (sCompact)
			return;
		BRect text(frame);
		text.left += size.width + spacing;
		BStringItem::DrawItem(owner, text, true);
	}

private:
	const PageInfo*	fPage;
	BString			fProgram;
	BBitmap*		fIcon;
	static bool		sCompact;
};


bool PageItem::sCompact = false;


/*!	Piece 12: the sidebar narrowed to icons names the page under the
	pointer in a tool tip.
*/
class Sidebar : public BOutlineListView {
public:
	Sidebar()
		:
		BOutlineListView("sidebar")
	{
	}

	virtual bool GetToolTipAt(BPoint point, BToolTip** _tip)
	{
		BStringItem* item = dynamic_cast<BStringItem*>(
			ItemAt(IndexOf(point)));
		if (!PageItem::IsCompact() || item == NULL)
			return false;
		SetToolTip(item->Text());
		return BOutlineListView::GetToolTipAt(point, _tip);
	}
};


/*!	The page a preference app's settings now live on: the page that
	names it as its program, or a page with a setting kept by it; NULL if
	there is none.
*/
static const PageInfo*
page_of_program(const char* program)
{
	for (size_t i = 0; i < sizeof(kPages) / sizeof(kPages[0]); i++) {
		if (kPages[i].program != NULL
			&& strcmp(kPages[i].program, program) == 0) {
			return &kPages[i];
		}
	}
	for (size_t i = 0; i < sizeof(kSettings) / sizeof(kSettings[0]); i++) {
		if (kSettings[i].program != NULL
			&& strcmp(kSettings[i].program, program) == 0) {
			return find_page(kSettings[i].page);
		}
	}
	return NULL;
}


//! The preference apps in the image, by name (piece 7).
static std::vector<std::string>
legacy_apps()
{
	std::vector<std::string> apps;
	BDirectory directory("/boot/system/preferences");
	BEntry entry;
	while (directory.GetNextEntry(&entry, true) == B_OK) {
		BPath path;
		if (entry.GetPath(&path) == B_OK && entry.IsFile()
			&& access(path.Path(), X_OK) == 0) {
			apps.push_back(path.Leaf());
		}
	}
	std::sort(apps.begin(), apps.end());
	return apps;
}


/*!	Piece 7: the card of a legacy preference app, shown when it is picked
	under "Legacy settings": what it is, the page that holds its settings
	now, and buttons for both. Picking an app in the sidebar never starts
	it (arrow keys walk the sidebar).
*/
class LegacyPage : public BGroupView {
public:
	LegacyPage()
		:
		BGroupView("legacy", B_VERTICAL)
	{
		fTitle = new BStringView("legacyTitle", "");
		BFont font(be_bold_font);
		font.SetSize(font.Size() * 1.4f);
		fTitle->SetFont(&font);
		fNote = new BPrivate::WrappingNote("legacyNote", "");
		fOpen = new BButton("openLegacyApp", "", NULL);
		fGoTo = new BButton("goToPage", "", NULL);
		BLayoutBuilder::Group<>(this)
			.SetInsets(B_USE_WINDOW_SPACING)
			.Add(fTitle)
			.Add(new BSeparatorView(B_HORIZONTAL))
			.Add(fNote)
			.AddGroup(B_HORIZONTAL)
				.Add(fOpen)
				.AddGlue()
			.End()
			.AddGroup(B_HORIZONTAL)
				.Add(fGoTo)
				.AddGlue()
			.End()
			.AddGlue();
	}

	void SetApp(const char* name, const char* program)
	{
		fTitle->SetText(name);
		const PageInfo* page = page_of_program(program);
		BString note;
		if (page != NULL) {
			note.SetToFormat(B_TRANSLATE("%s is a preference app from "
				"Haiku. Its settings are on the Control Panel's \"%s\" page; "
				"the app still works and opens in its own window."), name,
				tr(page->title));
		} else {
			note.SetToFormat(B_TRANSLATE("%s is a preference app from "
				"Haiku. It opens in its own window."), name);
		}
		fNote->SetText(note);

		BMessage* open = new BMessage(kMsgOpenPreference);
		open->AddString("target", program);
		open->AddBool("legacy", true);
		BString label;
		label.SetToFormat(B_TRANSLATE("Open %s" B_UTF8_ELLIPSIS), name);
		fOpen->SetLabel(label);
		fOpen->SetMessage(open);
		fOpen->SetEnabled(access(program, X_OK) == 0);

		// Hide() and Show() nest: change only when the state changes
		if ((page == NULL) != fGoToHidden) {
			fGoToHidden = page == NULL;
			if (fGoToHidden)
				fGoTo->Hide();
			else
				fGoTo->Show();
		}
		if (page != NULL) {
			BMessage* show = new BMessage(kMsgShowPage);
			show->AddString("id", page->id);
			label.SetToFormat(B_TRANSLATE("Go to \"%s\""), tr(page->title));
			fGoTo->SetLabel(label);
			fGoTo->SetMessage(show);
		}
	}

private:
	BStringView*				fTitle;
	BPrivate::WrappingNote*		fNote;
	BButton*					fOpen;
	BButton*					fGoTo;
	bool						fGoToHidden = false;
};


/*!	The Control Panel's own settings (batch 21): the window frame, as a
	flattened BMessage in ~/config/settings/Renga/ControlPanel.
*/
static bool
control_panel_settings_path(BPath& path, bool create)
{
	if (find_directory(B_USER_SETTINGS_DIRECTORY, &path, create) != B_OK)
		return false;
	path.Append("Renga");
	if (create)
		mkdir(path.Path(), 0755);
	return path.Append("ControlPanel") == B_OK;
}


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


/*!	Piece 12 (dark theme pass): the views under \a view whose background
	is a fixed colour rather than a ui_color (or transparent); in a dark
	theme they stay light. For the test's "dark_theme_pages" check.
*/
static void
collect_fixed_colours(BView* view, BMessage& reply, int32& count)
{
	count++;
	rgb_color colour = view->ViewColor();
	if (view->ViewUIColor() == B_NO_COLOR && colour != B_TRANSPARENT_COLOR) {
		BString entry;
		entry.SetToFormat("%s (%d,%d,%d)", view->Name() != NULL
			? view->Name() : "-", colour.red, colour.green, colour.blue);
		reply.AddString("fixed", entry);
	}
	for (int32 i = 0; i < view->CountChildren(); i++)
		collect_fixed_colours(view->ChildAt(i), reply, count);
}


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

		fSidebar = new Sidebar();
		fSidebar->SetSelectionMessage(new BMessage(kMsgPageSelected));
		std::map<std::string, PageItem*> categories;
		// the audit's tree (decision 2): kCategories in order
		for (size_t c = 0; c < sizeof(kCategories) / sizeof(kCategories[0]);
				c++) {
			PageItem* category = new PageItem(kCategories[c]);
			fSidebar->AddItem(category);
			// AddUnder() puts an item first: add them last to first
			for (size_t i = sizeof(kPages) / sizeof(kPages[0]); i-- > 0;) {
				if (strcmp(kPages[i].category, kCategories[c]) == 0)
					fSidebar->AddUnder(new PageItem(&kPages[i], 1), category);
			}
		}
		// piece 7: every preference app, collapsed, last
		PageItem* legacy = new PageItem(kLegacyCategory);
		fSidebar->AddItem(legacy);
		std::vector<std::string> apps = legacy_apps();
		for (size_t i = apps.size(); i-- > 0;) {
			BString path("/boot/system/preferences/");
			path << apps[i].c_str();
			fSidebar->AddUnder(new PageItem(apps[i].c_str(), path), legacy);
		}
		fSidebar->Collapse(legacy);
		BScrollView* sidebarScroll = new BScrollView("sidebarScroll",
			fSidebar, 0, false, true);

		// batch 12: the sidebar as wide as its longest item at the current
		// font (measured as BOutlineListView measures it: the text, the
		// item's label spacing, the latch and one indentation per level),
		// plus its scroll bar and frame; before, it was held to 190-220
		// pixels and cut "Streaming and privacy" off at larger fonts
		float sidebarWidth = 0;
		float plain = be_plain_font->Size();
		float iconWidth = be_control_look->ComposeIconSize(B_MINI_ICON).width;
		float spacing = be_control_look->DefaultItemSpacing();
		for (int32 i = 0; i < fSidebar->FullListCountItems(); i++) {
			PageItem* item = dynamic_cast<PageItem*>(
				fSidebar->FullListItemAt(i));
			if (item == NULL)
				continue;
			float width = be_plain_font->StringWidth(item->Text())
				+ be_control_look->DefaultLabelSpacing() + plain
				+ (item->OutlineLevel() + 1) * spacing
				+ (item->IsCategory() ? 0 : iconWidth
					+ be_control_look->DefaultLabelSpacing());
			sidebarWidth = std::max(sidebarWidth, width);
		}
		sidebarWidth = ceilf(sidebarWidth
			+ be_control_look->GetScrollBarWidth(B_VERTICAL) + 4);
		// piece 12: narrowed, the sidebar keeps the latches, one
		// indentation and the icons
		fCompactWidth = ceilf(plain + 2 * spacing + iconWidth
			+ be_control_look->DefaultLabelSpacing()
			+ be_control_look->GetScrollBarWidth(B_VERTICAL) + 4);
		fSidebarWidth = sidebarWidth;
		fSidebarScroll = sidebarScroll;
		sidebarScroll->SetExplicitMinSize(BSize(sidebarWidth,
			ceilf(plain * 16)));
		sidebarScroll->SetExplicitMaxSize(BSize(sidebarWidth,
			B_SIZE_UNLIMITED));
		fSearch->SetExplicitMaxSize(BSize(sidebarWidth, B_SIZE_UNSET));

		// what the screen leaves for a page beside the sidebar
		BRect screen = screen_frame();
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
		fLegacy = new LegacyPage();
		fCards->AddView(scrolling(fLegacy, pageMaxWidth));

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
		// batch 21 (audit piece 4): the size the user left it at, still
		// within the screen and the layout's minimum; the place too, when
		// the whole window is on the screen there
		BRect saved;
		bool remembered = !sFitScreen.IsValid() && _LoadFrame(saved);
		if (remembered) {
			width = std::min(saved.Width(), screen.Width() - 2 * inset);
			height = std::min(saved.Height(),
				screen.Height() - 2 * inset - 30);
		}
		// piece 12: on a screen too narrow for the sidebar with its names
		// and the page beside it, the sidebar shows the icons alone
		if (minimum.width > screen.Width() - 2 * inset) {
			_SetCompact(true);
			minimum = GetLayout()->MinSize();
			width = std::min(width, screen.Width() - 2 * inset);
		}
		ResizeTo(std::max(width, minimum.width),
			std::max(height, minimum.height));
		BRect placed = Frame().OffsetToCopy(saved.LeftTop());
		if (remembered && placed.top >= screen.top + 30
			&& screen.Contains(placed)) {
			MoveTo(saved.LeftTop());
		} else
			CenterOnScreen();

		// typing goes to the search at once (review 3: nothing had focus)
		AddShortcut('F', B_COMMAND_KEY, new BMessage(kMsgFocusSearch));
		fSearch->MakeFocus(true);

		// the sidebar is laid out when the window is shown: scroll to
		// the open page then (scrolling now, in a list still a few pixels
		// high, hid the "Hardware" heading)
		PostMessage(kMsgScrollSidebar);
	}

	/*!	The layout's minimum size can grow after the window is shown
		(wrapping notes measure themselves in their first layout, and
		B_AUTO_UPDATE_SIZE_LIMITS widens the window to it), so a window
		placed from a small saved frame could grow past the screen's
		edge. Move it back, as little as needed. Found when the tour left
		a frame saved at 12 pt and the large-font test opened the window
		at 24 pt.
	*/
	virtual void FrameResized(float width, float height)
	{
		BWindow::FrameResized(width, height);
		if (!sFitScreen.IsValid())
			MoveOnScreen(B_DO_NOT_RESIZE_TO_FIT
				| B_MOVE_IF_PARTIALLY_OFFSCREEN);
	}

	virtual bool QuitRequested()
	{
		if (!sFitScreen.IsValid())
			_SaveFrame();
		return true;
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
				if (item != NULL && item->IsCategory()) {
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
				if (item != NULL && item->Page() != NULL)
					_ShowPage(item->Page()->id, false);
				else if (item != NULL)
					_ShowLegacy(item, false);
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
			{
				fSidebar->ScrollTo(0, 0);
				fSidebar->ScrollToSelection();

				// The window is laid out now, at its final size: the
				// remembered place was checked against the size the layout
				// reported before the window was shown, and the layout can
				// grow when shown (large fonts, the sidebar). Move the
				// window back onto the screen if it reaches outside.
				BRect screen = BScreen(this).Frame();
				float inset = be_control_look->ComposeSpacing(
					B_USE_WINDOW_SPACING);
				BRect frame = Frame();
				float x = frame.left;
				float y = frame.top;
				if (frame.right > screen.right - inset)
					x = std::max(screen.left + inset,
						screen.right - inset - frame.Width());
				if (frame.bottom > screen.bottom - inset)
					y = std::max(screen.top + inset + 30,
						screen.bottom - inset - frame.Height());
				if (x != frame.left || y != frame.top)
					MoveTo(x, y);
				break;
			}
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
				// piece 12: icons, and the narrow sidebar
				int32 pages = 0, icons = 0;
				for (int32 i = 0; i < fSidebar->FullListCountItems(); i++) {
					PageItem* page = dynamic_cast<PageItem*>(
						fSidebar->FullListItemAt(i));
					if (page == NULL || page->Page() == NULL)
						continue;
					pages++;
					if (page->HasIcon())
						icons++;
				}
				reply.AddInt32("sidebar_pages", pages);
				reply.AddInt32("sidebar_icons", icons);
				reply.AddBool("sidebar_compact", PageItem::IsCompact());
				// the selected item's text, on the screen (left of it: the
				// icon), for the check that the text is drawn
				BSize iconSize = be_control_look->ComposeIconSize(
					B_MINI_ICON);
				BRect textFrame = fSidebar->ItemFrame(selected);
				textFrame.left += iconSize.width
					+ be_control_look->DefaultLabelSpacing()
					+ (fSidebar->ItemAt(selected) != NULL
						? fSidebar->ItemAt(selected)->OutlineLevel()
							* be_control_look->DefaultItemSpacing() : 0);
				reply.AddRect("sidebar_text_screen",
					fSidebar->ConvertToScreen(textFrame
						& fSidebar->Bounds()));
				reply.AddFloat("sidebar_width",
					fSidebarScroll != NULL ? fSidebarScroll->Frame().Width()
						: -1);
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
			case kMsgTestButton:
			{
				// any control (piece 8: check boxes and spinners take a
				// "value" first); a menu field chooses its "item"
				BView* view = FindView(message->GetString("view", ""));
				BControl* button = dynamic_cast<BControl*>(view);
				BMenuField* field = dynamic_cast<BMenuField*>(view);
				// piece 11: a note's text, and whether it shows
				BTextView* note = dynamic_cast<BTextView*>(view);
				BMessage reply(B_REPLY);
				reply.AddBool("found", button != NULL || field != NULL
					|| note != NULL);
				if (note != NULL) {
					reply.AddString("label", note->Text());
					reply.AddBool("visible", !note->IsHidden(note));
					// piece 12: whether a note that labels a control is
					// greyed with it
					BPrivate::WrappingNote* wrapping
						= dynamic_cast<BPrivate::WrappingNote*>(note);
					reply.AddBool("enabled", wrapping == NULL
						|| wrapping->IsEnabled());
				}
				if (button != NULL) {
					reply.AddString("label", button->Label() != NULL
						? button->Label() : "");
					reply.AddBool("enabled", button->IsEnabled());
					BMessage* open = button->Message();
					reply.AddString("target", open != NULL
						? open->GetString("target", "") : "");
					int32 value;
					if (message->FindInt32("value", &value) == B_OK
						&& button->IsEnabled()) {
						button->SetValue(value);
					}
					if (message->GetBool("invoke", false)
						&& button->IsEnabled()) {
						button->Invoke();
					}
					reply.AddInt32("value", button->Value());
				} else if (field != NULL) {
					BMenu* menu = field->Menu();
					reply.AddBool("enabled", field->IsEnabled());
					const char* choose = message->GetString("item", NULL);
					for (int32 i = 0; menu != NULL && i < menu->CountItems();
							i++) {
						BMenuItem* item = menu->ItemAt(i);
						if (item->Label() == NULL)
							continue;
						reply.AddString("item", item->Label());
						if (choose != NULL && field->IsEnabled()
							&& strcmp(item->Label(), choose) == 0) {
							item->SetMarked(true);
							// public in BInvoker, protected in BMenuItem
							static_cast<BInvoker*>(item)->Invoke();
						}
					}
					BMenuItem* marked = menu != NULL ? menu->FindMarked()
						: NULL;
					reply.AddString("label", marked != NULL
						&& marked->Label() != NULL ? marked->Label() : "");
					// what the field shows (its menu's name while none is
					// marked)
					BMenuItem* shown = field->MenuItem();
					reply.AddString("shown", shown != NULL
						&& shown->Label() != NULL ? shown->Label() : "");
				}
				message->SendReply(&reply);
				break;
			}
			case kMsgTestColours:
			{
				BMessage reply(B_REPLY);
				int32 count = 0;
				BLayoutItem* item = fCards->VisibleItem();
				if (item != NULL && item->View() != NULL)
					collect_fixed_colours(item->View(), reply, count);
				reply.AddString("page", fCurrent.c_str());
				reply.AddInt32("views", count);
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
				// "target" (piece 6): the program of a setting's button;
				// without it, the program of the page "id"
				const PageInfo* page = find_page(message->GetString("id", ""));
				const char* path = message->GetString("target",
					page != NULL ? page->program : NULL);
				if (path == NULL)
					break;
				entry_ref ref;
				if (get_ref_for_path(path, &ref) != B_OK)
					break;
				if (message->GetBool("legacy", false)) {
					// piece 7: the app itself, not its redirect to a page
					const char* arguments[] = { "--legacy", NULL };
					be_roster->Launch(&ref, 1, arguments);
				} else
					be_roster->Launch(&ref);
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
			case kMsgDriverRows:
			case kMsgDriverAction:
			{
				// driver choice test hooks (DriversPage.h)
				drivers_page_handle_test(message);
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
	static bool _LoadFrame(BRect& frame)
	{
		BPath path;
		if (!control_panel_settings_path(path, false))
			return false;
		BFile file(path.Path(), B_READ_ONLY);
		BMessage settings;
		return file.InitCheck() == B_OK && settings.Unflatten(&file) == B_OK
			&& settings.FindRect("frame", &frame) == B_OK && frame.IsValid();
	}

	void _SaveFrame()
	{
		BPath path;
		if (!control_panel_settings_path(path, true))
			return;
		BMessage settings;
		settings.AddRect("frame", Frame());
		BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
		if (file.InitCheck() == B_OK)
			settings.Flatten(&file);
	}

	BView* _MakePage(const PageInfo* page)
	{
		if (strcmp(page->id, "displays") == 0) {
			BGroupView* group = new BGroupView("displays", B_VERTICAL);
			BLayoutBuilder::Group<>(group)
				.SetInsets(B_USE_WINDOW_SPACING)
				.Add(page_heading(page))
				.Add(without_side_insets(new DisplaysView(kMsgShowPage)))
				.Add(new FrontCopySwitch())
				.Add(new TearFreeSwitch())
				.AddGroup(B_HORIZONTAL)
					.Add(legacy_button(page, B_TRANSLATE(
						"Open the legacy Screen app" B_UTF8_ELLIPSIS)))
					.AddGlue()
				.End();
			return group;
		}
		if (strcmp(page->id, "audio") == 0) {
			BGroupView* group = new BGroupView("audio", B_VERTICAL);
			BLayoutBuilder::Group<>(group)
				.SetInsets(B_USE_WINDOW_SPACING)
				.Add(page_heading(page))
				.Add(new AudioSettingsView())
				.AddGroup(B_HORIZONTAL)
					.Add(legacy_button(page, B_TRANSLATE(
						"Open the legacy Audio app" B_UTF8_ELLIPSIS)))
					.AddGlue()
				.End();
			return group;
		}
		if (strcmp(page->id, "renguin") == 0) {
			BGroupView* group = new BGroupView("renguin", B_VERTICAL);
			BLayoutBuilder::Group<>(group)
				.SetInsets(B_USE_WINDOW_SPACING)
				.Add(page_heading(page))
				.Add(new WaylandSwitches())
				.Add(new RenguinView());
			return group;
		}
		if (strcmp(page->id, "workspaces") == 0)
			return create_windows_page();
		if (strcmp(page->id, "streaming") == 0)
			return new StreamingPage();
		if (strcmp(page->id, "devices") == 0)
			return create_drivers_page(page_heading(page),
				sFitScreen.IsValid());
		if (strcmp(page->id, "boot") == 0)
			return new BootPage();
		if (strcmp(page->id, "power") == 0)
			return new PowerPage();
		if (strcmp(page->id, "storage") == 0)
			return new StoragePage();
		if (strcmp(page->id, "keyboard") == 0)
			return new KeyboardPage();
		if (strcmp(page->id, "mouse") == 0)
			return new MousePage();
		if (strcmp(page->id, "notifications") == 0)
			return new NotificationsPage();
		if (strcmp(page->id, "deskbar") == 0)
			return new DeskbarPage();
		if (strcmp(page->id, "tracker") == 0)
			return new TrackerPage();
		if (strcmp(page->id, "time") == 0)
			return new TimePage();
		if (strcmp(page->id, "network") == 0)
			return new NetworkPage();
		if (strcmp(page->id, "software") == 0)
			return new SoftwarePage();
		if (strcmp(page->id, "appearance") == 0)
			return new AppearancePage();
		if (strcmp(page->id, "backgrounds") == 0)
			return new BackgroundsPage();
		if (strcmp(page->id, "screensaver") == 0)
			return new ScreenSaverPage();
		if (strcmp(page->id, "locale") == 0)
			return new LocalePage();
		if (strcmp(page->id, "sounds") == 0)
			return new SoundsPage();
		return new PreferencePage(page);
	}

	/*!	Piece 7: the card of the legacy app \a item, as page
		"legacy:<name>".
	*/
	void _ShowLegacy(PageItem* item, bool selectInSidebar)
	{
		fLegacy->SetApp(item->Text(), item->Program());
		fCards->SetVisibleItem(
			(int32)(sizeof(kPages) / sizeof(kPages[0])) + 1);
		fCurrent = std::string("legacy:") + item->Text();
		printf("ControlPanel: page %s\n", fCurrent.c_str());
		if (selectInSidebar) {
			PageItem* category = dynamic_cast<PageItem*>(
				fSidebar->Superitem(item));
			if (category != NULL && !category->IsExpanded())
				fSidebar->Expand(category);
			fSidebar->Select(fSidebar->IndexOf(item));
			if (!IsHidden())
				fSidebar->ScrollToSelection();
			fSidebarIndex = fSidebar->CurrentSelection();
		}
	}

	void _ShowPage(const char* id, bool selectInSidebar = true)
	{
		if (strncmp(id, "legacy:", 7) == 0) {
			for (int32 j = 0; j < fSidebar->FullListCountItems(); j++) {
				PageItem* item = dynamic_cast<PageItem*>(
					fSidebar->FullListItemAt(j));
				if (item != NULL && item->Program()[0] != '\0'
					&& strcmp(item->Text(), id + 7) == 0) {
					_ShowLegacy(item, selectInSidebar);
					return;
				}
			}
			return;
		}
		// a former id (kAliases) opens the page it became
		if (const PageInfo* page = find_page(id))
			id = page->id;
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
				<< tr(results[i].first->title);
			fResults->AddItem(new BStringItem(label));
			fResultPages.push_back(results[i].first->id);
		}
		if (results.empty())
			fResults->AddItem(new BStringItem(B_TRANSLATE("Nothing found")));
		fCards->SetVisibleItem((int32)0);
	}

	/*!	Piece 12: the sidebar narrowed to its icons (the latches, one
		indentation and the icons; the names in tool tips), or with its
		names. Its minimum and maximum width are the same either way, so
		the layout never gives it a width in between.
	*/
	void _SetCompact(bool compact)
	{
		PageItem::SetCompact(compact);
		float sidebar = compact ? fCompactWidth : fSidebarWidth;
		fSidebarScroll->SetExplicitMinSize(BSize(sidebar,
			fSidebarScroll->ExplicitMinSize().height));
		fSidebarScroll->SetExplicitMaxSize(BSize(sidebar, B_SIZE_UNLIMITED));
		fSearch->SetExplicitMaxSize(BSize(sidebar, B_SIZE_UNSET));
		fSidebar->Invalidate();
		printf("ControlPanel: sidebar %s\n", compact ? "icons only"
			: "with names");
	}

	BTextControl*		fSearch;
	BOutlineListView*	fSidebar;
	BScrollView*		fSidebarScroll = NULL;
	float				fSidebarWidth = 0;
	float				fCompactWidth = 0;
	BListView*			fResults;
	std::vector<std::string> fResultPages;
	BCardLayout*		fCards;
	LegacyPage*			fLegacy;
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
			case kMsgDriverRows:
			case kMsgDriverAction:
			case kMsgTestState:
			case kMsgTestKey:
			case kMsgTestButton:
			case kMsgTestColours:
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
	if (argc == 2 && strcmp(argv[1], "--actions") == 0) {
		// piece 6: every button of the pages that open other programs,
		// as "page, setting, label, target"
		for (size_t i = 0; i < sizeof(kSettings) / sizeof(kSettings[0]);
				i++) {
			if (kSettings[i].action == NULL)
				continue;
			const char* target = setting_target(kSettings[i]);
			printf("%s\t%s\t%s\t%s\n", kSettings[i].page, kSettings[i].name,
				tr(kSettings[i].action), target != NULL ? target : "");
		}
		return 0;
	}
	int fitWidth, fitHeight;
	if (argc == 3 && strcmp(argv[1], "--fit") == 0
		&& sscanf(argv[2], "%dx%d", &fitWidth, &fitHeight) == 2) {
		// lay the window out for a screen of that size, at the current
		// system font, and print each page's minimum width against the
		// width it has ("fits" or "hscroll"); the window is not shown
		BApplication fitApp("application/x-vnd.Renga-ControlPanel-fit");
		sFitScreen.Set(0, 0, fitWidth - 1, fitHeight - 1);
		printf("ControlPanel: fit %dx%d at %.0f pt\n", fitWidth, fitHeight,
			be_plain_font->Size());
		ControlPanelWindow* window = new ControlPanelWindow(NULL);
		BRect frame = window->Frame();
		printf("ControlPanel: window %.0fx%.0f\n", frame.Width() + 1,
			frame.Height() + 1);
		printf("ControlPanel: sidebar %s\n", PageItem::IsCompact()
			? "icons only" : "with names");
		window->Lock();
		window->Quit();
		return 0;
	}
	const char* page = NULL;
	if (argc == 3 && strcmp(argv[1], "--page") == 0)
		page = argv[2];
	else if (argc != 1) {
		fprintf(stderr, "usage: ControlPanel [--page <id> | --search <text> "
			"| --pages | --actions | --fit <width>x<height>]\n");
		return 1;
	}

	ControlPanelApp app(page);
	app.Run();
	return 0;
}
