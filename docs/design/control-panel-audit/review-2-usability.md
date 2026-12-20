# Control Panel review 2 of 3: usability and wording for a new user

Scope: findability, wording, flows and keyboard use, judged as someone coming from Windows, macOS or a Linux desktop who has never used Haiku. Placement, duplicates, looks and scaling are left to the other two reviews.
Inputs: all 28 screenshots at 100 % (`tour/screen-tour_100_*.png`), `src/apps/controlpanel/ControlPanel.cpp`, `WindowsPage.cpp`, `headers/private/shared/control_panel_index.h` (cited as `index.h`), `src/preferences/screen/DisplaysView.cpp`, and the settings inventory.
Search results below come from compiling `index.h`'s `search()` and running it on the words a newcomer would type.

Paths are relative to `src/apps/controlpanel/` unless stated otherwise.

---

## Ranked findings

### 1. Search fails on everyday words and returns false hits (high)

Evidence: `index.h:259-320`. Every word must match, and matching is a plain substring test (`strcasestr`). Page descriptions are not searched. Results are not ranked.

| A newcomer types | Result | Problem |
|---|---|---|
| change wallpaper | nothing | "change" matches nothing, so the whole query fails |
| add printer | nothing | same cause |
| keyboard layout | Zone shortcuts (Windows page) | The Keymap page is not found: "keyboard" is not in its title or synonyms (`index.h:67-68`) |
| screensaver (one word) | nothing | Only "screen saver" works |
| dark mode, dark | nothing | — |
| turn off sound, system sounds, mute | nothing, or "mute" → Notifications | The Sounds page has no "mute", "off" or "system" synonyms |
| update system | System restore points | The update path is not reached |
| software update | Repositories | The update path is not reached |
| install software, uninstall, apps | nothing, or Deskbar search | — |
| default apps, open with, file types | nothing | FileTypes has no page (inventory §2) |
| startup apps, autostart, login items | nothing | — |
| startup | seven Boot entries | The newcomer means programs that start at login |
| power, sleep, battery, brightness | nothing | — |
| file manager | nothing | The Tracker description says "File manager options", but descriptions are not searched |
| scroll, scaling | nothing | — |
| date | Boot, Software and Renguin entries before Date and time | Substring match: "up**date**" |
| lock | Notifications "block", Time "clock" | Substring match |
| theme | also "Shortcut key (Ctrl or Alt)" | A page match lists every setting on the page |
| wifi | "Every device and its driver" first, "Wi-Fi networks" fourth | Results follow table order, not relevance |
| resolution | 11 results, including HDR and VRR | A page match lists every setting on the page |

Fix (`index.h` `search()`):
- Match on word starts, not substrings anywhere: "date" must not match "update".
- Drop filler words before matching: change, set, add, turn, on, off, my, the, how, to, a.
- Also search page descriptions.
- Rank results: setting-name match first, then page title, then synonyms. Show the setting rows for a page only when the setting itself matched.

Add these synonyms:
- keymap: `keyboard layout input method switch qwerty azerty dvorak language`
- screensaver: `screensaver lock password idle sleep monitor off energy`
- sounds: `mute off system sound beep alert silence`
- appearance: `dark light mode night theme accent`
- software: `update updates upgrade install uninstall app store haikudepot softwareupdater`
- input: `scroll natural double-click click trackpad speed`
- notifications: `do not disturb disturb quiet`
- displays: `scaling dpi brightness`
- tracker: `file manager explorer finder`
- time: `time zone`
- doctor: `problem help report bug feedback`

For tasks with no page yet (default apps, startup programs, power), add index entries that point to the closest existing tool. Section 6 lists them.

### 2. "List and launch" pages read like dead ends (high)

Evidence: `PreferencePage`, `ControlPanel.cpp:796-831`. Twenty-one of 28 pages are this kind, for example `screen-tour_100_backgrounds.png`, `_network.png`, `_appearance.png`, `_input.png` and `_time.png`.

Problems:
- The bullets look like settings or links, but they are plain text that does nothing when clicked. A newcomer who wants to change the wallpaper sees "• Desktop background" and clicks it.
- The button label is the program's file name: "Open ScreenRecording…", "Open VirtualMemory…", "Open RengaDoctor…", "Open Input…", "Open Locale…", "Open Time…", "Open Repositories…". These names are CamelCase, match no page title, and mean nothing to a newcomer (`ControlPanel.cpp:822`).
- Nothing says that a separate window will open. When it opens, the Control Panel stays behind it with the same static text.
- Keymap, Printers, Screen saver and Sounds have no bullets at all (`_keymap.png`, `_printers.png`, `_screensaver.png`, `_sounds.png`). They show a heading and one button.
- When the program is missing, the button is greyed out with no reason (`ControlPanel.cpp:825-826`).

