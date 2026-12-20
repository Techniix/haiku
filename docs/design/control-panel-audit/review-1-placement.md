# Review 1 of 3: where every setting lives (M-15 item 5)

Scope: placement, duplicates, gaps, legacy fate, build order. Usability, wording, looks and scaling belong to reviews 2 and 3.
Source: the Renga tree (ce/main at `e50608758f`), read-only. CP = Control Panel. `~/cs` = `~/config/settings`, `/sys/s` = `/boot/system/settings`.

The inventory's claims I relied on were checked in source: kPages/kSettings, `_MakePage`, PreferencePage, the Keymap shortcut key, the Deskbar and Tracker Renga options, the Screen-only controls, the Workspaces and Welcome launches, the TimeView scripting, the test launch paths and the Renga settings files. One correction: kPages is at `control_panel_index.h:46-140`, not `:44-140`. The inventory's other `:NN` index cites are 1-2 lines early.

## 0. Rules this review applies

- **R1, one home.** Each setting has one CP page. Search returns only that page.
- **R2, quick controls.** A control placed where the thing is used may also write the setting. Examples: the Deskbar clock menu, the Workspaces replicant menu, the Deskbar volume slider, Welcome's first-run steps, and HaikuDepot's in-app guard. These do not count as a second place, as long as they write the same storage and the CP page is the indexed home. The maintainer should confirm R2; without it, §2 items 1, 2, 8, 9 and 10 need UI removed.
- **R3, legacy apps.** A legacy app keeps every control it has today. Under R1 the app is not a "place". It is the compatibility surface, reached from the "Legacy settings" group.
- **R4, the search index.** The index (`kSettings`) lists a setting only on the page that actually shows it, or that page's "Open … " button. Today `boot` lists "Boot menu timeout" and "Default system" (`control_panel_index.h:199,204`), but the boot page has neither. Its button opens BootMenu, so the entries are only reachable indirectly.

## 1. Proposed tree and home of every setting

### 1a. Sidebar (in order)

Today the sidebar has 5 categories and 28 pages. The proposal has 8 categories plus Legacy, and 31 pages: 25 kept or renamed, 1 split, 5 new.

The tree follows the maintainer's 2026-11-09 direction (RENGA_MASTER_ROADMAP.md:1331-1342: a Keyboard category, a Desktop and taskbar category, Appearance holding Style and Windows). Lumina's pages (Effects, Motion and transparency, Desktop shell) come later and slot into it; no Lumina code exists in src.

| # | Category | Page id (new = ★) | Title | Built-in today? |
|---|---|---|---|---|
| 1 | Hardware | displays | Displays | yes |
| 2 | | audio | Audio | yes |
| 3 | | sounds | Sound events (moved from Appearance) | no |
| 4 | | gamepads | Gamepads | no |
| 5 | | printers | Printers | no |
| 6 | | bluetooth | Bluetooth | no |
| 7 | | devices | Devices and drivers | yes (read-only) |
| 8 | | power ★ | Power and screen off (screen-off delay, DPMS; later: lid and battery) | — |
| 9 | Keyboard and mouse | input → **mouse** | Mouse and touchpad | no |
| 10 | | keymap → **keyboard** | Keyboard (layout, repeat, delay, modifiers, shortcut key Ctrl/Alt) | no |
| 11 | | shortcuts | Shortcuts (moved from Appearance) | no |
| 12 | Network | network | Network | no |
| 13 | | mail ★ | E-mail accounts | — |
| 14 | Privacy | streaming | Streaming and privacy | yes |
| 15 | | screenrecording | Screen recording | no |
| 16 | Appearance | appearance | Appearance (Style) | no |
| 17 | | workspaces | Windows and workspaces | yes |
| 18 | | backgrounds | Backgrounds | no |
| 19 | | screensaver | Screen saver | no |
| 20 | Desktop and taskbar | deskbar | Deskbar | no |
| 21 | | tracker | Files and desktop (Tracker) | no |
| 22 | | notifications | Notifications (moved from System) | no |
| 23 | System | software | Software and updates | no |
| 24 | | boot | Startup and recovery | yes |
| 25 | | time | Date and time | no |
| 26 | | locale | Language and region | no |
| 27 | | storage ★ | Storage and memory (swap, auto-mount) — replaces `memory` | — |
| 28 | | filetypes ★ | File types and translators | — |
| 29 | | renguin | Linux programs (Renguin) | yes |
| 30 | Help | welcome | Welcome | no |
| 31 | | doctor | Hardware report | no |
| — | **Legacy settings** (collapsed, last) | legacy-* | one entry per preference app, alphabetical, launching it with `--legacy` | — |

