# Renga settings inventory (M-15 item 5a)

Source: the Renga tree (ce/main at `e50608758f`), read-only. Paths are relative to that root. `~/cs` = `~/config/settings`, `/sys/s` = `/boot/system/settings`. CP = Control Panel (`/boot/system/apps/ControlPanel`, signature `application/x-vnd.Renga-ControlPanel`, src/apps/controlpanel/ControlPanel.cpp:98).

This document only records what exists. It makes no decisions. Some details come from three read-only survey passes. The central claims were spot-checked against the source: page factory, built-in page controls, image lists, the Deskbar and Tracker Renga options, WaylandSwitch, Welcome launches and the shortcut-key location.

## 0. How the Control Panel is built

- The page table and search synonyms are in `headers/private/shared/control_panel_index.h:44-140` (`kPages`). The per-setting search entries are in `:149-237` (`kSettings`). The Deskbar menu search shares the same index (`src/apps/deskbar/SearchWindow.cpp:43,63,534`).
- Built-in pages, chosen in `_MakePage`, `ControlPanel.cpp:1127-1162`:
  - `displays`
  - `audio`
  - `renguin`
  - `workspaces`
  - `streaming`
  - `devices`
  - `boot`
- Every other page is a `PreferencePage`, `ControlPanel.cpp:796-831`. It shows the page's `kSettings` names as static bullet text and an "Open <program>…" button. The button calls `be_roster->Launch` on `PageInfo::program` (`:1090-1097`).
- Several built-in pages reuse code from the preference apps' sources. The CP links them in through its Jamfile (`src/apps/controlpanel/Jamfile:11-41`):
  - `DisplaysView`: screen
  - `AudioSettingsView`, `ApplicationVolumesView`: audio and media
  - `RenguinView`, `FlatpakView`: renguinmanager
  - LinuxKPI core
- Command line: `--page <id>`, `--search <text>`, `--pages` (`ControlPanel.cpp:23-27,1279-1291`).
- Callers that open the CP:
  - Deskbar search (`SearchWindow.cpp:534`)
  - Workspaces app "--page workspaces" (`src/apps/workspaces/Workspaces.cpp:74,773-777`)
  - Welcome (`src/apps/welcome/Welcome.cpp:848`)
- Image: CP is in SYSTEM_APPS and DESKBAR_APPLICATIONS of the regular image (`build/jam/images/definitions/regular:38,68`). Renga profiles (`renga-raw/anyboot/vmware`) build the regular image (`3rdparty/ce/build/RengaBuildProfiles:15-17,52-60`).

## 1. Control Panel pages (28)

Sidebar categories: Hardware, Network, Privacy, System, Appearance. The page table is `control_panel_index.h:44-140`, and the index lines below point there. "Built-in" means the page has its own live controls. "List+launch" means the page shows static text and an Open button only.