Fix:
1. Short term:
   - Make each bullet a button or link that opens the program at that setting. Several programs already take `--page` options.
   - Label the main button "Open <page title> settings…", for example "Open date and time settings…".
   - Add one line under the separator: "These settings open in their own window."
   - When the program is missing, show "Not installed on this system." next to the greyed button.
2. Bullets for the four empty pages:
   - Keymap: "Keyboard layout", "Shortcut key (Ctrl or Alt)", "Switch between layouts"
   - Printers: "Add a printer", "Default printer", "Print a test page"
   - Screen saver: "Start after", "Turn the screen off", "Ask for a password", "Screen corners"
   - Sounds: "Sound for each event", "Turn event sounds off"
3. Long term: build the most-used pages in, as Audio already is. Order: Backgrounds, Network (Wi-Fi), Mouse/keyboard, Date and time, Language, Appearance.

### 3. Displays: a resolution change has no "keep or revert" safety (high)

Evidence: `src/preferences/screen/DisplaysView.cpp:581-604`. `_Apply()` calls `SetMode` or reloads the settings and does nothing more. There is no confirmation and no timed revert. Haiku's own Screen preference reverts after a countdown. In `_displays.png` the Apply button sits below the fold.

Other problems:
- Position, mirror and primary apply at once (`:758-790`), but resolution needs Apply. The page mixes two models without saying so.
- A newcomer who picks a mode the monitor cannot show is left with a black screen and no way back.

Fix:
- After Apply, show an alert: "Keep this resolution? The previous one returns in 15 seconds." with the buttons "Revert" and "Keep". Revert on timeout.
- Keep the Apply button next to the Resolution and Refresh rate menus.
- Alternative: apply on selection with the same countdown, and drop the Apply button.

### 4. Keyboard use is broken at the main entry point (high)

Evidence: `ControlPanel.cpp`.
- Search results use the selection message as the invoke message (`:1040-1041`). Pressing Down in the results list selects the first result, which opens its page at once and hides the results (`:1080-1086`, `_ShowPage` switches the card). Results cannot be browsed with the keyboard.
- The search field has no Enter action: Enter re-runs the search (`:980-981,1072`). Down does not move into the results. The results list comes after the sidebar in tab order, because it sits inside the cards.
- No view gets focus when the window opens (there is no `MakeFocus`). No shortcut focuses the search field (there is no `AddShortcut`).
- The category rows (Hardware, Network and so on) can be selected, but nothing happens: the page stays as it was while the category is highlighted (`:1076-1079`).
- The zone editor is mouse-only. `ZoneEditor` (`WindowsPage.cpp:80-136`) has neither `B_NAVIGABLE` nor `KeyDown`.
- Several text fields do nothing on Enter, because they have a NULL message: layout name, application signature, zone, arrangement and workspace set (`WindowsPage.cpp:302-344`).
- No page sets a default button, so Enter on a list-and-launch page does nothing.
- Probable, not verified: tabbing to a control below the fold does not scroll it into view. `PageScroller` (`:879-951`) has no focus tracking.

Fix:
- Use the selection message only to highlight. Invoke (Enter or double-click) opens the page.
- In the search field, Enter opens the first result and Down moves focus into the results.
- Focus the search field when the window opens. Add Cmd+F (shown as Ctrl+F or Alt+F, following the shortcut key) to focus it.
- Selecting a category row shows that category's first page, or the row cannot be selected.
- Make the "Open …" button the window's default button while its page is shown.
- Enter in each of these fields runs the matching button: Save layout, Add, Save window positions, Save set.
- Make the zone editor navigable: arrow keys move a cell cursor, Shift plus arrows extends the zone, Enter saves.
- Scroll the focused control into view (`PageScroller` follows `B_FOCUS` changes).

### 5. The sidebar order hides the most common tasks (medium-high)