Page-id rule: renamed pages keep their old id as an alias in `find_page`, so `--page input`, `--page keymap` and `--page memory` keep working. Workspaces.cpp:773-777, the Deskbar search, the tests and any user scripts use these ids.

Category order follows how often each is used (hardware and input first, Help last). Today Printers and Bluetooth are filed after the Appearance pages (`control_panel_index.h:136-139`); the new table order fixes this.

### 1b. Every setting: one home

"→ link" means the old place becomes a button or link to the home page. "legacy" means the legacy app keeps it (R3).

| Setting | Today's place(s) | Proposed home | Note |
|---|---|---|---|
| Display, resolution, refresh, scale, rotation, primary, mirror, enable, position, VRR, HDR, colour profile | Displays page; Screen | displays | Screen → legacy |
| Brightness, combine, swap, laptop panel, video format | Screen only (ScreenWindow.cpp:238,519,538,559) | displays | Add to DisplaysView. Until then Screen stays "partly". |
| Write only changed pixels (front copy) | Displays page | displays | — |
| Graphics card information | Displays page | displays | — |
| Hardware video decoding (`~/cs/system/video_acceleration`) | none (VideoAcceleration.cpp:54) | displays ★ | Gap: reader only, no writer. |
| Workspaces count spinner | Displays page (DisplaysView.cpp:216) | workspaces | Remove from Displays and keep a link. Duplicate 1. |
| Show Wayland programs; run X11 programs | Displays page; Screen; Screen CLI | renguin | These control Linux GUI programs, not displays. Displays → link. |
| Output, input, per-app volume, devices, microphone, presets, policies, ducking, virtual and combined devices, mirror outputs, low latency | Audio page; Audio app; Media (part) | audio | Audio app fully replaced. |
| Mute-all-mics key, push-to-talk (`Media/audio_keys`) | Audio › Microphone | audio | Index it (missing today). |
| Media node parameters, video in/out, default nodes, restart media server, add-on settings (multi_audio, OSS, ESD, MIDI) | Media only | audio › "Advanced (Media)…" → legacy Media | Keep in Media (expert). Index "media server", "video input", "midi" under audio so search finds the button. |
| Event sounds | Sounds | sounds | — |
| Gamepads: pads, tester, rumble, LEDs, Guide overlay, notifications, raw access, quiet mode, tuning, mapping, keyboard/mouse mapping, profiles | Gamepads | gamepads | List+launch until built in. |
| Joystick port/calibration | Joysticks (not in image) | none | Not shipped; leave out (see §4). |
| Printers, default printer, jobs | Printers | printers | — |
| Bluetooth local device, remote devices, inquiry | Bluetooth | bluetooth | — |
| Device and driver list; Wi-Fi statistics | Devices page | devices | — |
| LinuxKPI per-driver enable and parameters (`kernel/drivers/<drv>`) | LinuxKPIManager "settings" window | devices (per-driver "Settings…" on the row) | Index it (missing today). |
| Screen off / DPMS | ScreenSaver "turn off screen"; `dpms` CLI | power ★ | Move the home here; ScreenSaver → link. |
| PowerStatus display options | PowerStatus replicant | stays in PowerStatus | App-local, not system. |
| Mouse type, focus mode, first click, double-click, speed, acceleration, acceleration profile, hardware drag pointer, scrolling; touchpad | Input; `ffm` CLI (focus) | mouse | `ffm` is a CLI duplicate of focus mode. Keep it; no GUI change needed. |
| Key repeat rate, delay | Input | keyboard | Input splits over two pages. |
| Keymap, layout, modifiers, dead keys | Keymap; `keymap`, `modifiers` CLI | keyboard | — |
| Shortcut key Ctrl/Alt | Keymap (KeymapWindow.cpp:115-122); Welcome (Welcome.cpp:311-313); **indexed under appearance** (index:218) | keyboard | Fix the index. Welcome stays as a first-run quick control (R2). |
| Shortcuts table | Shortcuts | shortcuts | — |
| Zone/snap keyboard shortcuts | Windows page | workspaces | Shortcuts page shows a read-only line, "Window shortcuts: Windows and workspaces →" (roadmap :1340). |
| Profile, interfaces, IP/DNS, Wi-Fi, services, Deskbar status, connectivity check, 5/6 GHz, minimum signal | Network | network | Index connectivity and band (missing today). |
| Mail accounts, protocols, filters, check interval, status window | E-mail | mail ★ | List+launch first. |
| Streamer mode and its parts; hide marked windows; choose windows | Streaming page; ScreenRecording; its CLI | streaming | Duplicate 3. |
| Per-app capture permissions, indicator, prompt | ScreenRecording | screenrecording | — |
| Colours, fonts, antialiasing, decorator, control look | Appearance; `setdecor`, `setcontrollook` CLI | appearance | — |
| Snap layouts, gap, zones, rules, tab menu, tab double-click, arrangements, workspace names/sets, add/remove workspace, switcher "+" | Windows page; Workspaces app (names, count) | workspaces | — |
| Workspace columns/rows (layout) | Screen (ScreenWindow.cpp:256-264) | workspaces | Today the CP page can add and remove workspaces but cannot set the grid shape. |
| Desktop background per workspace | Backgrounds; Screen "Backgrounds…" button; Windows page "Wallpaper" button; ShowImage; Tracker add-on | backgrounds | Duplicate 5. |
| Screen saver, delay, password, corners, module, inhibit | ScreenSaver | screensaver | Index "inhibit" (missing today). |
| Deskbar stock options (recent items, sort, Tracker first, expand, labels, icon size, location, on top, auto-raise, auto-hide) | Deskbar window | deskbar | Index all of them (none are indexed). |
| Deskbar Renga options (search, calculator, files, Restart into, per-app recent docs, Renga start button, switcher lists Linux programs) | Deskbar window | deskbar | The last two are not indexed. |
| Deskbar width, switcher location | none (set by dragging) | stays hidden | Direct manipulation is the UI. |
| Deskbar menu contents | Tracker folder | deskbar ("Edit menu…") | — |
| Show replicants | Deskbar menu | deskbar | The Deskbar menu item stays as a quick control. |
| Clock show/seconds/weekday/zone | Time; Deskbar clock menu | time | Duplicate 8; R2. |
| Tracker desktop options, windows options, Renga options (folder sizes, keep both, Terminal here, Quick Look, batch rename, type filter, prefetch), volume icons | Tracker window | tracker | Prefetch and all stock options are not indexed. |
| Auto-mount all/BFS/none, initial mount, eject on unmount (`~/cs/mount_server`) | Tracker › Disk mount | storage ★ | The Tracker window keeps it (legacy). |
| Tracker templates, Go menu, shelf, per-window state | Tracker / node attributes | stays in Tracker | Data and window state, not settings. |
| Notification enable, duration, position, width, per-app mute | Notifications | notifications | — |
| D-Bus session services (`~/cs/Renga/dbus`) | Notifications › General (GeneralView.cpp:71-112) | notifications | Index it (missing today). |
| Repositories | Repositories | software | — |
| Renga package guard | Repositories; HaikuDepot | software | Duplicate 9; R2 for HaikuDepot. |
| SoftwareUpdater options | SoftwareUpdater | software | Index it (missing today). |
| Package blocklist (`/sys/s/packages`) | none | stays hidden | Recovery tool; wrong use breaks booting. |
| boot_state, auto-recovery, native resolution at start, restore points, keep N | Boot page; BootMenu (two of them) | boot | — |
| Boot menu timeout, default entry, show menu every start, show volume system, Restart into, restore defaults | BootMenu only | boot | Move them in through the existing BootMenu CLI (`--set-timeout`, `--set-default`, `--list`, `--restart-into`, BootMenu.cpp:28-42). |
| KDL unattended restart | SystemLogs (SystemLogs.cpp:116-127) | boot | SystemLogs keeps its switch (R2: it is used in context). |
| Automatic login (`autologin` CLI) | CLI only | boot ★ ("Log in automatically") | Gap. |
| MBR boot manager | BootManager app | boot › "Boot manager (MBR)…" → app | An installer-type tool; link only. |
| Date/time, RTC GMT/local, zone, NTP | Time | time | — |
| Languages, formats, translated names | Locale | locale | Index "formats" (missing today). |
| Swap on/off, volume, size | VirtualMemory | storage ★ | Old id `memory` aliased. |
| MIME types, app types, sniffer rules | FileTypes | filetypes ★ | List+launch. |
| Translators and their settings | DataTranslations | filetypes ★ | List+launch. |
| 17 Renguin switches, per-program hide/options, display scale, traces, Linux Deskbar entries | Renguin page; RenguinManager | renguin | — |
| Wayland fractional-scale switch (`Renga/wayland_fractional_scale`) | none | stays hidden | Superseded by the renguin display scale. It is only a fallback (RengaProtocols.cpp:299-323). |
| Welcome don't-show-again | Welcome | welcome | — |
| Installer wizard/classic | Installer | stays in Installer | App-local. |
| Partition-table backups | DriveSetup, Installer | stays | Data, not a setting. |
| Workspaces app frame/title/border/on top/auto-raise/wheel | Workspaces menu | stays in Workspaces | App-local view options. |
| keystore passwords | apps; Notifications secret prompt | stays hidden for now | A future "Passwords" page under Privacy. Listed in §3. |
| Kernel debug, serial, guarded heap, safe-mode keys, driver keys (vesa, intel_extreme, nvidia, virtio_gpu, pci, usb_scsi, FAT, audio drivers), debug_server, env vars, setusbconfig | files / env / CLI | stay hidden | See §3b. |