| page id | category | title | settings on it | storage | launches legacy app? |
|---|---|---|---|---|---|
| displays (:45) | Hardware | Displays | **Built-in.** DisplaysView (`src/preferences/screen/DisplaysView.cpp:154-225`): Display, Refresh rate, Scale, Rotation, Primary, Mirror primary, Use this display, Position, VRR, HDR, Colour profile, Workspaces spinner, Apply. Also "Show Wayland programs" and "Run X11 programs" (`DisplaysView.cpp:210-215`). Plus the FrontCopySwitch "Write only changed pixels" (`ControlPanel.cpp:304-354`). | app_server via BScreen::SetMode (`DisplaysView.cpp:603`). `~/cs/system/app_server/displays` (`DisplaysView.cpp:62-63,640-652`). Workspace count via set_workspace_count (`:756`). `~/cs/Renga/wayland` (`src/preferences/screen/WaylandSwitch.cpp:36-45`). `~/cs/Renga/framebuffer` plus AS_SET_FRONT_COPY_MODE (`ControlPanel.cpp:335-352`). | No. The Screen-only controls are not on the page: Brightness, Combine, Swap, Use laptop panel, Video format (`src/preferences/screen/ScreenWindow.cpp:238,519,538,559`). |
| audio (:50) | Hardware | Audio | **Built-in.** AudioSettingsView: the same view as the Audio pref, with pages Output, Input, Applications, Devices, Microphone, plus its own search field and "Show advanced settings" (`src/preferences/audio/AudioSettingsView.cpp:521-536,962-964,1781-1810`; `AudioMixingPages.cpp:121-468,1004-1008`). | `~/cs/Media/audio_presets` (`AudioMixingPages.cpp:842-848`). `~/cs/Media/audio_device_policies` (`AudioDevicePolicy.cpp:22-31`). `~/cs/Media/input_processing/<dev>` (`MicrophoneProcessing.cpp:25-36`). Mixer node parameters in media_server. | Its "advanced" path launches Media (`AudioSettingsView.cpp:1582`). It also launches SoundRecorder (`:1081`) and AudioDeviceAgent (`AudioMixingPages.cpp:382`). |
| gamepads (:54) | Hardware | Gamepads | List+launch. Entries: mapping, test, player numbers (`control_panel_index.h:164-166`). | Gamepads pref (§2) | Yes: `/boot/system/preferences/Gamepads` |
| devices (:58) | Hardware | Devices and drivers | **Built-in, read-only.** PCI device list with driver and state (`ControlPanel.cpp:702-793`). | none (reads PCI and the LinuxKPI catalog) | Yes. "Linux drivers…" opens `/boot/system/apps/LinuxKPIManager`, which is an app, not a preference (`control_panel_index.h:61`; `ControlPanel.cpp:728`). |
| input (:62) | Hardware | Mouse, keyboard and touchpad | List+launch. Entries: pointer speed, key repeat. | Input pref | Yes: Input |
| keymap (:66) | Hardware | Keymap | List+launch. No kSettings entries, so it shows no bullets. | Keymap pref | Yes: Keymap |
| network (:68) | Network | Network | List+launch. Entry: Wi-Fi networks. | Network pref | Yes: Network |
| streaming (:72) | Privacy | Streaming and privacy | **Built-in.** Checkboxes: Streamer mode, Notifications show only app name, Hold notifications, Keep windows hidden while streaming, Hide marked windows from captures. "Choose windows…" button (`ControlPanel.cpp:202-296`). | `~/cs/Renga/streamer_mode` (`headers/private/shared/streamer_mode.h:24,62-66`). `~/cs/Renga/capture_privacy` (`capture_privacy.h:17,48-52`). | "Choose windows…" opens ScreenRecording (`ControlPanel.cpp:222-238`). |
| screenrecording (:76) | Privacy | Screen recording | List+launch. Entries: permissions, indicator. | ScreenRecording pref | Yes: ScreenRecording (the same program as `streaming`) |
| notifications (:80) | System | Notifications | List+launch. Entries: duration, allowed apps. | Notifications pref | Yes |
| boot (:83) | System | Boot and recovery | **Built-in.** Checkboxes: Count starts/keep restore choices (boot_state), Auto-recovery after two failed starts, Native resolution at start. Restore-point list with Remove…. Spinner: keep N restore points made before replacing Renga packages. Button "Boot menu and Restart into…" (`ControlPanel.cpp:455-688`). | boot_state and auto_recovery are written by running `BootMenu --set-boot-state` / `--set-auto-recovery` and read with `--show` (`:576-591`). These keys are in `~/cs/kernel/drivers/kernel`. `native_mode` in `~/cs/kernel/drivers/vesa` (`:357-421`). Restore points under the system and home package admin dirs; removal via `/bin/bootstate remove` (`:609-679`). `keep_restore_points` in `/sys/s/package-boundary` via RengaBoundary (`:536,563,599`). | Yes. The button opens BootMenu, which holds timeout, default and Restart into. The page also shells out to the BootMenu CLI. |
| software (:87) | System | Software and repositories | List+launch. Entries: Repositories, "Protect Renga's packages from replacement". | Repositories pref | Yes: Repositories |
| renguin (:91) | System | Linux programs (Renguin) | **Built-in.** RenguinView: tabs Linux system, Programs, Running, Flatpak, Settings, Diagnostics. Has 17 switches (`src/apps/renguinmanager/RenguinView.cpp:305-355`), per-program hide (`:594`), trace options (`:686-691`) and display scale. | `~/cs/kernel/drivers/renguin` (`:376-381`). `~/cs/Renguin/settings`, `~/cs/Renguin/programs/<id>` (`:386-395`). `~/cs/Renga/renguin_display_scale` (`:100-118`). | Launches Terminal and LinuxShell (`:495,744`). Program field: RenguinManager. |
| doctor (:95) | System | Hardware report | List+launch. Entry: collect a report. | none | Yes: RengaDoctor (app) |
| welcome (:100) | System | Welcome | List+launch. Entry: open the welcome again. | `~/cs/Renga/welcome` | Yes: Welcome (app) |
| time (:104) | System | Date and time | List+launch. Entries: time zone, sync. | Time pref | Yes |
| locale (:106) | System | Language and region | List+launch. Entry: language. | Locale pref | Yes |
| memory (:109) | System | Virtual memory | List+launch. Entry: swap file. | VirtualMemory pref | Yes |
| appearance (:111) | Appearance | Appearance | List+launch. Entries: colours, fonts, "Shortcut key (Ctrl or Alt)" (`control_panel_index.h:205-207`). | Appearance pref | Yes. The shortcut-key setting is not in Appearance; see observation 4. |
| workspaces (:115) | Appearance | Windows and workspaces | **Built-in.** WindowsPage. Checkboxes: snap layouts and modifier key, span, show grid, edge snap, zone shortcuts, tab menu, per-app rules, switcher "+" (`WindowsPage.cpp:258-341`). Gap slider (`:276`). Menus: layout, this screen, editor grid (`:260-291`). Zone editor (`:302,381-384`). Rule editor (`:326-404`). Window arrangements save/restore (`:330,410-413`). Workspace name, add/remove workspace, Overview, Wallpaper, workspace sets (`:335-443`). Tab double-click action (`:872`). | `~/cs/Renga/window_layouts`, `workspace_sets/<set>`, `window_arrangements/<name>` (`headers/private/shared/window_layouts.h:15,59-61,179-183`). | Program is NULL (`control_panel_index.h:118`). Overview launches Workspaces `x-vnd.Be-WORK` (`WindowsPage.cpp:652`). Wallpaper launches Backgrounds (`:657`). |
| backgrounds (:122) | Appearance | Backgrounds | List+launch. Entry: desktop background. | Backgrounds pref | Yes |
| deskbar (:125) | Appearance | Deskbar | List+launch. Entries: five Renga menu options (`control_panel_index.h:219-226`). | Deskbar settings (§3) | Yes: Deskbar pref, a thin launcher |
| tracker (:127) | Appearance | Tracker | List+launch. Entries: six Renga options (`:228-235`). | Tracker settings (§3) | Yes: Tracker pref, a thin launcher |
| shortcuts (:129) | Appearance | Shortcuts | List+launch | Shortcuts pref | Yes |
| screensaver (:131) | Appearance | Screen saver | List+launch. No kSettings entries. | ScreenSaver pref | Yes |
| sounds (:134) | Appearance | Sounds | List+launch. No kSettings entries. | Sounds pref | Yes |
| printers (:136) | Hardware | Printers | List+launch. No kSettings entries. | Printers pref | Yes |
| bluetooth (:138) | Hardware | Bluetooth | List+launch. Entry: devices. | Bluetooth pref | Yes |