Evidence: `ControlPanel.cpp:986-987`, `_displays.png`.
- The order is Hardware, Network, Privacy, System, Appearance. Appearance comes last and is cut off at 100 %, so wallpaper, colours, Deskbar, screen saver and sounds are all below the fold.
- The "Network" category holds one page, also called "Network".
- "Welcome" sits in System, between "Hardware report" and "Date and time".
- Sounds sits under Appearance, so a newcomer looking to turn a sound off checks Audio first. The other reviews cover placement; for findability, at least add the "mute/off" synonyms from item 1 and a "System sounds…" link on the Audio page.

Fix:
- Order the categories by how often people use them: Appearance (rename "Personalisation" or keep), Network, Hardware, Privacy, System.
- Show a one-page category as a single row with no header.
- Put "Welcome" at the very top or bottom, outside the categories, labelled "Welcome tour".

### 6. Common tasks with no page (medium-high)

| Task | Where a newcomer looks | Where it is | Fix |
|---|---|---|---|
| Pick default apps | "Default apps" page | FileTypes, which has no page (inventory §2) | Add a page "Default applications" with the bullets "Which application opens each file type" and the button "Open file type settings…" |
| Update the system | "Software and repositories", or a "Software update" item | SoftwareUpdater, not linked (inventory §3); the page only opens Repositories | On the Software page, add "Check for updates…" (SoftwareUpdater) and "Get more software…" (HaikuDepot). Description: "Updates, installing software and where it comes from." |
| Startup apps | "Startup" | none: `~/config/settings/boot/launch` | Add a bullet and index entry "Programs that start at login" with an "Open the folder…" button |
| Dark mode | Appearance | Appearance colours, with no preset | Add the "dark" synonyms; long term, a Light/Dark choice on the page |
| Power, sleep | — | PowerStatus only | Index entry pointing to Screen saver ("Turn the screen off") until a power page exists |
| E-mail accounts, data translators | — | No page | Index entries at least |

### 7. Page and setting names cannot be translated (medium-high)

Evidence:
- `index.h:46-245`: the category, title, description and setting strings are plain C strings.
- `ControlPanel.cpp:184,190,814-815,990,1201`: they are shown without `B_TRANSLATE`.
- `ControlPanel.cpp:986`: the category names are not translated either.

Effect: after a newcomer switches the language in "Language and region", the sidebar, headings and bullets stay in English, and search only knows English words.

Fix:
- Mark the strings with `B_TRANSLATE_MARK`, then translate them where they are shown.
- Have `search()` also match the translated title, name and synonyms. Keep the English ones too, so English words still work.

### 8. Wording: page titles and descriptions (medium)

Product names Deskbar and Tracker stay; each is explained once, in its own description.