## 2. Duplicates and resolution

| # | Setting | Places today | Stays | The others become |
|---|---|---|---|---|
| 1 | Workspace count | Displays spinner; Screen rows/cols; Workspaces app menu; Windows page add/remove | **workspaces** | Displays: remove the spinner (DisplaysView.cpp:216-218) and add a line "Workspaces: Windows and workspaces →". Screen: legacy. Workspaces app: "Change workspace count…" (Workspaces.cpp:739-740) launches `ControlPanel --page workspaces` instead of the Screen signature. Add/remove stay as R2 quick controls. Add a columns/rows control to the page so Screen is not needed for it. |
| 2 | Workspace names | Windows page; Workspaces app | workspaces | Workspaces rename: R2, same storage (`window_layouts`). |
| 3 | Streamer mode, hidden windows | Streaming page; ScreenRecording; its CLI | streaming | ScreenRecording keeps it (legacy). The CLI stays (tests: capture_privacy_test.cpp:357-361). |
| 4 | Outputs, inputs, gain, mute, per-app volume | Audio page; Audio app; Media | audio | The Audio app opens the page. In Media, per-app volume (ApplicationVolumesView) stays (legacy). Its index entry and the desklink "Media preferences" item (MediaReplicant.cpp:297) are relabelled "Advanced audio (Media)". |
| 5 | Desktop background | Backgrounds; Screen button; Windows page "Wallpaper"; ShowImage; Tracker add-on | backgrounds | Windows page "Wallpaper" (WindowsPage.cpp:657) shows the CP backgrounds page instead of launching the app. The Screen button is legacy. ShowImage and the Tracker add-on are actions, not settings; they stay as they are. |
| 6 | `kernel/drivers/vesa` | Screen (mode); boot page (native_mode) | not a duplicate | Different keys in one file. The CP already preserves the other lines (ControlPanel.cpp:396-421). Add a test that Screen writing `mode` keeps `native_mode`. |
| 7 | boot_state, auto-recovery | Boot page; BootMenu | boot | Already one writer (the CP shells out to the BootMenu CLI, ControlPanel.cpp:576-591). BootMenu is legacy once §5 piece 6 lands. |
| 8 | Deskbar clock options | Time; clock menu | time | Clock menu: R2. Time window: legacy. |
| 9 | Renga package guard | Repositories; HaikuDepot | software | HaikuDepot: R2 (in-app). Repositories: legacy. |
| 10 | Shortcut key | Keymap; Welcome; wrong index entry | keyboard | Move the index entry from `appearance` to `keyboard`. Welcome: R2. Keymap: legacy. |
| 11 | Search field | CP global search; Audio's own search (AudioSettingsView.cpp:515,960,1781) | CP search | When embedded in the CP, hide Audio's field and feed Audio's per-control entries into `kSettings`. The Audio app keeps its field. |
| 12 | Scale | Displays scale; Renguin display scale; `GDK_SCALE`/`QT_SCALE_FACTOR` set by `linux` (linux.cpp:566-573); wayland_fractional_scale | displays (system scale); renguin (Linux override) | Renguin's default should be "follow the display scale", with an explicit override. The env vars stay internal; the fractional switch stays hidden. Needs a design decision; flag to the maintainer. |
| 13 | Wayland/X11 switches | Displays; Screen; Screen CLI | renguin | Displays: link. Screen: legacy. The CLI stays (wayland_test.cpp:1755). |
| 14 | Two pages open one program | `streaming` and `screenrecording` → ScreenRecording | both pages | Not a duplicate setting. The `screenrecording` page should open ScreenRecording on its permissions tab (needs a `--page` argument). |
| 15 | Deskbar menu search vs CP index | MenuSearch indexes the `deskbar/menu/Preferences` symlinks (MenuSearch.cpp:416-436) and the CP index | CP index | Once the Preferences links become "Legacy settings", MenuSearch must skip that folder or rank it below CP pages. Otherwise every query returns a CP page and the legacy app. |

