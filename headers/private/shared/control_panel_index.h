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


static const PageInfo kPages[] = {
	{ "displays", "Hardware", "Displays",
		"Arrangement, resolution, refresh rate, scale, rotation and the "
		"graphics card.", "/boot/system/preferences/Screen",
		"screen monitor resolution refresh display gpu graphics scaling dpi "
		"brightness" },
	{ "audio", "Hardware", "Audio",
		"Outputs, inputs, per-application volume and routing.",
		"/boot/system/preferences/Audio",
		"sound speakers headphones microphone volume" },
	{ "gamepads", "Hardware", "Gamepads",
		"Controllers, their mapping, tests and player numbers.",
		"/boot/system/preferences/Gamepads",
		"controller joystick xbox dualsense 8bitdo switch pad" },
	{ "devices", "Hardware", "Devices and drivers",
		"Every device, the driver that runs it and why; choose another.",
		"/boot/system/apps/LinuxKPIManager",
		"linuxkpi driver wifi wireless hardware device choose switch" },
	{ "input", "Hardware", "Mouse, keyboard and touchpad",
		"Pointer speed and acceleration, keyboard repeat.",
		"/boot/system/preferences/Input",
		"mouse pointer touchpad keyboard repeat acceleration scroll natural "
		"double-click click trackpad speed" },
	{ "keymap", "Hardware", "Keymap", "The keyboard layout.",
		"/boot/system/preferences/Keymap", "layout language keys keyboard "
		"input method switch qwerty azerty dvorak" },
	{ "network", "Network", "Network",
		"Wi-Fi, Ethernet, addresses and services.",
		"/boot/system/preferences/Network",
		"wifi wireless ethernet ip dns internet" },
	{ "streaming", "Privacy", "Streaming and privacy",
		"Streamer mode and windows hidden from captures.",
		"/boot/system/preferences/ScreenRecording",
		"stream obs twitch capture record privacy dnd hide" },
	{ "screenrecording", "Privacy", "Screen recording",
		"Which applications may record the screen.",
		"/boot/system/preferences/ScreenRecording",
		"capture permission recording" },
	{ "notifications", "System", "Notifications",
		"Which applications may show notifications, and for how long.",
		"/boot/system/preferences/Notifications", "alerts popup dnd "
		"do not disturb quiet" },
	{ "boot", "System", "Boot and recovery",
		"Restore points, automatic recovery, the boot menu.",
		"/boot/system/preferences/BootMenu",
		"restore rollback recovery startup boot menu windows dual" },
	{ "software", "System", "Software and repositories",
		"Package repositories and updates.",
		"/boot/system/preferences/Repositories",
		"packages update updates upgrade repository haikudepot install "
		"uninstall apps store softwareupdater system" },
	{ "renguin", "System", "Linux programs (Renguin)",
		"The Linux compatibility layer, the Linux root and its packages, "
		"diagnostics.", "/boot/system/apps/RenguinManager",
		"linux renguin chrome alpine apk trace" },
	{ "doctor", "System", "Hardware report",
		"Renga Doctor: one report with the hardware, drivers, logs and "
		"crash reports, for a bug report.",
		"/boot/system/apps/RengaDoctor",
		"doctor bug report diagnostics logs crash support problem help "
		"feedback" },
	{ "welcome", "System", "Welcome",
		"The first-login tour: network, drivers, software, Linux programs, "
		"gamepads and the shortcut key.", "/boot/system/apps/Welcome",
		"welcome tour setup first start getting started" },
	{ "time", "System", "Date and time", "Time zone, clock and time sync.",
		"/boot/system/preferences/Time", "clock timezone time zone ntp date" },
	{ "locale", "System", "Language and region",
		"Language, formats and translations.",
		"/boot/system/preferences/Locale",
		"language region country format translation" },
	{ "memory", "System", "Virtual memory", "The swap file.",
		"/boot/system/preferences/VirtualMemory", "swap memory" },
	{ "appearance", "Appearance", "Appearance",
		"Colours, fonts, the window style and scroll bars.",
		"/boot/system/preferences/Appearance",
		"theme colour color font decorator dark light mode night accent" },
	{ "workspaces", "Appearance", "Windows and workspaces",
		"Snap layouts, the window menu, workspaces and their names.",
		NULL,
		"snap tile tiling zone layout grid workspace virtual desktop "
		"overview arrange " RENGA_DESKTOP_NAME_LOWER " window menu" },
	{ "backgrounds", "Appearance", "Backgrounds",
		"The desktop background of each workspace.",
		"/boot/system/preferences/Backgrounds", "wallpaper desktop image "
		"background picture photo" },
	{ "deskbar", "Appearance", "Deskbar", "Deskbar's menu and options.",
		"/boot/system/preferences/Deskbar", "taskbar panel menu" },
	{ "tracker", "Appearance", "Tracker", "File manager options.",
		"/boot/system/preferences/Tracker", "files folders desktop "
		"file manager explorer finder" },
	{ "shortcuts", "Appearance", "Shortcuts", "Keyboard shortcuts.",
		"/boot/system/preferences/Shortcuts", "hotkeys keys" },
	{ "screensaver", "Appearance", "Screen saver",
		"The screen saver and its timeout.",
		"/boot/system/preferences/ScreenSaver", "blank lock screensaver "
		"password idle sleep monitor off energy" },
	{ "sounds", "Appearance", "Sounds", "The system's sound events.",
		"/boot/system/preferences/Sounds", "beep events alerts mute "
		"system sound silence" },
	{ "printers", "Hardware", "Printers", "Printers and their drivers.",
		"/boot/system/preferences/Printers", "print printer add" },
	{ "bluetooth", "Hardware", "Bluetooth", "Bluetooth devices.",
		"/boot/system/preferences/Bluetooth", "wireless headset pairing" },
};