| Page | Current | Proposed | Why |
|---|---|---|---|
| Keymap (`index.h:67`) | Title "Keymap", description "The keyboard layout." | Title "Keyboard layout"; description "The keyboard layout, switching between layouts, and the shortcut key (Ctrl or Alt)." | "Keymap" is Haiku jargon; newcomers search for "keyboard layout" |
| Mouse, keyboard and touchpad (`:63`) | "Pointer speed and acceleration, keyboard repeat." | "Pointer speed, clicking, scrolling and key repeat." | Says what most people come for |
| Devices and drivers (`:59`) | "Every device and its driver: native, or Linux through LinuxKPI." | "Every device in this computer and the driver it uses. Some drivers come from Linux." | LinuxKPI is internal jargon |
| Network (`:69`) | "Wi-Fi, Ethernet, addresses and services." | "Connect to Wi-Fi or a wired network; addresses and network services." | Starts with the task |
| Gamepads (`:55`) | "Controllers, their mapping, tests and player numbers." | "Game controllers: test them, change what the buttons do, and set player numbers." | "mapping" is jargon |
| Streaming and privacy (`:73`) | "Streamer mode and windows hidden from captures." | "Hide private things while you stream or record the screen." | Says the benefit |
| Screen recording (`:77`) | "Which applications may record the screen." | Keep | Clear |
| Boot and recovery (`:84`) | Title "Boot and recovery"; description "Restore points, automatic recovery, the boot menu." | Title "Start-up and recovery"; description "Go back to an earlier version of the system, recover from failed starts, and the start-up menu." | "Boot" is jargon to many |
| Software and repositories (`:88`) | "Package repositories and updates." | Title "Software and updates"; description "Updates, installing software, and where software comes from." | "repositories" is jargon; updates are the task |
| Linux programs (Renguin) (`:92`) | "The Linux compatibility layer, the Linux root and its packages, diagnostics." | "Run Linux programs on Renga: install, update and troubleshoot them." | "Linux root" and "compatibility layer" are jargon |
| Hardware report (`:96`) | Title "Hardware report"; description "Renga Doctor: one report with the hardware, drivers, logs and crash reports, for a bug report." | Title "Report a problem"; description "Renga Doctor collects your hardware, drivers, logs and crash reports into one file you can attach to a bug report." | Newcomers look for "report a problem", not "hardware report" |
| Welcome (`:101`) | "The first-login tour: …" | Title "Welcome tour"; description "The tour shown at first login: network, drivers, software, Linux programs, gamepads and the shortcut key." | — |
| Date and time (`:105`) | "Time zone, clock and time sync." | "Time zone, date and time, and setting the clock from the internet." | "sync" is jargon |
| Language and region (`:107`) | "Language, formats and translations." | "The language of Renga, and how dates, times, numbers and money are shown." | Concrete |
| Virtual memory (`:111`) | "The swap file." | "Disk space used as extra memory (the swap file)." | Explains the term |
| Appearance (`:113`) | "Colours, fonts, the window style and scroll bars." | "Colours, fonts, and the look of windows and scroll bars." | — |
| Windows and workspaces (`:117`; heading `WindowsPage.cpp:353-354` differs) | Index: "…workspaces and their names."; heading: "Snap layouts, the window menu and workspaces." | Both: "Arrange windows side by side, and use several desktops (workspaces)." | The two strings disagree; "workspace" needs a gloss |
| Backgrounds (`:122`) | "The desktop background of each workspace." | Title "Desktop background"; description "The picture or colour behind your windows, for each workspace." | Matches "wallpaper" thinking |
| Deskbar (`:125`) | "Deskbar's menu and options." | "Deskbar is Renga's taskbar: the main menu, running programs and the clock. Its options." | Explains the term once |
| Tracker (`:127`) | "File manager options." | "Tracker is Renga's file manager, which shows your files and the desktop. Its options." | Explains the term once |
| Shortcuts (`:129`) | "Keyboard shortcuts." | Title "Keyboard shortcuts"; description "Your own keyboard shortcuts for programs and actions." | — |
| Screen saver (`:131`) | "The screen saver and its timeout." | "When the screen saver starts, turning the screen off, and asking for a password." | "timeout" is jargon; the lock is the task |
| Sounds (`:134`) | "The system's sound events." | Title "System sounds"; description "Sounds for events such as alerts and start-up, or no sounds." | — |
| Printers (`:136`) | "Printers and their drivers." | "Add a printer, choose the default printer, and print a test page." | Task-first |
| Bluetooth (`:138`) | "Bluetooth devices." | "Connect Bluetooth headphones, mice, keyboards and other devices." | — |

### 9. Wording: setting names, bullets and controls (medium)