Totals:
- 7 built-in pages: displays, audio, streaming, boot, devices, renguin, workspaces.
- 21 list+launch pages.
- 82 searchable setting entries in `kSettings`.

## 2. Preference apps (27 directories under src/preferences; 26 in the image)

Image source:
- The minimum image's SYSTEM_PREFERENCES (`build/jam/images/definitions/minimum:174-189`) has 14 apps.
- The regular image adds 12 (`regular:94-107`).
- The Renga profiles build the regular image, so they ship all 26. `3rdparty/ce/Jamfile` adds no preference apps.
- Every app in SYSTEM_PREFERENCES gets a Deskbar "Preferences" menu link (`build/jam/packages/Haiku:567-575`).
- "min" below means the app is also in the minimum image.

| app | signature | in image? | settings it exposes | storage | CP page? |
|---|---|---|---|---|---|
| Appearance | x-vnd.Haiku-Appearance (Appearance.rdef:2) | yes (min) | UI colours; fonts (plain, bold, fixed, menu); antialiasing (subpixel, hinting, weight); decorator, control look | app_server: `~/cs/system/app_server/{appearance,fonts,decorator_settings}` (`src/servers/app/DesktopSettings.cpp:151,232`; `DecorManager.cpp:318`) | partly: list+launch |
| Audio (Renga) | x-vnd.Renga-Audio (Audio.rdef:2). Agent: x-vnd.Renga-AudioDeviceAgent | yes (regular) | Output, Input, Applications, Devices, Microphone pages (§1 audio). CLI: `--page`, `--advanced`, `--search`, `--device` (Audio.cpp:234-240) | `~/cs/Audio settings` (Audio.cpp:61); `~/cs/Media/*` (§1) | fully: same view |
| Backgrounds | x-vnd.Haiku-Backgrounds (Backgrounds.rdef:2) | yes (min) | scope, image, placement, offset, label outline, colour | `~/cs/Backgrounds_settings`; background attributes on Desktop/folders (BackgroundsView.cpp:777-819) | partly: list+launch |
| Bluetooth | x-vnd.Haiku-BluetoothPrefs (bluetoothserver_p.h:6) | yes (regular) | local device (discoverable, auth, class), remote devices, inquiry | `~/cs/Bluetooth_settings` (BluetoothSettings.cpp:19); bluetooth_server | partly: list+launch |
| BootMenu (Renga) | x-vnd.Renga-BootMenu (BootMenu.rdef:6) | yes (regular) | show menu at every start; timeout 1-600 s; default entry; show volume system; boot_state; auto-recovery; Restart into; restore defaults (BootMenu.cpp:534-569). CLI: `--list`, `--show`, `--set-timeout`, `--set-default`, `--set-auto-recovery`, `--set-boot-state`, `--restart-into` (:28-42,930-989) | `~/cs/kernel/drivers/kernel` keys boot_menu_timeout, boot_menu_default, boot_menu_volume_system, boot_auto_recovery, boot_state (:145-149,206-284); `/sys/s/boot/state` (boot_state_file.h:34-40) | partly: two switches built in; the rest by launch |
| DataTranslations | x-vnd.Haiku-DataTranslations (DataTranslations.rdef:2) | yes (regular) | translator list; each translator's config view | each translator's own file; window state `~/cs/system/DataTranslations settings` (DataTranslationsSettings.cpp:33) | **no** |
| Deskbar (pref) | x-vnd.Haiku-DeskbarPreferences (DeskbarPreferences.rdef:2) | yes (min) | none: thin launcher that sends kConfigShow to Deskbar `x-vnd.Be-TSKB` (DeskbarPreferences.cpp:22) | — | partly: list+launch |
| E-mail | x-vnd.Haiku-Mail (e-mail.rdef:2) | yes (regular) | accounts, protocols, filters, check interval, status window | `~/cs/Mail/new_mail_daemon`, `Mail/accounts` (src/kits/mail/MailSettings.cpp:65,92,365) | **no** |
| FileTypes | x-vnd.Haiku-FileTypes (FileTypes.rdef:2) | yes (min) | MIME types (icon, extensions, preferred app, attributes, sniffer); app types | MIME database; `~/cs/FileTypes settings` (FileTypes.cpp:174) | **no** |
| Gamepads (Renga) | x-vnd.Renga-Gamepads (Gamepads.rdef:6). Agent: x-vnd.Renga-GamepadAgent | yes (regular) | pads, tester, rumble, player LEDs, Guide overlay, battery and connect notifications, raw access, quiet mode, tuning, mapping, keyboard/mouse mapping (Gamepads.cpp:4-50). Large CLI (:1160-1262) | `~/cs/Gamepads/{settings,mappings,key_mapping,profiles/,tuning}`; `~/cs/kernel/drivers/gamepad` raw_access (GamepadsCommon.h:290-304) | partly: list+launch |
| Input | x-vnd.Haiku-Input (Input.rdef:1) | yes (min) | mouse (type, focus mode, first click, double-click, speed, acceleration, acceleration profile, hardware drag pointer, scrolling); keyboard (repeat, delay); touchpad | `~/cs/{Mouse,Keyboard,Touchpad}_settings` (kb_mouse_settings.h:20,41; touchpad_settings.h:64); `~/cs/system/input_server/pointer_acceleration`; `~/cs/system/app_server/{mouse,hardware_cursor}` | partly: list+launch |
| Joysticks | x-vnd.Haiku-Joysticks (Joysticks.rdef:2) | **no** (in neither image list) | port, controller, calibrate | `~/cs/joysticks/<port>` symlinks (JoyWin.cpp:44-45,221-230) | no |
| Keymap | x-vnd.Haiku-Keymap (Keymap.rdef:2) | yes (min) | keymap, layout, modifiers, dead keys, **shortcut key Ctrl/Alt** (KeymapWindow.cpp:115-122) | `~/cs/Key_map`, `~/cs/Keymap/`, `Keymap settings` (KeymapWindow.cpp:1029,160,1091) | partly: list+launch |
| Locale | x-vnd.Haiku-Locale (Locale.rdef:123) | yes (min) | languages, formats, translate app/folder names | `~/cs/Locale settings`, `Time settings` (src/kits/locale/LocaleRosterData.cpp:452,494) | partly: list+launch |
| Media | x-vnd.Haiku-Media (media.rdef:3) | yes (regular) | audio in/out, channel, Deskbar volume control, gain, mute, per-app outputs (ApplicationVolumesView), video in/out, node parameters, restart media. CLI `--advanced-audio`, `--device` (Media.cpp:84-87) | `~/cs/MediaPrefs Settings`; `~/cs/Media/MDefaultManager` via media_server | **no page**; reached from the Audio page (AudioSettingsView.cpp:1582) |
| Network | x-vnd.Haiku-Network (Network.rdef:2) | yes (min) | profile, interfaces, IP/DNS, Wi-Fi, services, Deskbar status, connectivity check, 5/6 GHz preference, minimum signal | `/sys/s/network/{interfaces,services,wireless_networks}` (NetworkSettings.cpp:34-36); `~/cs/network_connectivity`, `~/cs/network_wireless` | partly: list+launch |
| Notifications | x-vnd.Haiku-Notifications (Notifications.rdef:2) | yes (min) | enable, duration, position, width, per-app mute, D-Bus desktop services (Renga) | `~/cs/system/notifications` (src/servers/notification/Notifications.cpp:11); `~/cs/Renga/dbus` (GeneralView.cpp:71-112) | partly: list+launch (D-Bus not in index) |
| Printers | x-vnd.Be-PRNT (Printers.rdef:4) | yes (regular) | printers, default, test page, jobs | `~/cs/printers/` via print_server; `~/cs/print_server_settings` | partly: list+launch |
| Repositories | x-vnd.Haiku-Repositories (Repositories.rdef:2) | yes (regular) | repo list (enable, add, remove, refresh); Renga package guard (RepositoriesView.cpp:151-158) | `/sys/s/package-repositories`; `~/cs/Repositories_settings`; `/sys/s/package-boundary` guard (RengaBoundary.cpp:49) | partly: list+launch |
| Screen | x-vnd.Haiku-Screen (Screen.rdef:2) | yes (min) | DisplaysView controls, plus brightness, combine, swap, laptop panel, video format, workspaces columns/rows, Wayland/X11, Backgrounds… button. CLI `--wayland`, `--xwayland` (ScreenApplication.cpp:76-92) | app_server; `~/cs/Screen_data`; `~/cs/kernel/drivers/vesa` (ScreenWindow.cpp:1303-1312); `~/cs/Renga/wayland` | partly: built-in Displays has most controls |
| ScreenRecording (Renga) | x-vnd.Renga-ScreenRecording (ScreenRecording.rdef:6) | yes (regular) | per-app permissions, active recordings, indicator options, streamer mode and its parts, hide-from-capture window list, prompt dialog. Large CLI (:8-31,904-1038) | `~/cs/ScreenRecording_settings` (:88-114); `~/cs/Renga/streamer_mode`, `capture_privacy`; `~/cs/system/app_server/screen_capture_permissions` (ScreenCaptureManager.cpp:47) | partly: streaming page built in; permissions by launch |
| ScreenSaver | x-vnd.Haiku-ScreenSaver (ScreenSaver.rdef:2) | yes (regular) | enable, delay, turn off screen, password, corners, module and its settings, "Programs may keep the screensaver from starting" (Renga) | `~/cs/ScreenSaver_settings`, key renga:allowinhibit (ScreenSaverSettings.cpp:34,81-83) | partly: list+launch |
| Shortcuts | x-vnd.Haiku-Shortcuts (Shortcuts.rdef:2) | yes (min) | key to action table | `~/cs/shortcuts_settings` (ShortcutsFilterConstants.h:12) | partly: list+launch |
| Sounds | x-vnd.Haiku-Sounds (Sounds.rdef:2) | yes (regular) | sound per system event | BMediaFiles via media_server (`~/cs/Media/MediaFiles`) | partly: list+launch |
| Time | x-vnd.Haiku-Time (Time.rdef:2) | yes (min) | date/time, RTC GMT/local, zone, NTP, Deskbar clock options | kernel RTC and time zone; `~/cs/RTC_time_settings`, `Time_preflet_window`; clock options sent to Deskbar (ClockView.cpp:28) | partly: list+launch |
| Tracker (pref) | x-vnd.Haiku-TrackerPreferences (TrackerPreferences.rdef:2) | yes (min) | none: thin launcher that sends "Preferences" to Tracker `x-vnd.Be-TRAK` (TrackerPreferences.cpp:20-24) | — | partly: list+launch |
| VirtualMemory | x-vnd.Haiku-VirtualMemory (VirtualMemory.rdef:2) | yes (min) | swap on/off, volume, size | `~/cs/kernel/drivers/virtual_memory` (Settings.cpp:31,213-217) | partly: list+launch |