## 3. Missing

### 3a. Settings with no GUI that should get one
| Setting | Storage | Home | Why |
|---|---|---|---|
| Hardware video decoding (auto/off/back end) | `~/cs/system/video_acceleration` (VideoAcceleration.cpp:40-70) | displays | A Renga feature with a reader and no writer; it breaks the GUI rule. |
| KDL unattended restart | `kernel/drivers/kernel` | boot | Recovery behaviour belongs with recovery. Today only SystemLogs shows it. |
| Automatic login | `autologin` CLI | boot | The user-visible start-up behaviour has no GUI. |
| Auto-mount | `~/cs/mount_server` | storage | Its GUI is hidden inside Tracker's window. |
| Screen off (DPMS) | `dpms` CLI; ScreenSaver | power | No power page exists. |
| Workspace grid shape | `app_server/workspaces` | workspaces | Only the legacy Screen app has it. |
| Boot timeout/default/always show/volume system | `kernel/drivers/kernel` | boot | Only the BootMenu app has them, although they are indexed under `boot`. |
| Passwords (keystore) | `keystore_database` | privacy › passwords (later) | No GUI anywhere; low priority. |

### 3b. Stay hidden (with reason)
- **Kernel debug, serial and syslog keys; guarded heap and kernel_malloc; bochs/laplink/qemu hacks; load_symbols.** Developer-only. A wrong value can hang or slow the boot. The boot loader menu and the CLI suffice.
- **Safe-mode keys.** The boot loader safe-mode menu is the right one-boot GUI. A persistent GUI would invite unbootable systems. Auto-recovery already covers users.
- **Driver keys** (vesa nvidia_scaling/mode/bios_patching, intel_extreme, nvidia ×20, virtio_gpu all_outputs, pci mechanism, usb_scsi, FAT, audio drivers, nbd, nfs, ehci_polling). These are hardware workarounds. If they surface at all, it should be through the per-driver "Settings…" on the Devices page, not separate pages.
- **debug_server actions; package blocklist; launch jobs.** Expert or recovery tools; the harness depends on the debug_server file (3rdparty/ce/Jamfile:42-45).
- **Environment variables** (DISABLE_ASLR, MALLOC_*, LD_*, TARGET_SCREEN, SAFEMODE, TRANSLATORS, RENGA_XWM_DEBUG, HAIWAY_FRAMERATE_LIMIT, XDG_RUNTIME_DIR, GDK_SCALE/QT_SCALE_FACTOR, and the video acceleration variable). Per process, not settings.
- **setusbconfig; Deskbar width and switcher location; Tracker DesktopFilePanelRoot and ShowSelectionWhenInactive; registrar recent lists; Tracker window state.** Developer tools, direct manipulation, or data rather than settings.
- **Wayland fractional-scale switch.** Superseded (§2 item 12).