| Where | Current | Proposed |
|---|---|---|
| `index.h:212` Welcome bullet | "Open the welcome again" | "Show the welcome tour again" |
| `index.h:233` Deskbar | "Restart into in the Shutdown menu" | "\"Restart into…\" in the shut-down menu" |
| `index.h:239` Tracker | "Keep both when names collide" | "Keep both files when a copy has the same name" |
| `index.h:242` Tracker | "Quick Look with the space bar" | "Preview a file with the space bar" |
| `index.h:244` Tracker | "Type to filter" | "Type in a folder window to filter its files" |
| `index.h:207` Software | "Protect Renga's packages from replacement" | "Stop other repositories from replacing Renga's own packages" |
| `index.h:209` Boot | "Keep restore points made before replacing Renga packages" | "How many restore points to keep from package replacements" |
| `index.h:157` Displays | "Wayland programs" | "Programs for Linux desktops (Wayland)" |
| `index.h:218` Appearance | "Shortcut key (Ctrl or Alt)" | Keep the text, but it is in Keymap, not Appearance (inventory obs. 4): move the bullet to the Keyboard layout page, or Appearance opens the wrong program |
| `ControlPanel.cpp:308` Displays | "Write only changed pixels to the screen (faster with the default display driver)" | "Faster screen updates with the basic display driver" plus the tooltip "Copies only the parts of the screen that changed. Turn off if the screen shows leftovers." |
| `DisplaysView.cpp:231` | "Needs driver support (multi-head interface)" | "Not supported by this graphics driver" |
| `_displays.png` Scale note | "Follows the system font size (Appearance)" | "Set by the font size in Appearance" plus a button "Change font size…" |
| `DisplaysView.cpp:233` | "Needs a GPU driver that reports it" | "Not reported by this graphics driver" |
| `_displays.png` | "Colour management is not available yet" | Hide the row until it works (promises in the UI confuse) |
| `ControlPanel.cpp:729` Devices | "Linux drivers…" | "Manage Linux drivers…" |
| `ControlPanel.cpp:754` Devices | "Native or none" | "Built-in driver, or none" |
| `_devices.png` | Column "ID"; classes "Bridge", "Other device" | Hide the ID column by default (keep a column menu); class names are acceptable |
| `_renguin.png` | "Update Deskbar entries" | "Refresh Linux programs in the Deskbar menu" |
| `_renguin.png` | "The Linux root is Alpine Linux. Debian and Arch roots are planned." | "Linux programs run on Alpine Linux." (no roadmap promises in the UI) |
| `_renguin.png` | "Download a Linux root" / "Remove the Linux root…" | "Download Linux system files" / "Remove Linux system files…" |
| `_audio.png` | Page's own "Search:" field under the Control Panel search | Remove it inside the Control Panel, or label it "Find an audio setting:" |
| `_audio.png` | Tabs "Input" and "Microphone" side by side | Merge, or rename "Input" to "Recording devices" |
| Search field (`ControlPanel.cpp:979`) | No label, no hint | Label "Find a setting:", or hint text "Search settings" |
| `ControlPanel.cpp:1206` | "Nothing found" | "No settings match \"%s\". Try a simpler word, such as wallpaper, Wi-Fi or mouse." |
| `ControlPanel.cpp:1199` | Result "Setting  —  Page" | Keep, but show the page name in grey or a second column |

**Boot and recovery** (`ControlPanel.cpp:462-513`, `_boot.png`):

| Current | Proposed |
|---|---|
| "Count starts and keep restore choices in the boot loader" | "Remember failed starts (needed for automatic recovery)" |
| "After two failed starts, open the boot menu with the last working system selected" | "If Renga fails to start twice, show the start-up menu with the last working version selected" |
| "Start in the monitor's native resolution (off: the largest mode the firmware offers)" | "Use the monitor's own resolution from the start", with the parenthesis moved to a tooltip |
| "Restore points (saved before every update; start one from the boot menu):" | Heading "Restore points", plus the note "Renga saves one before every update. To go back, restart and choose one in the start-up menu." |
| "Remove…" | "Delete restore point…" |
| "Keep at most this many restore points made before replacing Renga packages:" | "Restore points to keep from package replacements:" |
| Tooltip "The clean-up of old states keeps…" | "Older ones are deleted automatically. The last working version is never deleted." |
| "Boot menu and Restart into…" | "Start-up menu settings…" |
| Alert: "…Its saved packages are deleted; the system as it was then can no longer be started." | "Delete the restore point \"%label%\"? You will no longer be able to go back to the system as it was then." with buttons "Delete" and "Cancel" |

**Streaming and privacy** (`ControlPanel.cpp:208-238`, `_streaming.png`). The two "hidden from captures" switches read as duplicates.

| Current | Proposed |
|---|---|
| "Streamer mode" | "Streamer mode: hide private things while streaming" |
| "Notifications show only the application's name" | Keep |
| "Hold notifications until streamer mode ends" | "Hold notifications until streamer mode is off" |
| "Keep windows hidden from captures while streaming" | "Hide the chosen windows while streamer mode is on" |
| "Hide marked windows from captures, recordings and screenshots" | "Always hide the chosen windows from screenshots and recordings" |
| "Choose windows…" | "Choose windows to hide…" |

**Windows and workspaces** (`WindowsPage.cpp`, `_workspaces.png`):