Coverage of the 26 apps in the image:
- Built in fully: 1 (Audio).
- Partly built in: 3 (Screen, BootMenu, ScreenRecording).
- List+launch only: 18.
- No page: 4 (DataTranslations, E-mail, FileTypes, Media). Joysticks is not in the image.

## 3. Settings elsewhere

| owner | setting | where shown in UI | storage |
|---|---|---|---|
| Deskbar | recent docs, apps, folders (on/off and count) | Deskbar preferences (PreferencesWindow.cpp:65-76) | `~/cs/deskbar/settings` (BarApp.cpp:240-274; BarSettings.h:39-87) |
| Deskbar (Renga) | menu search, calculator, find files, Restart into, recent docs per app | Deskbar preferences (:80-92) | same file: showSearch, searchCalculator, searchFiles, showRestartInto, appRecentDocuments |
| Deskbar (Renga) | Renga start button; window switcher lists Linux programs | Deskbar preferences (:96-99) | rengaStartButton, switcherLinuxPrograms. **Not in CP index.** |
| Deskbar | sort apps, Tracker first, expander, expand new, hide labels, icon size | Deskbar preferences (:106-116) | same file |
| Deskbar | location, always on top, auto-raise, auto-hide | Deskbar preferences (:126-135) | same file |
| Deskbar | width, switcher location | none | same file (BarApp.cpp:244-245) |
| Deskbar | show clock; seconds, day of week, time zone | clock context menu; Time pref | `~/cs/deskbar/clock_settings` (BarApp.cpp:282-284) |
| Deskbar | show replicants | Deskbar menu (DeskbarMenu.cpp:298) | app_server `dragger` (DesktopSettings.cpp:326) |
| Deskbar | replicant tray contents | tray | `~/cs/deskbar/replicants` (StatusView.cpp:98) |
| Deskbar | menu contents | Tracker / Deskbar menu folder | `~/cs/deskbar/menu/` (MenuSearch.cpp:416-436) |
| Tracker | Disks icon, volumes on Desktop, shared volumes on Desktop | Tracker preferences > Desktop (SettingsViews.cpp:185-193) | `~/cs/Tracker/TrackerSettings` (TrackerSettings.cpp:133,228-279) |
| Tracker (Renga) | prefetch folder menus | Desktop page (SettingsViews.cpp:196-199) | PrefetchFolderMenus. **Not in CP index.** |
| Tracker | full path in title, single window, navigator, outline selection, folders first, hide dotfiles, type-ahead filter, thumbnails | Windows page (:473-501) | same file |
| Tracker (Renga) | folder sizes, keep both, open Terminal here, Quick Look, batch rename | Windows page (:506-527) | same file |
| Tracker | volume space bars and colours | Volume icons page (:962-978) | same file |
| mount_server | auto-mount all/BFS/none, initial mount, eject on unmount | Tracker > Disk mount | `~/cs/mount_server` (src/servers/mount/AutoMounter.cpp:50,846) |
| Tracker | Desktop shelf, folder template, query templates, New templates, Go menu | Tracker | `~/cs/Tracker/*` (DeskWindow.cpp:74; ContainerWindow.h:70; TemplatesMenu.cpp:65; FavoritesMenu.h:51) |
| Tracker | per-window frame, workspace, columns, view state, icon positions | Tracker windows | node attributes `_trk/*` (Attributes.h:56-117) |
| app_server | workspaces rows/columns | Screen pref; Displays page; Workspaces app | `~/cs/system/app_server/workspaces` (DesktopSettings.cpp:123) |
| app_server | fonts, appearance colours/scroll bars/menus, decorator | Appearance pref | `fonts`, `appearance`, `decorator_settings` (DesktopSettings.cpp:151,232; DecorManager.cpp:318) |
| app_server | focus mode, first click | Input pref | `~/cs/system/app_server/mouse` (DesktopSettings.cpp:203) |
| app_server | hardware drag pointer | Input pref | `~/cs/system/app_server/hardware_cursor` (AccelerantHWInterface.cpp:1832-1850) |
| app_server (Renga) | multi-display layout | Displays page; Screen pref | `~/cs/system/app_server/displays` (MultiOutput.cpp:19-20) |
| app_server (Renga) | screen-capture grants | ScreenRecording pref and prompt | `~/cs/system/app_server/screen_capture_permissions` (ScreenCaptureManager.cpp:47) |
| app_server (Renga) | front-copy mode | Displays page | `~/cs/Renga/framebuffer` (HWInterface.cpp:66-80; FrontCopyInfo.h:25) |
| app_server (Renga) | snap layouts, rules, tab menu, workspace names, switcher "+" | CP Windows and workspaces; Workspaces app (names) | `~/cs/Renga/window_layouts` (window_layouts.h:15; Workspaces.cpp:101-163) |
| app_server (Renga) | saved window arrangements, workspace sets | CP Windows and workspaces | `~/cs/Renga/window_arrangements/`, `workspace_sets/` (window_layouts.h:59-61) |
| app_server, notification_server (Renga) | streamer mode | CP Streaming; ScreenRecording | `~/cs/Renga/streamer_mode` (NotificationServer.cpp:55-101) |
| input_server (Renga) | pointer acceleration profile | Input pref | `~/cs/system/input_server/pointer_acceleration` (pointer_acceleration.h:50) |
| input_server (Renga) | mute-all-microphones key, push-to-talk | Audio (Microphone) | `~/cs/Media/audio_keys` (AudioKeysFilter.cpp:86) |
| input_server (Renga) | gamepad as keyboard/mouse, profiles | Gamepads pref | `~/cs/Gamepads/key_mapping`, `profiles/` (GamepadKeysDevice.cpp:320,343) |
| media_server and mixer | default nodes; event sounds; ducking, virtual devices, combined inputs, mirror outputs (Renga) | Media; Sounds; Audio | `~/cs/Media/{MDefaultManager,MediaFiles,ducking,virtual_devices,combined_inputs,mirror_outputs}`, `System Audio Mixer` (AudioMixer.cpp:245-258,2879) |
| media add-ons | multi_audio, OSS, ESD, MIDI settings | node parameter pages in Media | `~/cs/Media/{multi_audio_settings,oss_audio_settings,esound_sink_settings,midi_settings}` |
| media kit (Renga) | video acceleration | none found | `~/cs/system/video_acceleration` (VideoAcceleration.cpp:54-55) |
| net_server | DNS | Network pref | `/sys/s/network/resolv.conf` (NetServer.cpp:607) |
| registrar | recent apps/docs/folders lists | none (fed by use) | `~/cs/system/registrar/RosterSettings` (TRoster.cpp:92-96) |
| launch_daemon | launch jobs | none | `*/settings/launch/` (LaunchDaemon.cpp:528-533) |
| keystore_server | stored passwords | Notifications (secret access); apps | `~/cs/system/keystore/keystore_database` (KeyStoreServer.cpp:71-81) |
| bluetooth_server | paired devices | Bluetooth pref | `~/cs/Bluetooth_paired_devices` (LocalDeviceImpl.cpp:118) |
| dbus (Renga) | per-service on/off | Notifications pref | `~/cs/Renga/dbus` (src/servers/dbus/Services.cpp:65-73) |
| Wayland compositor (Renga) | Wayland on/off, XWayland | Displays page; Screen pref | `~/cs/Renga/wayland` (XWayland.cpp:91-106; WaylandSwitch.cpp:36-45) |
| RenguinManager (Renga) | 17 Renguin switches, per-program hide and options, display scale, traces | RenguinManager; CP renguin page | `~/cs/kernel/drivers/renguin`, `~/cs/Renguin/{settings,programs/}`, `~/cs/Renga/renguin_display_scale` (RenguinView.cpp:100-118,305-395) |
| RenguinManager (Renga) | Linux Deskbar entries | RenguinManager | `~/cs/deskbar/menu/Applications/Linux` (RenguinView.cpp:1070; linux_apps.cpp:13) |
| LinuxKPIManager (Renga) | per-driver enable at boot and parameters | "<driver> settings" window (SettingsWindow.cpp:92-245) | `~/cs/kernel/drivers/<driver>` (core/Settings.cpp:33-37) |
| Welcome (Renga) | don't show again; shortcut key | Welcome | `~/cs/Renga/welcome` (Welcome.cpp:268-269); `~/cs/Key_map` (:311-313) |
| Workspaces app | window frame, title, border, on top, auto-raise, switch on mouse wheel, count, names | its context menu (Workspaces.cpp:863-928) | `~/cs/Workspaces_settings` (:58,188-200); names in `Renga/window_layouts` |
| Installer (Renga) | wizard or classic window | Installer | `~/cs/Renga/installer` (WizardWindow.cpp:95-100) |
| Installer, DriveSetup, rengadisk (Renga) | partition-table backups | DriveSetup, Installer | `~/cs/Renga/disk-backups/` (PendingChanges.cpp:128; rengadisk.cpp:214) |
| package kit (Renga) | Renga package guard; keep N restore points | Repositories (and HaikuDepot); CP boot page | `/sys/s/package-boundary` (RengaBoundary.cpp:49,665-722; RengaBoundary.h:170-190) |
| SoftwareUpdater | updater options | SoftwareUpdater | `~/cs/SoftwareUpdater_settings` (softwareupdater/constants.h:13) |
| bootstate (Renga) | one-shot next boot, confirm | Deskbar Restart into; BootMenu; CLI | `/sys/s/boot/state` (boot_state_file.h:34-40; bootstate.cpp:8-35) |
| SystemLogs | KDL unattended restart | SystemLogs (SystemLogs.cpp:666-675) | `~/cs/kernel/drivers/kernel` kdl_unattended_restart |
| Devices app | window state; blocked packages | Devices | `~/cs/Devices_settings` (DevicesApplication.cpp:117) |
| BootManager | MBR boot manager | BootManager | `~/cs/bootman/MBR` (BootManagerController.cpp:47) |
| PowerStatus, Screenshot, Login | own options | each app | `PowerStatus settings`, `Screenshot_settings`, `/sys/s/x-vnd.Haiku-Login/Shelf` |
| Stock apps (about 20) | app-local preferences | each app | Terminal/, WebPositive/, MediaPlayer/, ShowImage_settings, etc. These are app preferences, not system settings. |