### 3c. Renga features lacking a page
- Hardware video acceleration: no GUI at all (§3a).
- Power: no page. Screen-off lives in ScreenSaver; there is no power-button action setting (power_button_monitor.cpp only listens).
- D-Bus services: a page exists (Notifications), but the setting is not indexed.
- LinuxKPI per-driver settings: reachable only through LinuxKPIManager. The Devices page needs a per-row "Settings…".
- Audio keys: they have a GUI but are not indexed.
- No feature lacks storage-backed settings and a page beyond these. Installer mode and disk backups are app-local.

### 3d. Search index gaps and wrong categories
- Wrong page: "Shortcut key (Ctrl or Alt)" → `appearance` (index:218). It belongs on keyboard.
- Lies (indexed on a page that lacks them): "Boot menu timeout" and "Default system" on `boot` (index:199,204). "Restart into another system" (:198) is only the BootMenu button.
- Not indexed:
  - Deskbar: Renga start button, switcher lists Linux programs, every stock option.
  - Tracker: prefetch, every stock option, Disk mount.
  - Notifications: D-Bus, position, width.
  - ScreenSaver: inhibit, delay, password, corners.
  - Network: connectivity check, band, minimum signal, services, DNS.
  - Input: acceleration profile, focus mode, first click, scrolling, touchpad, hardware drag pointer.
  - Keymap: modifiers, dead keys.
  - Appearance: decorator, control look, antialiasing.
  - Locale: formats.
  - Time: RTC, clock options.
  - Others: SoftwareUpdater, LinuxKPI per-driver settings, KDL unattended, audio keys, Media advanced, FileTypes, DataTranslations, E-mail, Printers (0 entries), Sounds (0), Screen saver (0), Keymap (0).