struct SettingInfo {
	const char*	page;
	const char*	name;
	const char*	synonyms;
};


static const SettingInfo kSettings[] = {
	{ "displays", "Display arrangement", "multi monitor position" },
	{ "displays", "Resolution and refresh rate", "hz mode" },
	{ "displays", "Scale", "hidpi zoom" },
	{ "displays", "Rotation", "portrait" },
	{ "displays", "Variable refresh rate (VRR)", "freesync gsync" },
	{ "displays", "HDR", "high dynamic range" },
	{ "displays", "Wayland programs", "wayland compositor" },
	{ "displays", "Workspaces", "virtual desktops" },
	{ "displays", "Graphics card information", "gpu nvidia quasar driver" },
	{ "audio", "Output device", "speakers headphones hdmi" },
	{ "audio", "Input device", "microphone mic" },
	{ "audio", "Application volumes", "per app mixer" },
	{ "audio", "Also play on", "several outputs mirror" },
	{ "audio", "Low-latency audio", "latency games emulators" },
	{ "gamepads", "Gamepad mapping", "buttons remap" },
	{ "gamepads", "Test a gamepad", "tester" },
	{ "gamepads", "Player numbers", "player lights" },
	{ "devices", "Every device and its driver", "hardware pci list" },
	{ "devices", "Linux drivers", "linuxkpi" },
	{ "devices", "Wi-Fi statistics", "throughput speed" },
	{ "devices", "Change driver", "choose switch alternative use driver" },
	{ "devices", "Disable a device", "turn off device no driver" },
	{ "devices", "Reset all drivers", "default drivers restore" },
	{ "devices", "Driver history", "changes log reverted crashed" },
	{ "input", "Pointer speed", "mouse acceleration" },
	{ "input", "Key repeat", "keyboard delay" },
	{ "network", "Wi-Fi networks", "ssid wireless" },
	{ "streaming", "Streamer mode", "streaming obs" },
	{ "streaming", "Hide notification content while streaming",
		"notifications private" },
	{ "streaming", "Hold notifications while streaming",
		"do not disturb dnd pause" },
	{ "streaming", "Hide windows from captures",
		"screenshot recording private password" },
	{ "screenrecording", "Recording permissions", "allow deny" },
	{ "screenrecording", "Recording indicator", "red dot" },
	{ "notifications", "Notification duration", "timeout" },
	{ "notifications", "Allowed applications", "block mute" },
	{ "workspaces", "Snap layouts", "snap zones tile drag grid" },
	{ "workspaces", "Zone editor", "custom layout zones" },
	{ "workspaces", "Zone shortcuts", "keyboard snap keys" },
	{ "workspaces", "Window menu on the tab", "move to workspace right click" },
	{ "workspaces", "Per-application window rules", "rule zone open" },
	{ "workspaces", "Saved window arrangements", "restore positions" },
	{ "workspaces", "Workspace names", "label desktop" },
	{ "workspaces", "Workspace switcher in the Deskbar", "plus add" },
	{ "workspaces", "Workspaces overview", "expose all" },
	{ "workspaces", "Saved workspace sets", "profiles" },
	{ "boot", "System restore points", "rollback undo update" },
	{ "boot", "Automatic recovery after failed starts",
		"boot counting safe mode" },
	{ "boot", "Restart into another system", "windows dual boot" },
	{ "boot", "Boot menu timeout", "countdown" },
	{ "displays", "Write only changed pixels to the screen", "vesa "
		"framebuffer speed fast copy" },
	{ "boot", "Native resolution at start", "edid monitor resolution vesa "
		"framebuffer gop" },
	{ "boot", "Default system", "windows dual boot" },
	{ "software", "Repositories", "sources renga haikuports" },
	// M-4 PR 5: the Renga package boundary's switch (Repositories)
	{ "software", "Protect Renga's packages from replacement",
		"protect renga packages haikuports replace boundary guard" },
	{ "boot", "Keep restore points made before replacing Renga packages",
		"remove delete restore point renga replace" },
	{ "doctor", "Collect a hardware report", "renga doctor bug" },
	{ "welcome", "Open the welcome again", "tour first login" },
	{ "time", "Time zone", "clock" },
	{ "time", "Synchronize the clock", "ntp internet time" },
	{ "locale", "Language", "translation" },
	{ "appearance", "Colours", "colors theme" },
	{ "appearance", "Fonts", "text size" },
	{ "keymap", "Shortcut key (Ctrl or Alt)", "command control" },
	{ "backgrounds", "Desktop background", "wallpaper" },
	{ "shortcuts", "Keyboard shortcuts", "hotkeys" },
	{ "memory", "Swap file", "virtual memory" },
	{ "renguin", "Linux programs", "linux compatibility" },
	{ "renguin", "Linux root", "alpine download setup" },
	{ "renguin", "Update Linux packages", "apk upgrade" },
	{ "renguin", "Trace a Linux program", "diagnostics strace debug" },
	{ "bluetooth", "Bluetooth devices", "pairing" },
	// batch 9 (F-41)
	{ "deskbar", "Search in the Deskbar menu", "find launcher start apps "
		"run" },
	{ "deskbar", "Calculator and unit conversion in the search",
		"calculate math convert units" },
	{ "deskbar", "Find files by name in the search", "query files" },
	{ "deskbar", "Restart into in the Shutdown menu", "reboot boot menu "
		"restore point windows" },
	{ "deskbar", "Recent documents in application menus", "jump list "
		"recent files" },
	// batch 9 (F-66)
	{ "tracker", "Show folder sizes", "size column disk usage" },
	{ "tracker", "Keep both when names collide", "replace copy conflict "
		"duplicate" },
	{ "tracker", "Open Terminal here", "shell command line folder" },
	{ "tracker", "Quick Look with the space bar", "preview space" },
	{ "tracker", "Rename several items at once", "batch rename multiple" },
	{ "tracker", "Type to filter", "type ahead filtering search" },
};


static inline const PageInfo*
find_page(const char* id)
{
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
			if (matches_word(page.title, words[w]))
				score = 5;
			else if (matches_word(page.synonyms, words[w]))
				score = 4;
			else if (matches_word(page.description, words[w]))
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
				if (matches_word(setting.name, words[w])) {
					score += 5;
					own = true;
				} else if (matches_word(setting.synonyms, words[w])) {
					score += 4;
					own = true;
				} else if (matches_word(page.title, words[w]))
					score += 3;
				else if (matches_word(page.synonyms, words[w]))
					score += 2;
				else if (matches_word(page.description, words[w]))
					score += 1;
				else
					matches = false;
			}
			if (matches && own) {
				Hit hit = { score, hits.size(), &page,
					std::string(setting.name) };
				hits.push_back(hit);
				listed = true;
			}
		}
		if (pageMatches && !listed) {
			// the page itself, ranked with what its own text matched
			Hit hit = { pageScore, hits.size(), &page,
				std::string(page.title) };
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