## 4. Hidden settings (no GUI)

| setting | storage | who reads it | notes |
|---|---|---|---|
| syslog_buffer_size, syslog_debug_output, syslog_time_stamps | `~/cs/kernel/drivers/kernel` | kernel debug.cpp:1494-1497,1887-1899 | Any safe-mode key is also read from the kernel file (safemode_settings.cpp:185-192). |
| serial_debug_output, serial_debug_port, serial_debug_speed | kernel | arch_debug_console.cpp:488-506; pc_serial Driver.cpp:293 | |
| bluescreen, debug_screen, emergency_keys, disable_onscreen_paging | kernel | debug.cpp:1887-1899; blue_screen.cpp:621 | |
| load_symbols | kernel | kernel elf.cpp:2885; loader elf.cpp:659 | |
| bochs_debug_output, laplinkll_debug_output, qemu_single_step_hack | kernel | bochs.cpp:35; laplinkll.cpp:457; arch_user_debugger.cpp:1218 | netconsole is dead code (`#if 0`) |
| acpi, apm | kernel | acpi BusManager.cpp:186; apm.cpp:299 | |
| guarded_heap_options, guarded_heap_for_object_caches, kernel_malloc | kernel | guarded_heap.cpp:702; heaps.cpp:107,190 | |
| Safe-mode keys: disable_smp, disable_acpi, disable_apic, disable_ioapic, disable_x2apic, disable_pat, disable_smep_smap, disable_hyperthreading, disable_ide_dma, disable_bios_calls, disable_user_addons, fail_safe_video_mode, 4gb_memory_limit, 256tb_memory_limit | kernel file, or the boot loader safe-mode menu | safemode_defs.h:9-24 and the readers there | The boot menu's safe-mode screen is a GUI, but only for one boot. |
| ehci_polling | `/safemode/` | ehci.cpp:561 | |
| vesa: nvidia_scaling, mode, bios_patching | `~/cs/kernel/drivers/vesa` | bios_ia32/video.cpp:273,296; vesa.cpp:448 | Mode is written by Screen; native_mode is written by the CP boot page. |
| intel_extreme: hardware_cursor, dump_rom | `kernel/drivers/intel_extreme` | intel_extreme.cpp:62; bios.cpp:252 | |
| virtio_gpu: all_outputs (Renga) | `kernel/drivers/virtio_gpu` | virtio_gpu.cpp:191 | |
| nvidia: about 20 keys (accelerant, hardcursor, usebios, switchhead, …) | `kernel/drivers/nvidia.settings` | drivers/graphics/nvidia/driver.c:1441-1513 | |
| pci mechanism | `kernel/drivers/pci` | X86PCIController.cpp:65 | |
| usb_scsi, dos/FAT, audio drivers (hda, emuxki, auich, …), nbd, nfs | `kernel/drivers/<name>` | e.g. fat kernel_interface.cpp:202; hda_multi_audio.cpp:92 | |
| package blocklist | `/sys/s/packages`, `~/cs/global/packages` | packagefs PackageSettings.cpp:198-219 | |
| debug_server default_action, executable_actions | `~/cs/system/debug_server/settings` | DebugServer.cpp:119-134 | Harness images ship one (3rdparty/ce/Jamfile:42-45). |
| Wayland fractional scale (Renga) | `~/cs/Renga/wayland_fractional_scale` | RengaProtocols.cpp:299,332 | no writer in src |
| video acceleration (Renga) | `~/cs/system/video_acceleration` | VideoAcceleration.cpp:54 | no GUI writer found |
| Deskbar width, switcherLoc; Tracker DesktopFilePanelRoot, ShowSelectionWhenInactive | deskbar settings; TrackerSettings | BarApp.cpp:244; TrackerSettings.cpp:234-269 | |
| env DISABLE_ASLR | environment | team.cpp:1536 | |
| env MALLOC_DEBUG, MALLOC_OPTIONS | environment | malloc_debug_api.cpp:153; openbsd malloc.c:572 | |
| env LD_PRELOAD, LD_PRELOAD_ADDONS, LIBRARY_PATH, ADDON_PATH | environment | runtime_loader elf.cpp:114,537; runtime_loader.cpp:78-84 | |
| env TARGET_SCREEN | environment | AppMisc.cpp:223 | |
| env SAFEMODE | environment | tracker Utilities.cpp:1684; AutoMounter.cpp:113 | |
| env TRANSLATORS | environment | TranslatorRoster.cpp:1301 | |
| env RENGA_XWM_DEBUG (Renga) | environment | RengaXwmGlue.c:54 | the only RENGA_* variable |
| env HAIWAY_FRAMERATE_LIMIT, XDG_RUNTIME_DIR | environment | HaikuCompositor.cpp:154; WaylandServer.cpp:431 | |
| env GDK_SCALE, QT_SCALE_FACTOR | environment | bin/linux/linux.cpp:566,573 | set by `linux` unless already present |
| CLI-only settings tools | — | src/bin: setdecor, setcontrollook, screenmode, dpms, ffm, modifiers, setusbconfig, autologin, safemode, get_driver_settings, setvolume, installsound, keymap, bootstate, lkpictl, pkgman, rengadisk | These mostly duplicate GUI settings. The exceptions are ffm, autologin and setusbconfig, which have no preference GUI found. |