- Wrong categories: Sounds, Shortcuts and Screen saver sit under Appearance; Welcome and Hardware report under System (they are tools); Notifications under System. The proposal fixes these.
- Test needed: every `kSettings` entry's page must hold a view named for it (or be a PreferencePage). That catches lies like `boot:199`.

## 4. Legacy settings: fate of each preference app

Mechanism, needed once in a shared helper (`headers/private/shared/legacy_redirect.h`):
- A legacy app launched with **no arguments and no refs** runs `ControlPanel --page <id>` and quits.
- `--legacy` (or Shift held at launch) opens the app as today.
- Any other argument or CLI flag keeps today's behaviour. This keeps `Time --update`, `BootMenu --set-*`, `ScreenRecording --streamer-mode`, `Audio --page/--advanced/--device` and `Screen --wayland` working.
- Known follow-up messages must be forwarded. TimeView launches the Time app, then sends it 'SlCk' (TimeView.cpp:217-221). If Time redirects, that message must map to `--page time`.
- The CP page shows "Open legacy <App>…" (launch with `--legacy`) in place of today's "Open <App>…".
- `/boot/system/preferences/*` paths, signatures and the files stay. Nothing moves on disk.

| App | Fate | Page | Constraints |
|---|---|---|---|
| Audio | **Fully replaced now** → redirect | audio | Tests launch it bare by path: media_sound_test.cpp:63; media_devnotify_test.cpp:68; ui_large_font_test.cpp:465-468 (empty args). These must add `--legacy`. desklink (MediaReplicant.cpp:292) and the AudioDeviceAgent prompt launch by signature, so a redirect is desired there. |
| BootMenu | **Fully replaced after piece 6** → redirect | boot | CLI used by ControlPanel.cpp:577-591, SystemLogs ReportArchive.cpp:329, bootmenu_ui_test.cpp:40 (that test needs `--legacy`). Deskbar "Other systems…" opens it via refs (DeskbarMenu.cpp:413-418), so it should go to `ControlPanel --page boot`. Refs launches must therefore redirect too; or Deskbar is changed. |
| ScreenRecording | Partly → stays, linked | streaming, screenrecording | **Never redirect.** app_server runs it as the capture agent by path (ScreenCaptureDefs.h:78; ScreenCaptureManager.cpp:1252). Five tests drive its CLI. |
| Screen | Partly → stays, linked; redirect after brightness, combine, swap, laptop panel, video format and workspace grid move | displays | Workspaces.cpp:56,739 (changed in piece 3); wayland_test.cpp:1755 (CLI). |
| Deskbar (pref) | Partly → stays (thin launcher) | deskbar | Becomes "fully" only when the Deskbar options are built into the CP. Deskbar's own window stays (x-vnd.Be-TSKB). |
| Tracker (pref) | Partly → stays (thin launcher) | tracker | The same, for Tracker. |
| Input | Partly → stays, linked (until built in) | mouse, keyboard | hw_cursor_test.cpp:515-517 launches it by signature and scripts its window. That test needs `--legacy` once Input redirects. |
| Keymap | Partly → stays | keyboard | — |
| Gamepads | Partly → stays | gamepads | Welcome.cpp:844; gamepad_ui_test. Large CLI; never redirect on arguments. |
| Network | Partly → stays | network | NetworkStatusView.cpp:758 (signature); Welcome.cpp:825. |
| Time | Partly → stays | time | TimeView 'SlCk'; dstcheck.cpp:154; launch job `Time --update` (data/launch/user:44). |
| Repositories | Partly → stays | software | HaikuDepot MainWindow.cpp:531; SoftwareUpdater UpdateManager.cpp:134. |
| Backgrounds | Partly → stays | backgrounds | ShowImage uses the lower-case signature (ShowImageWindow.cpp:1076); a Tracker add-on symlinks the path (packages/Haiku:478). |
| Appearance, Locale, Notifications, Printers, ScreenSaver, Shortcuts, Sounds, VirtualMemory, Bluetooth | Partly (list+launch) → stay, linked | their pages | Bluetooth: bluetooth_server DeskbarReplicant.cpp:155. Each becomes "fully" when its page is built in. |
| Media | Not covered → stays as is | audio › Advanced button | AudioSettingsView.cpp:1582, MediaReplicant.cpp:297, five media tests. |
| FileTypes | Not covered → stays as is | filetypes (list+launch) | People PeopleApp.cpp:239; Tracker FileType add-on. |
| DataTranslations | Not covered → stays as is | filetypes (list+launch) | — |
| E-mail | Not covered → stays as is | mail (list+launch) | mail_daemon DeskbarView.cpp:240; Mail MailApp.cpp:358. |
| Joysticks | Not in the image → leave out of Legacy | — | Built (src/preferences/Jamfile:12) but not shipped. Superseded by Gamepads. |