| Where | Current | Proposed |
|---|---|---|
| `:260` | "Key:" | "Hold:" |
| `:262-263` | Key menu "Control/Option/Command" | Show the physical keys from the keymap: "Ctrl", "Alt", "Windows key". Haiku's "Option" and "Command" mean nothing on a PC keyboard |
| `:269` | "Hold Ctrl as well…" next to a menu that says "Control" | Use the same key name in both |
| `:285,287` | "This workspace: Same as the screen" / "This screen: Same as the layout" | "Layout on this screen:" with "Use the default"; "Layout on this workspace:" with "Use this screen's layout" |
| `:303` | "Name:" | "Layout name:" |
| `:318-320` | "Command+Control+1 to 9 put the active window into a zone, +0 restores it; Command+Control+Up shows the overview" | "Zone shortcuts: %keys%+1 to 9 move the active window into a zone, %keys%+0 puts it back, %keys%+Up shows all workspaces", with %keys% the real key names |
| `:327` | "Application signature:" | Replace the field with an "Application:" menu of installed programs; signatures are developer jargon |
| `:328` | "Zone:" text field | A menu of the current layout's zones |
| `:331` | "Arrangement:" with the preset text "default" | "Name:" next to "Save window positions" / "Restore window positions" |
| `:415` | "Remove last" | "Remove last workspace" |
| `:431` | "Wallpaper…" | "Background…" (the page is called Backgrounds; pick one word) |
| `:343` | "Workspace set:" | "Saved set of workspaces:", plus the tooltip "Workspace names, number and backgrounds, saved under one name." |
| `:605,676` | Status "Failed" | "Could not save" / "Could not restore" / "Could not load" |

### 10. No defaults, no undo, little feedback (medium)

Evidence:
- No built-in page has "Reset to defaults" or "Revert": not Windows and workspaces (about 20 controls), Streaming, Boot or Displays. The BootMenu preference has one (inventory §2), but the Control Panel page does not.
- Changes apply silently. Boot switches run the `BootMenu` command line and ignore its exit code (`ControlPanel.cpp:566-574`): when it fails, the box quietly flips back after `_Show()`.
- Removing a workspace has no confirmation, and nothing says what happens to its windows (`WindowsPage.cpp:415`).

Fix:
- Add a "Defaults" button at the bottom of each built-in page, and "Revert" (back to the values when the page opened) where a page has more than a few controls. These are the same names as in Haiku's preferences, so they are consistent.
- On failure, show an inline message under the control, for example "Could not change this setting: <reason>".
- Before removing a workspace that still has windows: "Its windows move to workspace N."

### 11. Inconsistent terms (low-medium)

Pick one term for each idea and use it everywhere:

| Use | Instead of |
|---|---|
| programs | "applications" / "programs" (page titles use both: "Linux programs", "Which applications may…") |
| start-up | "boot" / "start" |
| background | "wallpaper" / "background" (`WindowsPage.cpp:431` versus the Backgrounds page) |
| display | "display" / "screen" / "monitor" ("This screen:", "Displays", "monitor's native resolution") |
| shut-down menu | "Shutdown menu" |

Spelling is already "Colours" and "Colour profile". Keep the -ize spellings ("Minimize", "Synchronize"), as in Oxford English, and do not mix in "color" anywhere visible.

Capitalisation is sentence case throughout, which is good. "Restart into" is a menu name; quote it as "Restart into…" wherever it appears.

---

## Task walk-through (summary)

| Task | Newcomer tries first | Where it is | Search finds it? |
|---|---|---|---|
| Change wallpaper | Appearance or Personalisation | Appearance › Backgrounds (below the fold), then Open Backgrounds… | "wallpaper" yes; "change wallpaper" no |
| Connect Wi-Fi | Network | Network › Network, then Open Network… | "wifi" yes but ranked fourth; "connect" no |
| Add a printer | Hardware › Printers | Same, with an empty page and Open Printers… | "printer" yes; "add printer" no |
| Mouse speed | Mouse… | Hardware › Mouse, keyboard and touchpad | yes |
| Time zone | Date and time | System › Date and time | yes |
| Display resolution | Displays | Hardware › Displays (built in) | yes, but no revert safety (item 3) |
| Turn off a sound | Audio | Appearance › Sounds | no ("mute", "turn off sound" and "system sounds" all fail) |
| Default apps | "Default apps" | No page (FileTypes) | no |
| Update the system | Software… | Software and repositories only opens Repositories | no; "update system" leads to restore points |
| Change language | Language and region | System › Language and region | yes, but the Control Panel itself stays in English (item 7) |
| Keyboard layout | Keyboard | Hardware › Keymap | no ("keyboard layout" goes to Zone shortcuts) |
| Dark mode | Appearance | Appearance, then colours by hand | no |
| Screen saver | Screen saver | Appearance › Screen saver (empty page) | "screen saver" yes; "screensaver" no |
| Startup apps | Startup | No page | no; "startup" leads to Boot |
| Notifications | Notifications | System › Notifications | yes |
| Screen recording privacy | Privacy | Privacy › Screen recording and Streaming and privacy | yes |