## 5. Observations

### Pages that only launch an app
- 21 of the 28 pages are list+launch (`ControlPanel.cpp:796-831`). Their bullet lists are static text from `kSettings`, not controls.
- Five pages have no `kSettings` entries, so they show only a heading and the Open button: keymap, screensaver, sounds, printers, and (in effect) deskbar/tracker for their stock options.
- Two of the launched targets are thin launchers that only open another program's window:
  - The Deskbar pref opens Deskbar's own window.
  - The Tracker pref opens Tracker's own window.

### Settings with no page or not searchable
- **Preference apps in the image with no page:** DataTranslations, E-mail, FileTypes, Media.
- **Options missing from the search index:**
  - Deskbar: Renga start button, "Window switcher lists Linux programs".
  - Tracker: "Prefetch folder menus".
  - Every stock Deskbar and Tracker option.
  - mount_server (in Tracker > Disk mount).
  - Notifications: D-Bus services.
  - ScreenSaver: inhibit.
  - Network: connectivity and band preference.
  - Input: acceleration profile.
  - Keymap: shortcut key.
  - SoftwareUpdater options.
  - Workspaces app options.
  - LinuxKPI per-driver settings.
  - SystemLogs: kdl_unattended_restart.
  - Locale formats.
- **No writer at all:** `Renga/wayland_fractional_scale`, `system/video_acceleration`.