**Deskbar "Preferences" menu.** Today it is a folder of symlinks generated from SYSTEM_PREFERENCES (packages/Haiku:567-575). Proposal:
- The top-level entry becomes "Settings", opening `/boot/system/apps/ControlPanel` (an `AddSymlinkToPackage` plus an rdef rename).
- The existing links move into a "Legacy settings" submenu.
- The menu-search filter from §2 item 15 applies.
- `/boot/system/preferences` stays in PATH (SetupEnvironment:30).

**Stale.** `default_deskbar_items.sh:13` runs `/boot/system/preferences/KeymapSwitcher`, which nothing builds. Remove the line or point it at nothing.

## 5. Build order (one PR each)

1. **Index truth.**
   - Change: move the shortcut-key entry to keyboard (still the keymap page for now). Remove or relabel the boot entries the page lacks ("…(in Boot menu app)"). Add the missing entries from §3d for settings that pages already show (D-Bus, prefetch, Renga start button, switcher Linux, audio keys, inhibit, connectivity, formats, KDL), each with the page whose button reaches it.
   - Tests: control_panel_ui_test search checks for each new entry. A new `index_consistency` check: every built-in page's indexed name maps to a named view; no PreferencePage entry appears on two pages.
2. **Tree and ids.**
   - Change: new category order and moves (Sounds → Hardware, Shortcuts → Keyboard and mouse, Notifications → Desktop and taskbar, Welcome and Hardware report → Help), id aliases (`input`→`mouse`, `keymap`→`keyboard`, `memory`→`storage`), a `--page` alias resolver.
   - Tests: `--pages` output order; `--page input|keymap|memory` lands on the new page; the large-font page audit (ui_large_font_test.cpp:444-446) still passes.
