/*
 * Copyright 2026, Renga contributors.
 * Distributed under the terms of the MIT License.
 */
#ifndef _CONTROL_PANEL_INDEX_H
#define _CONTROL_PANEL_INDEX_H


/*!	The Control Panel's pages and settings with their synonyms, and the
	search over them (roadmap F-28). Shared, so that every search shows the
	same results: the Control Panel's own search field and its --search
	option, and the Deskbar's menu search (F-41, batch 9), which opens a
	result with "ControlPanel --page <id>".

	Header only: static tables and functions, one copy per program that
	includes it (a few kilobytes). Moved here unchanged from
	src/apps/controlpanel/ControlPanel.cpp.
*/


#include <Catalog.h>

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include <renga_desktop_name.h>


namespace ControlPanelIndex {




struct PageInfo {
	const char*	id;
	const char*	category;
	const char*	title;
	const char*	description;
	const char*	program;
		// the preference that holds the page's settings, NULL if none
	const char*	synonyms;
};


/*!	Strings of the tables are marked for translation in the context
	"ControlPanelIndex" (Control Panel audit, decision 10) and translated
	where they are shown, with tr(); every program that includes this
	header collects them into its own catalog.
*/
#define CP_MARK(string) B_TRANSLATE_MARK_CONTEXT(string, "ControlPanelIndex")


/*!	The sidebar's categories, in order (Control Panel audit, decision 2:
	review 1's tree; the "Legacy settings" group comes with piece 7).
*/
static const char* const kCategories[] = {
	CP_MARK("Hardware"),
	CP_MARK("Keyboard and mouse"),
	CP_MARK("Network"),
	CP_MARK("Privacy"),
	CP_MARK("Appearance"),
	CP_MARK("Desktop and taskbar"),
	CP_MARK("System"),
	CP_MARK("Help"),
};

/*!	The last, collapsed group of the sidebar (decision 2, piece 7): every
	preference app as it is, for whoever wants the app itself.
*/
static const char* const kLegacyCategory = CP_MARK("Legacy settings");


/*!	The pages in sidebar order (decision 2), with review 2's plain titles
	and descriptions (decision 3). Ids that changed stay as aliases
	(kAliases), as scripts, tests and the Deskbar search use them.
*/
static const PageInfo kPages[] = {
	// Hardware
	{ "displays", CP_MARK("Hardware"), CP_MARK("Displays"),
		CP_MARK("Arrangement, resolution, refresh rate, scale, rotation and "
			"the graphics card."), "/boot/system/preferences/Screen",
		CP_MARK("screen monitor resolution refresh display gpu graphics "
			"scaling dpi brightness") },
	{ "audio", CP_MARK("Hardware"), CP_MARK("Audio"),
		CP_MARK("Outputs, inputs, per-application volume and routing."),
		"/boot/system/preferences/Audio",
		CP_MARK("sound speakers headphones microphone volume") },
	{ "sounds", CP_MARK("Hardware"), CP_MARK("System sounds"),
		CP_MARK("Sounds for events such as alerts and start-up, or no "
			"sounds."),
		"/boot/system/preferences/Sounds",
		CP_MARK("beep events alerts mute system sound silence") },
	{ "gamepads", CP_MARK("Hardware"), CP_MARK("Gamepads"),
		CP_MARK("Game controllers: test them, change what the buttons do, "
			"and set player numbers."),
		"/boot/system/preferences/Gamepads",
		CP_MARK("controller joystick xbox dualsense 8bitdo switch pad "
			"mapping") },
	{ "printers", CP_MARK("Hardware"), CP_MARK("Printers"),
		CP_MARK("Add a printer, choose the default printer, and print a "
			"test page."),
		"/boot/system/preferences/Printers", CP_MARK("print printer add") },
	{ "bluetooth", CP_MARK("Hardware"), CP_MARK("Bluetooth"),
		CP_MARK("Connect Bluetooth headphones, mice, keyboards and other "
			"devices."),
		"/boot/system/preferences/Bluetooth",
		CP_MARK("wireless headset pairing") },
	{ "devices", CP_MARK("Hardware"), CP_MARK("Devices and drivers"),
		CP_MARK("Every device in this computer, the driver it uses and why; "
			"choose another. Some drivers come from Linux."),
		"/boot/system/apps/LinuxKPIManager",
		CP_MARK("linuxkpi driver wifi wireless hardware device choose "
			"switch") },
	// Keyboard and mouse
	// audit piece 10: the screen-off time's home (from Screen saver)
	{ "power", CP_MARK("Hardware"), CP_MARK("Power and screen off"),
		CP_MARK("When the screen turns off."),
		NULL,
		CP_MARK("power energy screen off monitor sleep dpms blank battery") },
	{ "mouse", CP_MARK("Keyboard and mouse"), CP_MARK("Mouse and touchpad"),
		CP_MARK("Pointer speed, clicking and scrolling; laptop touchpads and "
			"keys."),
		"/boot/system/preferences/Input",
		CP_MARK("mouse pointer touchpad acceleration scroll natural "
			"double-click click trackpad speed input") },
	{ "keyboard", CP_MARK("Keyboard and mouse"), CP_MARK("Keyboard"),
		CP_MARK("The keyboard layout, key repeat, and the shortcut key (Ctrl "
			"or Alt)."),
		"/boot/system/preferences/Keymap",
		CP_MARK("layout language keys keymap input method repeat qwerty "
			"azerty dvorak") },
	{ "shortcuts", CP_MARK("Keyboard and mouse"),
		CP_MARK("Keyboard shortcuts"),
		CP_MARK("Your own keyboard shortcuts for programs and actions."),
		"/boot/system/preferences/Shortcuts", CP_MARK("hotkeys keys") },
	// Network
	{ "network", CP_MARK("Network"), CP_MARK("Network"),
		CP_MARK("Connect to Wi-Fi or a wired network; addresses and network "
			"services."),
		"/boot/system/preferences/Network",
		CP_MARK("wifi wireless ethernet ip dns internet") },
	// Privacy
	// audit piece 10
	{ "mail", CP_MARK("Network"), CP_MARK("E-mail accounts"),
		CP_MARK("The accounts the mail daemon checks, how often, and its "
			"filters."),
		"/boot/system/preferences/E-mail",
		CP_MARK("email e-mail mail account imap pop smtp inbox") },
	{ "streaming", CP_MARK("Privacy"), CP_MARK("Streaming and privacy"),
		CP_MARK("Hide private things while you stream or record the "
			"screen."),
		"/boot/system/preferences/ScreenRecording",
		CP_MARK("stream obs twitch capture record privacy dnd hide streamer "
			"mode") },
	{ "screenrecording", CP_MARK("Privacy"), CP_MARK("Screen recording"),
		CP_MARK("Which applications may record the screen."),
		"/boot/system/preferences/ScreenRecording",
		CP_MARK("capture permission recording") },
	// Appearance
	{ "appearance", CP_MARK("Appearance"), CP_MARK("Appearance"),
		CP_MARK("Colours, fonts, and the look of windows and scroll bars."),
		"/boot/system/preferences/Appearance",
		CP_MARK("theme colour color font decorator dark light mode night "
			"accent style") },
	{ "workspaces", CP_MARK("Appearance"), CP_MARK("Windows and workspaces"),
		CP_MARK("Arrange windows side by side, and use several desktops "
			"(workspaces)."),
		NULL,
		CP_MARK("snap tile tiling zone layout grid workspace virtual desktop "
			"overview arrange " RENGA_DESKTOP_NAME_LOWER " window menu") },
	{ "backgrounds", CP_MARK("Appearance"), CP_MARK("Desktop background"),
		CP_MARK("The picture or colour behind your windows, for each "
			"workspace."),
		"/boot/system/preferences/Backgrounds",
		CP_MARK("wallpaper desktop image background backgrounds picture "
			"photo") },
	{ "screensaver", CP_MARK("Appearance"), CP_MARK("Screen saver"),
		CP_MARK("When the screen saver starts and which one runs; its "
			"password and screen corners."),
		"/boot/system/preferences/ScreenSaver",
		CP_MARK("blank lock screensaver password idle timeout") },
	// Desktop and taskbar
	{ "deskbar", CP_MARK("Desktop and taskbar"), CP_MARK("Deskbar"),
		CP_MARK("Deskbar is Renga's taskbar: the main menu, running programs "
			"and the clock. Its options."),
		"/boot/system/preferences/Deskbar", CP_MARK("taskbar panel menu") },
	{ "tracker", CP_MARK("Desktop and taskbar"), CP_MARK("Files and desktop"),
		CP_MARK("Tracker is Renga's file manager, which shows your files and "
			"the desktop. Its options."),
		"/boot/system/preferences/Tracker",
		CP_MARK("tracker files folders desktop file manager explorer "
			"finder") },
	{ "notifications", CP_MARK("Desktop and taskbar"),
		CP_MARK("Notifications"),
		CP_MARK("Which applications may show notifications, and for how "
			"long."),
		"/boot/system/preferences/Notifications",
		CP_MARK("alerts popup dnd do not disturb quiet") },
	// System
	{ "software", CP_MARK("System"), CP_MARK("Software and updates"),
		CP_MARK("Updates, installing software, and where software comes "
			"from."),
		"/boot/system/preferences/Repositories",
		CP_MARK("packages update updates upgrade repository repositories "
			"haikudepot install uninstall apps store softwareupdater "
			"system") },
	{ "boot", CP_MARK("System"), CP_MARK("Startup and recovery"),
		CP_MARK("Go back to an earlier version of the system, recover from "
			"failed starts, and the start-up menu."),
		"/boot/system/preferences/BootMenu",
		CP_MARK("restore rollback recovery startup start-up boot menu "
			"windows dual") },
	{ "time", CP_MARK("System"), CP_MARK("Date and time"),
		CP_MARK("Time zone, date and time, and setting the clock from the "
			"internet."),
		"/boot/system/preferences/Time",
		CP_MARK("clock timezone time zone ntp date sync") },
	{ "locale", CP_MARK("System"), CP_MARK("Language and region"),
		CP_MARK("The language of Renga, and how dates, times, numbers and "
			"money are shown."),
		"/boot/system/preferences/Locale",
		CP_MARK("language region country format translation") },
	{ "storage", CP_MARK("System"), CP_MARK("Storage and memory"),
		CP_MARK("Disk space used as extra memory (the swap file), and "
			"which disks are mounted."),
		"/boot/system/preferences/VirtualMemory",
		CP_MARK("swap memory virtual storage mount disk usb drive volume "
			"eject") },
	// audit piece 10
	{ "filetypes", CP_MARK("System"), CP_MARK("File types and translators"),
		CP_MARK("Which program opens each kind of file, and the translators "
			"that read and write image and other formats."),
		"/boot/system/preferences/FileTypes",
		CP_MARK("file type mime extension open with translator format") },
	{ "renguin", CP_MARK("System"), CP_MARK("Linux programs (Renguin)"),
		CP_MARK("Run Linux programs on Renga: install, update and "
			"troubleshoot them."),
		"/boot/system/apps/RenguinManager",
		CP_MARK("linux renguin chrome alpine apk trace compatibility") },
	// Help
	{ "welcome", CP_MARK("Help"), CP_MARK("Welcome tour"),
		CP_MARK("The tour shown at first login: network, drivers, software, "
			"Linux programs, gamepads and the shortcut key."),
		"/boot/system/apps/Welcome",
		CP_MARK("welcome tour setup first start getting started") },
	{ "doctor", CP_MARK("Help"), CP_MARK("Report a problem"),
		CP_MARK("Renga Doctor collects your hardware, drivers, logs and crash "
			"reports into one file you can attach to a bug report."),
		"/boot/system/apps/RengaDoctor",
		CP_MARK("doctor bug report diagnostics logs crash support problem "
			"help feedback hardware") },
};


/*!	Former page ids (before the audit's tree, decision 2) and the page
	each now opens.
*/
static const struct {
	const char*	alias;
	const char*	id;
} kAliases[] = {
	{ "input", "mouse" },
	{ "keymap", "keyboard" },
	{ "memory", "storage" },
};


/*!	\a text in the running program's language (the English text when the
	catalog has none); NULL and "" unchanged.
*/
static inline const char*
tr(const char* text)
{
	if (text == NULL || text[0] == '\0')
		return text;
	return B_TRANSLATE_NOCOLLECT_CONTEXT(text, "ControlPanelIndex");
}


struct SettingInfo {
	const char*	page;
	const char*	name;
	const char*	synonyms;
	const char*	action;
		// the button for the setting on a page that opens another program
		// (Control Panel audit, decision 5): labelled with the setting, not
		// with the program; NULL on pages with their own controls
	const char*	program;
		// the program the button opens; NULL for the page's program
};


static const SettingInfo kSettings[] = {
	{ "displays", CP_MARK("Display arrangement"),
		CP_MARK("multi monitor position") },
	{ "displays", CP_MARK("Resolution and refresh rate"), CP_MARK("hz mode") },
	{ "displays", CP_MARK("Scale"), CP_MARK("hidpi zoom") },
	{ "displays", CP_MARK("Rotation"), CP_MARK("portrait") },
	{ "displays", CP_MARK("Variable refresh rate (VRR)"),
		CP_MARK("freesync gsync") },
	{ "displays", CP_MARK("Tear-free drawing"),
		CP_MARK("tearing vsync vertical sync frame") },
	{ "displays", CP_MARK("HDR"), CP_MARK("high dynamic range") },
	{ "displays", CP_MARK("Brightness"), CP_MARK("backlight dim") },
	{ "displays", CP_MARK("Hardware video decoding"),
		CP_MARK("video acceleration gpu decode vaapi nvdec codec") },
	{ "displays", CP_MARK("Graphics card information"),
		CP_MARK("gpu nvidia quasar driver") },
	{ "audio", CP_MARK("Output device"), CP_MARK("speakers headphones hdmi") },
	{ "audio", CP_MARK("Input device"), CP_MARK("microphone mic") },
	{ "audio", CP_MARK("Application volumes"), CP_MARK("per app mixer") },
	{ "audio", CP_MARK("Also play on"), CP_MARK("several outputs mirror") },
	{ "audio", CP_MARK("Low-latency audio"),
		CP_MARK("latency games emulators") },
	{ "gamepads", CP_MARK("Gamepad mapping"), CP_MARK("buttons remap"),
		CP_MARK("Change what the buttons do" B_UTF8_ELLIPSIS) },
	{ "gamepads", CP_MARK("Test a gamepad"), CP_MARK("tester"),
		CP_MARK("Test a gamepad" B_UTF8_ELLIPSIS) },
	{ "gamepads", CP_MARK("Player numbers"), CP_MARK("player lights"),
		CP_MARK("Set player numbers" B_UTF8_ELLIPSIS) },
	{ "devices", CP_MARK("Every device and its driver"),
		CP_MARK("hardware pci list") },
	{ "devices", CP_MARK("Linux drivers"), CP_MARK("linuxkpi") },
	{ "devices", CP_MARK("Wi-Fi statistics"), CP_MARK("throughput speed") },
	{ "devices", CP_MARK("Change driver"),
		CP_MARK("choose switch alternative use driver") },
	{ "devices", CP_MARK("Disable a device"),
		CP_MARK("turn off device no driver") },
	{ "devices", CP_MARK("Reset all drivers"),
		CP_MARK("default drivers restore") },
	{ "devices", CP_MARK("Driver history"),
		CP_MARK("changes log reverted crashed") },
	// (piece 11: the Mouse page has these itself; touchpads stay in
	// Input, behind the page's button)
	{ "mouse", CP_MARK("Pointer speed"), CP_MARK("mouse acceleration") },
	{ "mouse", CP_MARK("Double-click speed"), CP_MARK("click double") },
	{ "mouse", CP_MARK("Primary button (left-handed mouse)"),
		CP_MARK("left handed swap buttons right") },
	{ "mouse", CP_MARK("Window focus follows the pointer"),
		CP_MARK("focus mode click raise") },
	{ "mouse", CP_MARK("Touchpad scrolling"),
		CP_MARK("scroll natural reverse direction trackpad tap") },
	// relay M-22 item c (PR #210): the laptop input drivers from RenkuOS,
	// switched on the Mouse page itself
	{ "mouse", CP_MARK("Synaptics touchpads over SMBus (InterTouch)"),
		CP_MARK("rmi4 smbus intertouch synaptics thinkpad touchpad "
			"trackpoint") },
	{ "mouse", CP_MARK("Precision Touchpads over I2C"),
		CP_MARK("ptp i2c hid multitouch gestures two finger touchpad") },
	{ "mouse", CP_MARK("Elan I2C touchpads"),
		CP_MARK("elan chromebook i2c touchpad") },
	{ "mouse", CP_MARK("ThinkPad Fn keys"),
		CP_MARK("thinkpad hotkeys volume brightness microphone mute fn "
			"lenovo") },
	// (piece 11: the Keyboard page has these itself)
	{ "keyboard", CP_MARK("Keyboard layout"),
		CP_MARK("keymap qwerty azerty dvorak language") },
	{ "keyboard", CP_MARK("Key repeat"), CP_MARK("delay rate") },
	{ "keyboard", CP_MARK("Edit single keys and modifier keys"),
		CP_MARK("keymap caps lock dead keys option") },
	// (piece 11: the Network page shows each connection and turns it on or
	// off; Wi-Fi networks, addresses and services stay in the Network
	// window, behind its button)
	{ "network", CP_MARK("Wi-Fi networks"), CP_MARK("ssid wireless") },
	{ "network", CP_MARK("Addresses and network services"),
		CP_MARK("ip dhcp dns ethernet wired") },
	{ "network", CP_MARK("Turn a network connection on or off"),
		CP_MARK("disable enable ethernet wifi offline airplane") },
	{ "network", CP_MARK("Connection status and address"),
		CP_MARK("connected ip cable link") },
	{ "streaming", CP_MARK("Streamer mode"), CP_MARK("streaming obs") },
	{ "streaming", CP_MARK("Hide notification content while streaming"),
		CP_MARK("notifications private") },
	{ "streaming", CP_MARK("Hold notifications while streaming"),
		CP_MARK("do not disturb dnd pause") },
	{ "streaming", CP_MARK("Hide windows from captures"),
		CP_MARK("screenshot recording private password") },
	{ "screenrecording", CP_MARK("Recording permissions"),
		CP_MARK("allow deny"),
		CP_MARK("Choose which applications may record" B_UTF8_ELLIPSIS) },
	{ "screenrecording", CP_MARK("Recording indicator"), CP_MARK("red dot"),
		CP_MARK("Change the recording indicator" B_UTF8_ELLIPSIS) },
	// (piece 11: the Notifications page has these itself; muting single
	// programs stays in the app, behind the page's button)
	{ "notifications", CP_MARK("Notification duration"), CP_MARK("timeout") },
	{ "notifications", CP_MARK("Where notifications appear"),
		CP_MARK("position corner width") },
	{ "notifications", CP_MARK("Allowed applications"),
		CP_MARK("block mute") },
	{ "notifications", CP_MARK("D-Bus services for Linux programs"),
		CP_MARK("dbus session bus linux ported programs") },
	{ "workspaces", CP_MARK("Snap layouts"),
		CP_MARK("snap zones tile drag grid") },
	{ "workspaces", CP_MARK("Zone editor"), CP_MARK("custom layout zones") },
	{ "workspaces", CP_MARK("Zone shortcuts"), CP_MARK("keyboard snap keys") },
	{ "workspaces", CP_MARK("Window menu on the tab"),
		CP_MARK("move to workspace right click") },
	{ "workspaces", CP_MARK("Per-application window rules"),
		CP_MARK("rule zone open") },
	{ "workspaces", CP_MARK("Saved window arrangements"),
		CP_MARK("restore positions") },
	{ "workspaces", CP_MARK("Workspace names"), CP_MARK("label desktop") },
	{ "workspaces", CP_MARK("Number of workspaces"),
		CP_MARK("virtual desktops count add remove") },
	{ "workspaces", CP_MARK("Workspace columns and rows"),
		CP_MARK("grid layout virtual desktops") },
	{ "workspaces", CP_MARK("Workspace switcher in the Deskbar"),
		CP_MARK("plus add") },
	{ "workspaces", CP_MARK("Workspaces overview"), CP_MARK("expose all") },
	{ "workspaces", CP_MARK("Saved workspace sets"), CP_MARK("profiles") },
	{ "boot", CP_MARK("System restore points"),
		CP_MARK("rollback undo update") },
	{ "boot", CP_MARK("Automatic recovery after failed starts"),
		CP_MARK("boot counting safe mode") },
	{ "boot", CP_MARK("Restart into another system"),
		CP_MARK("windows dual boot") },
	{ "boot", CP_MARK("Boot menu timeout"), CP_MARK("countdown") },
	{ "boot", CP_MARK("Show the boot menu at every start"),
		CP_MARK("boot menu always shift space startup") },
	{ "boot", CP_MARK("Show the system on each volume"),
		CP_MARK("select boot volume haiku renga") },
	{ "displays", CP_MARK("Write only changed pixels to the screen"),
		CP_MARK("vesa framebuffer speed fast copy") },
	{ "boot", CP_MARK("Native resolution at start"),
		CP_MARK("edid monitor resolution vesa framebuffer gop") },
	{ "boot", CP_MARK("Default system"), CP_MARK("windows dual boot") },
	// (piece 11: the "Software and updates" page has these itself; adding,
	// removing or turning off repositories stays in the Repositories
	// window, behind its button)
	{ "software", CP_MARK("Check for updates"), CP_MARK("upgrade") },
	{ "software", CP_MARK("Get more software"),
		CP_MARK("install apps store haikudepot") },
	{ "software", CP_MARK("Repositories"),
		CP_MARK("sources renga haikuports") },
	{ "software", CP_MARK("Protect Renga's packages from replacement"),
		CP_MARK("protect renga packages haikuports replace boundary guard") },
	{ "boot", CP_MARK("Keep restore points made before replacing Renga "
			"packages"),
		CP_MARK("remove delete restore point renga replace") },
	{ "doctor", CP_MARK("Collect a hardware report"),
		CP_MARK("renga doctor bug"),
		CP_MARK("Collect a report" B_UTF8_ELLIPSIS) },
	{ "welcome", CP_MARK("Show the welcome tour again"),
		CP_MARK("tour first login open"),
		CP_MARK("Show the welcome tour again" B_UTF8_ELLIPSIS) },
	// (piece 11: the "Date and time" page shows the zone and sets the
	// clock from the internet; choosing the date, time and zone stays in
	// the Time window, behind its button)
	{ "time", CP_MARK("Date and time"), CP_MARK("day clock set") },
	{ "time", CP_MARK("Time zone"), CP_MARK("clock") },
	{ "time", CP_MARK("Synchronize the clock"), CP_MARK("ntp internet time") },
	{ "time", CP_MARK("Hardware clock in UTC or local time"),
		CP_MARK("rtc bios gmt dual boot linux windows") },
	{ "time", CP_MARK("Clock in the Deskbar"),
		CP_MARK("seconds day of week time zone show hide") },
	// (A-25: the Locale page has the language, the formats, the 24-hour
	// clock and translated names; the fallback languages stay in Locale)
	{ "locale", CP_MARK("Language"), CP_MARK("translation") },
	{ "locale", CP_MARK("Formats for dates, times, numbers and money"),
		CP_MARK("format currency decimal region country") },
	{ "locale", CP_MARK("24-hour clock"),
		CP_MARK("12-hour am pm time format") },
	{ "locale", CP_MARK("Program and folder names in my language"),
		CP_MARK("translate names deskbar tracker") },
	// (Q-23: the Appearance page has the text size, window borders,
	// scroll bar arrows and LCD smoothing; colours, fonts and the controls'
	// look stay in the Appearance window, behind its button)
	{ "appearance", CP_MARK("Colours"), CP_MARK("colors theme") },
	{ "appearance", CP_MARK("Fonts"), CP_MARK("typeface family") },
	{ "appearance", CP_MARK("Text size"),
		CP_MARK("font size bigger smaller larger points") },
	// (relay A-25: Kasen's window settings get their own entries with
	// their controls; until then their words find the "Windows" section)
	{ "appearance", CP_MARK("Window borders and scroll bars"),
		CP_MARK("decorator controls look style arrows shadows rounded "
			"corners transparency animations kasen") },
	{ "appearance", CP_MARK("Smooth text for LCD screens"),
		CP_MARK("subpixel antialiasing cleartype font rendering") },
	// (Kasen phase 2, PR #224: Appearance's Compositor tab)
	{ "appearance", CP_MARK("Composited desktop"),
		CP_MARK("compositor shadow rounded corners transparent "
			"see-through") },
	{ "keyboard", CP_MARK("Shortcut key (Ctrl or Alt)"),
		CP_MARK("command control") },
	// (A-25: the Desktop background page has these; a picture for each
	// workspace and folder backgrounds stay in Backgrounds)
	{ "backgrounds", CP_MARK("Desktop background"),
		CP_MARK("wallpaper picture image") },
	{ "backgrounds", CP_MARK("Desktop colour"),
		CP_MARK("background color") },
	{ "backgrounds", CP_MARK("Outline icon labels"),
		CP_MARK("desktop text readable") },
	{ "shortcuts", CP_MARK("Keyboard shortcuts"), CP_MARK("hotkeys"),
		CP_MARK("Add or change keyboard shortcuts" B_UTF8_ELLIPSIS) },
	{ "storage", CP_MARK("Swap file"), CP_MARK("virtual memory size") },
	{ "storage", CP_MARK("Mount disks when they are connected"),
		CP_MARK("automount usb removable") },
	{ "storage", CP_MARK("Disks mounted when Renga starts"),
		CP_MARK("automount boot startup volumes") },
	// (A-25: the System sounds page has the sound of each event and
	// turns them all off and on)
	{ "sounds", CP_MARK("Sound for each event"),
		CP_MARK("alert beep event start-up") },
	{ "sounds", CP_MARK("Turn event sounds off"),
		CP_MARK("mute silence quiet") },
	{ "printers", CP_MARK("Add a printer"), CP_MARK("new install"),
		CP_MARK("Add a printer" B_UTF8_ELLIPSIS) },
	{ "printers", CP_MARK("Default printer"), CP_MARK("main"),
		CP_MARK("Choose the default printer" B_UTF8_ELLIPSIS) },
	{ "printers", CP_MARK("Print a test page"), CP_MARK("check"),
		CP_MARK("Print a test page" B_UTF8_ELLIPSIS) },
	// (A-25: the Screen saver page has when it starts and which one runs;
	// a password and screen corners stay in ScreenSaver)
	{ "screensaver", CP_MARK("Start after"),
		CP_MARK("idle minutes never off") },
	{ "screensaver", CP_MARK("Which screen saver"),
		CP_MARK("module blackness animation") },
	{ "power", CP_MARK("Turn the screen off"),
		CP_MARK("monitor off energy blank dpms sleep") },
	{ "mail", CP_MARK("E-mail accounts"), CP_MARK("add account imap pop"),
		CP_MARK("Add or change e-mail accounts" B_UTF8_ELLIPSIS) },
	{ "mail", CP_MARK("How often to check for new mail"),
		CP_MARK("interval check fetch"),
		CP_MARK("Change how often mail is checked" B_UTF8_ELLIPSIS) },
	{ "filetypes", CP_MARK("What opens each kind of file"),
		CP_MARK("mime type open with application"),
		CP_MARK("Change file types" B_UTF8_ELLIPSIS) },
	{ "filetypes", CP_MARK("Translators"),
		CP_MARK("image formats datatranslations convert"),
		CP_MARK("Change the translators' settings" B_UTF8_ELLIPSIS),
		"/boot/system/preferences/DataTranslations" },
	{ "screensaver", CP_MARK("Ask for a password"), CP_MARK("lock") },
	{ "screensaver", CP_MARK("Screen corners"), CP_MARK("hot corner") },
	{ "renguin", CP_MARK("Linux programs"), CP_MARK("linux compatibility") },
	{ "renguin", CP_MARK("Wayland programs"), CP_MARK("wayland compositor") },
	{ "renguin", CP_MARK("Run X11 programs"), CP_MARK("xwayland x11 xorg") },
	{ "renguin", CP_MARK("Linux root"), CP_MARK("alpine download setup") },
	{ "renguin", CP_MARK("Update Linux packages"), CP_MARK("apk upgrade") },
	{ "renguin", CP_MARK("Trace a Linux program"),
		CP_MARK("diagnostics strace debug") },
	{ "bluetooth", CP_MARK("Bluetooth devices"), CP_MARK("pairing"),
		CP_MARK("Connect a Bluetooth device" B_UTF8_ELLIPSIS) },
	// (piece 11: the Deskbar page has these itself; recent items' counts
	// and the icon size stay in the Deskbar's window, behind its button)
	{ "deskbar", CP_MARK("Search in the Deskbar menu"),
		CP_MARK("find launcher start apps run") },
	{ "deskbar", CP_MARK("Calculator and unit conversion in the search"),
		CP_MARK("calculate math convert units") },
	{ "deskbar", CP_MARK("Find files by name in the search"),
		CP_MARK("query files") },
	{ "deskbar", CP_MARK("Restart into in the Shutdown menu"),
		CP_MARK("reboot boot menu restore point windows") },
	{ "deskbar", CP_MARK("Recent documents in application menus"),
		CP_MARK("jump list recent files") },
	{ "deskbar", CP_MARK("Where the Deskbar is"),
		CP_MARK("position top bottom corner location") },
	{ "deskbar", CP_MARK("Hide the Deskbar automatically"),
		CP_MARK("auto hide always on top raise") },
	{ "deskbar", CP_MARK("Sort running programs"),
		CP_MARK("applications order tracker first expander") },
	{ "deskbar", CP_MARK("Recent items in the Deskbar menu"),
		CP_MARK("recent documents folders applications count") },
	// (piece 11: the "Files and desktop" page has these itself; the space
	// bar colours stay in Tracker's window, behind its button)
	{ "tracker", CP_MARK("Show folder sizes"),
		CP_MARK("size column disk usage") },
	{ "tracker", CP_MARK("Keep both when names collide"),
		CP_MARK("replace copy conflict duplicate") },
	{ "tracker", CP_MARK("Open Terminal here"),
		CP_MARK("shell command line folder") },
	{ "tracker", CP_MARK("Quick Look with the space bar"),
		CP_MARK("preview space") },
	{ "tracker", CP_MARK("Rename several items at once"),
		CP_MARK("batch rename multiple") },
	{ "tracker", CP_MARK("Type to filter"),
		CP_MARK("type ahead filtering search") },
	{ "tracker", CP_MARK("Hidden files"),
		CP_MARK("dot files dotfiles show hide") },
	{ "tracker", CP_MARK("Disks and volumes on the desktop"),
		CP_MARK("drives icons mount desktop shared") },
	{ "tracker", CP_MARK("Open folders in the same window"),
		CP_MARK("single window navigation navigator browse") },
	{ "tracker", CP_MARK("Thumbnails of pictures"),
		CP_MARK("image preview icons") },
	{ "tracker", CP_MARK("How full volumes are"),
		CP_MARK("space bar disk usage free") },
};


/*!	The page with \a id, or with the id that \a id was before the audit's
	tree (kAliases); NULL if there is none.
*/
static inline const PageInfo*
find_page(const char* id)
{
	if (id == NULL)
		return NULL;
	for (size_t i = 0; i < sizeof(kAliases) / sizeof(kAliases[0]); i++) {
		if (strcmp(kAliases[i].alias, id) == 0) {
			id = kAliases[i].id;
			break;
		}
	}
	for (size_t i = 0; i < sizeof(kPages) / sizeof(kPages[0]); i++) {
		if (strcmp(kPages[i].id, id) == 0)
			return &kPages[i];
	}
	return NULL;
}


/*!	The words of \a text, lower case, split at anything that is not a
	letter or digit; and each word joined with the one or two after it, so
	that "screensaver" finds "screen saver" and "wifi" finds "Wi-Fi".
*/
static inline std::vector<std::string>
index_words(const char* text)
{
	std::vector<std::string> words;
	if (text == NULL)
		return words;
	std::string current;
	for (const char* p = text; ; p++) {
		unsigned char c = (unsigned char)*p;
		if (c != '\0' && (isalnum(c) || c >= 0x80))
			current += (char)tolower(c);
		else {
			if (!current.empty())
				words.push_back(current);
			current.clear();
			if (c == '\0')
				break;
		}
	}
	size_t count = words.size();
	for (size_t i = 0; i + 1 < count; i++) {
		words.push_back(words[i] + words[i + 1]);
		if (i + 2 < count)
			words.push_back(words[i] + words[i + 1] + words[i + 2]);
	}
	return words;
}


//! Whether a word of \a haystack starts with \a needle ("date" does not
//! match "update", "wall" matches "wallpaper").
static inline bool
matches_word(const char* haystack, const std::string& needle)
{
	std::vector<std::string> words = index_words(haystack);
	for (size_t i = 0; i < words.size(); i++) {
		if (words[i].compare(0, needle.size(), needle) == 0)
			return true;
	}
	return false;
}


//! The words a newcomer types around what they look for.
static inline bool
is_filler(const std::string& word)
{
	static const char* const kFiller[] = {
		"a", "add", "an", "and", "change", "do", "for", "how", "i", "in",
		"make", "my", "of", "off", "on", "set", "setting", "settings", "the",
		"to", "turn", "want", "where", "with"
	};
	for (size_t i = 0; i < sizeof(kFiller) / sizeof(kFiller[0]); i++) {
		if (word == kFiller[i])
			return true;
	}
	return false;
}


/*!	The words of a query, without filler words; when only filler words
	were typed ("turn off"), they are kept.
*/
static inline std::vector<std::string>
query_words(const char* text)
{
	std::vector<std::string> all;
	std::string current;
	for (const char* p = text; ; p++) {
		unsigned char c = (unsigned char)*p;
		if (c == ' ' || c == '\t' || c == '\0') {
			if (!current.empty())
				all.push_back(current);
			current.clear();
			if (c == '\0')
				break;
		} else if (isalnum(c) || c >= 0x80)
			current += (char)tolower(c);
			// "Wi-Fi" is typed as one word: "wifi"
	}
	std::vector<std::string> words;
	for (size_t i = 0; i < all.size(); i++) {
		if (!is_filler(all[i]))
			words.push_back(all[i]);
	}
	return words.empty() ? all : words;
}


/*!	\a word starts a word of \a text in English or in the running
	program's language (review 2: a translated Control Panel is searched in
	its own words, and the English ones still work).
*/
static inline bool
matches_both(const char* text, const std::string& word)
{
	if (matches_word(text, word))
		return true;
	const char* translated = tr(text);
	return translated != text && translated != NULL
		&& strcmp(translated, text) != 0 && matches_word(translated, word);
}


/*!	The settings and pages matching \a text, best first (Control Panel
	audit, docs/design/control-panel-audit.md, decision 4). Every word of
	the query (filler words like "change" or "turn" left out) must start a
	word of the setting's name or synonyms, or of its page's title,
	synonyms or description. A setting is listed only when at least one
	word matched the setting itself; a page whose own text matches every
	word is listed as the page. Results are ranked: a match in a setting's
	name counts most, then its synonyms, the page title, the page's
	synonyms and description.
*/
static inline std::vector<std::pair<const PageInfo*, std::string> >
search(const char* text)
{
	std::vector<std::pair<const PageInfo*, std::string> > results;
	std::vector<std::string> words = query_words(text);
	if (words.empty())
		return results;

	struct Hit {
		int score;
		size_t order;
		const PageInfo* page;
		std::string name;
	};
	std::vector<Hit> hits;
	for (size_t i = 0; i < sizeof(kPages) / sizeof(kPages[0]); i++) {
		const PageInfo& page = kPages[i];
		// a page that matches every word with its own text weighs as a
		// setting would ("keyboard layout" is the Keymap page first, not a
		// setting elsewhere that matched only "keyboard")
		int pageScore = 0;
		bool pageMatches = true;
		for (size_t w = 0; w < words.size(); w++) {
			int score = 0;
			if (matches_both(page.title, words[w]))
				score = 5;
			else if (matches_both(page.synonyms, words[w]))
				score = 4;
			else if (matches_both(page.description, words[w]))
				score = 2;
			if (score == 0)
				pageMatches = false;
			pageScore += score;
		}
		bool listed = false;
		for (size_t s = 0; s < sizeof(kSettings) / sizeof(kSettings[0]);
				s++) {
			const SettingInfo& setting = kSettings[s];
			if (strcmp(setting.page, page.id) != 0)
				continue;
			bool matches = true;
			bool own = false;
			int score = 0;
			for (size_t w = 0; w < words.size() && matches; w++) {
				if (matches_both(setting.name, words[w])) {
					score += 5;
					own = true;
				} else if (matches_both(setting.synonyms, words[w])) {
					score += 4;
					own = true;
				} else if (matches_both(page.title, words[w]))
					score += 3;
				else if (matches_both(page.synonyms, words[w]))
					score += 2;
				else if (matches_both(page.description, words[w]))
					score += 1;
				else
					matches = false;
			}
			if (matches && own) {
				Hit hit = { score, hits.size(), &page,
					std::string(tr(setting.name)) };
				hits.push_back(hit);
				listed = true;
			}
		}
		if (pageMatches && !listed) {
			// the page itself, ranked with what its own text matched
			Hit hit = { pageScore, hits.size(), &page,
				std::string(tr(page.title)) };
			hits.push_back(hit);
		}
	}
	std::stable_sort(hits.begin(), hits.end(),
		[](const Hit& a, const Hit& b) { return a.score > b.score; });
	for (size_t i = 0; i < hits.size(); i++)
		results.push_back(std::make_pair(hits[i].page, hits[i].name));
	return results;
}


}	// namespace ControlPanelIndex


#endif	// _CONTROL_PANEL_INDEX_H