### Search mismatch
- "Shortcut key (Ctrl or Alt)" is indexed under **appearance** (`control_panel_index.h:207`). The setting actually lives in Keymap (`KeymapWindow.cpp:115-122`) and Welcome (`Welcome.cpp:311-313`). The Appearance app does not contain it.

### Duplicates (one setting, several places)
1. **Workspace count:** Displays page spinner (`DisplaysView.cpp:216`), Screen pref columns/rows (`ScreenWindow.cpp:256-264`), Workspaces app menu (`Workspaces.cpp:863-928`), CP Windows page add/remove (`WindowsPage.cpp:421-423`).
2. **Workspace names:** CP Windows page and the Workspaces app, both writing `window_layouts`.
3. **Streamer mode and hide-from-capture:** CP Streaming page and the ScreenRecording pref, plus its CLI.
4. **Audio:** Audio pref, CP Audio page and Media pref all have outputs, inputs, gain, mute and per-app volume. ApplicationVolumesView is compiled into Media and the CP (`Jamfile:37`).
5. **Desktop background:** Backgrounds pref, Screen's "Backgrounds…" button, CP Windows page "Wallpaper", ShowImage "Use as background", Tracker "Background" add-on.
6. **`kernel/drivers/vesa`** has two GUI writers: Screen (mode) and the CP boot page (native_mode). The CP keeps other lines when it rewrites the file (`ControlPanel.cpp:396-421`).
7. **Boot settings:** boot_state and auto-recovery are on the CP boot page and in BootMenu. There is a single writer, because the CP shells out to the BootMenu CLI (`ControlPanel.cpp:576-591`).
8. **Deskbar clock options:** Time pref and the Deskbar clock menu.
9. **Renga package guard:** Repositories and HaikuDepot.
10. **Shortcut key:** Keymap and Welcome.
11. **Search fields:** Audio has its own search (`AudioSettingsView.cpp:515,960,1781`) next to the CP's global search.