3. **Duplicate links.**
   - Change: drop the Displays workspace spinner (keep a link); Workspaces "Change workspace count…" → CP `--page workspaces`; Windows page "Wallpaper" → CP backgrounds; Wayland/X11 switches move to the renguin page with a link on Displays.
   - Tests: control_panel window_page checks for the views' presence and absence; a Workspaces menu test that the CP opens on `workspaces`; wayland_test unchanged (CLI).
4. **Legacy group.**
   - Change: the collapsed "Legacy settings" sidebar group (one item per shipped app; launch with `--legacy`); the "Open legacy <App>…" button label.
   - Tests: the group is collapsed by default; each item launches the right signature; `--search` does not return legacy items ahead of pages.
5. **Redirect helper + Audio.**
   - Change: `legacy_redirect.h`, adopted by Audio (bare launch → `--page audio`; args and `--legacy` keep the app).
   - Tests: bare `Audio` shows the CP audio page and Audio exits; `Audio --legacy` and `Audio --page output` show the app. Update media_sound_test, media_devnotify_test and ui_large_font_test to pass `--legacy`.
6. **Boot page completes.**
   - Change: timeout, default, always show, volume system, Restart into list and restore defaults via the BootMenu CLI; KDL unattended; then BootMenu adopts the redirect (refs launch included).
   - Tests: control_panel boot-page views; round trip through `BootMenu --show`; bootmenu_ui_test with `--legacy`; Deskbar "Other systems…" lands on `boot`.
7. **Deskbar menu.**
   - Change: "Settings" entry → CP; the Preferences links go under "Legacy settings"; MenuSearch skips or demotes that folder.
   - Tests: the Deskbar menu tree check; menu search for "network" returns the CP page first.
8. **Storage page.**
   - Change: swap (VirtualMemory settings file) plus auto-mount (mount_server file and its message).
   - Tests: write/read round trip; mount_server reloads; the `memory` alias.
9. **Displays completes.**
   - Change: brightness, combine, swap, laptop panel, video format; video acceleration choice; workspace grid on the Windows page; then Screen adopts the redirect.
   - Tests: DisplaysView controls; the video_acceleration file is written and read by VideoAcceleration; Workspaces count/grid; the wayland_test Screen CLI is unaffected.
10. **New list+launch pages.**
    - Change: `filetypes` (FileTypes, DataTranslations), `mail` (E-mail), Media advanced entries in the index.
    - Tests: `--pages` lists them; search hits; buttons launch the right signatures.
11. **Devices: per-driver Settings…** (LinuxKPI settings window, reused).
    - Tests: the row button opens the settings for that driver; the file is written.
12. **Power page.**
    - Change: screen-off/DPMS home; ScreenSaver links to it.
    - Tests: the setting round trip; ScreenSaver still honours it.
13. **Built-in pages, one per PR, each followed by redirecting its app:** Keyboard (Keymap + Input keyboard part + shortcut key) → Mouse → Notifications (+ D-Bus) → Deskbar → Tracker → Time → Network → Software → others.
    - Tests per page: a views-present check; a storage round trip against the legacy app's file; the legacy app with `--legacy` still edits the same file; existing signature launchers (§4 table) land on the page.
14. **Scale unification** (§2 item 12). Design first; then the renguin "follow display scale" default.
    - Tests: the wayland scale tests with and without an override.
15. **Cleanup.** Drop the KeymapSwitcher line.
    - Tests: first-login script test.