### Signatures and paths other programs launch (constraints on keeping legacy apps)

By signature:
- **Time** (x-vnd.Haiku-Time): Deskbar TimeView.cpp:217; dstcheck.cpp:154; launch job data/launch/user:44 (`Time --update`).
- **Repositories:** HaikuDepot MainWindow.cpp:531; SoftwareUpdater UpdateManager.cpp:134.
- **Network:** NetworkStatus NetworkStatusView.cpp:758.
- **Backgrounds:**
  - WindowsPage.cpp:657.
  - ShowImageWindow.cpp:1076, which uses the lower-case form.
  - A Tracker add-on symlink to `/boot/system/preferences/Backgrounds` (build/jam/packages/Haiku:478).
- **Screen:** Workspaces.cpp:56,739.
- **FileTypes:** People PeopleApp.cpp:239; Tracker FileType add-on FileType.cpp:16.
- **Mail:** mail_daemon DeskbarView.cpp:240; Mail MailApp.cpp:358.
- **BluetoothPrefs:** bluetooth_server DeskbarReplicant.cpp:155.
- **Renga-Audio and Media:** desklink MediaReplicant.cpp:292-298; VolumeWindow.cpp:138.
- **AudioDeviceAgent:** AudioKeysFilter.cpp:34,207.

By path:
- CP page table: 22 preference paths (`control_panel_index.h:47-139`).
- `BootMenu` as a CLI:
  - ControlPanel.cpp:577-591.
  - SystemLogs ReportArchive.cpp:329.
  - Deskbar "Restart into > Other systems…" (DeskbarMenu.cpp:415).
- Welcome: Network and Gamepads (Welcome.cpp:825,844).
- app_server runs `/boot/system/preferences/ScreenRecording` as its capture agent (ScreenCaptureDefs.h:78; ScreenCaptureManager.cpp:1252). Moving or renaming it breaks screen-capture prompts.
- About 15 harness tests hard-code `/boot/system/preferences/{Media,Audio,Input,Gamepads,BootMenu,ScreenRecording}`, for example `3rdparty/ce/tests/media/media_ui_test.cpp:232`.
- Deskbar "Preferences" menu links are generated for every SYSTEM_PREFERENCES entry (packages/Haiku:567-575). `/boot/system/preferences` is in the default PATH (data/system/boot/SetupEnvironment:30).

### Stale references and other notes
- `data/system/boot/first_login/default_deskbar_items.sh:13` runs `/boot/system/preferences/KeymapSwitcher`, which no Jamfile builds.
- Joysticks is built (src/preferences/Jamfile:12) but not in either image list.
- **Roadmap:** there is no "Where Kasen's settings go" heading. The table near F-28 is "Where Lumina's settings go" (RENGA_MASTER_ROADMAP.md:1331).
  - It plans categories (Desktop and taskbar, Keyboard, Accessibility) and pages (Style, Effects, Desktop shell, Motion and transparency) that `kPages` does not have.
  - F-28's "Completed" entry (:1318) names 4 built-in pages. The code has 7 (adding devices, renguin, workspaces).
- Two pages open the same program: `streaming` and `screenrecording` both point to ScreenRecording (`control_panel_index.h:75,79`).
- Three pages open apps that are not preferences:
  - devices: LinuxKPIManager.
  - doctor: RengaDoctor.
  - welcome: Welcome.
- Category placement is uneven: Printers and Bluetooth sit at the end of the table under Hardware, after the Appearance pages (`:136-139`). The sidebar groups by category, so only the order inside Hardware is affected.
