# Control Panel audit (M-15 item 5)

M-15 item 5 (2026-12-15) asks for an audit of every setting in the image, three independent reviews with
different focuses, and decisions on which settings move into the Control Panel. The maintainer left the
decisions to the audit and review. This document holds those decisions and the build order. The evidence is
in the files below.

| File | What |
| --- | --- |
| [inventory.md](control-panel-audit/inventory.md) | 5a: 28 Control Panel pages, 27 preference apps (26 in the image), 55 settings elsewhere, 29 hidden settings, with file:line citations |
| [review-1-placement.md](control-panel-audit/review-1-placement.md) | Review 1: where every setting lives; duplicates, gaps, the fate of each preference app, a piece order |
| [review-2-usability.md](control-panel-audit/review-2-usability.md) | Review 2: usability and wording for a new user; search tested with newcomer queries; replacement texts |
| [review-3-looks.md](control-panel-audit/review-3-looks.md) | Review 3: looks, scaling and accessibility; all 112 tour screenshots (28 pages at 100/125/150/200 %) |

Evidence: `control_panel_tour` (`3rdparty/ce/tests/controlpanel/`, opt-in) took the screenshots in QEMU
on 2026-12-16 (run 20261216-151516, 1280x800, light theme). The tree was ce/main at `e50608758f`. The
reviews read code and screenshots and ran nothing on hardware. The architect checked two claims again:
Displays sets a mode with no keep-or-revert step (`DisplaysView.cpp:603`), and the review-3 screenshots
show the 200 % horizontal scroll.

## What the audit found

- **Most pages only point elsewhere.** 21 of 28 pages list their settings as text and offer one
  "Open <program>…" button. Only 7 pages have controls: displays, audio, streaming, boot, devices, renguin
  and workspaces. Four preference apps have no page at all: DataTranslations, E-mail, FileTypes and Media.
- **The same setting lives in several places.** Workspace count can be set in four places, volume and
  outputs in three, the desktop background in five. Two programs write `kernel/drivers/vesa`.
- **Search misses everyday words.** "change wallpaper", "add printer", "dark mode", "screensaver" and
  "default apps" find nothing, and "date" matches "update". The index lists two boot settings the page
  does not have and files the Ctrl/Alt shortcut key under Appearance. About 40 options are not indexed.
- **Some settings break the GUI rule.** Two settings files are read but nothing writes them:
  `system/video_acceleration` and `Renga/wayland_fractional_scale`. There are no pages for power, default
  applications, start-up programs or a dark theme.
- **Scaling.** Ten page/size cases scroll sideways, six of them at 200 %. The sidebar never narrows and
  does not scroll to the open page. The Devices columns are fixed pixels. Nothing has focus at launch,
  and arrow keys in the search results open pages. The window size is not remembered. There are no page
  icons. The audio meters use literal colours, which would break a dark theme.
- **Safety.** Displays changes the resolution with no keep-or-revert countdown. A wrong mode leaves a
  black screen.
- **Translation.** Page titles, descriptions and the listed settings are not marked for translation.

## Decisions

The architect made these decisions on 2026-12-16 from the three reviews; M-14 and M-15 need no approval
step. Where the reviews disagreed, the reason is given.

1. **One home per setting.** Every setting has exactly one Control Panel page, and search returns that
   page. Two things are not counted as a second place:
   - Quick controls where the thing is used: the Deskbar clock and volume menus, the Workspaces menu,
     Welcome's first-run steps and HaikuDepot's repository list. They write the same stored setting as
     the page. Review 1 asked about this; it follows review 1's rule R2.
   - A legacy app. It is the compatibility surface (decision 6).
2. **Sidebar tree.** Use review 1's tree (section 1a): Hardware, Keyboard and mouse, Network, Privacy,
   Appearance, Desktop and taskbar, System, Help, then a collapsed "Legacy settings" group last. That is
   31 pages: five new (Power and screen off, E-mail accounts, Storage and memory, File types and
   translators; Keyboard split from Mouse), and Sound events, Shortcuts and Notifications moved. This
   follows the 2026-11-09 direction (Keyboard category; Appearance holds Style and Windows). Old page ids
   stay as aliases, because scripts, tests and the Deskbar search use them.
3. **Titles.** Review 2's plain names, with review 1's page splits:
   - "Keyboard" (layout, repeat, modifiers, the Ctrl/Alt shortcut key);
   - "Mouse and touchpad";
   - "Startup and recovery" (was Boot);
   - "Report a problem" (was Hardware report);
   - "Files and desktop" (Tracker);
   - "Software and updates".
   Deskbar and Tracker keep their names, with a one-line explanation on their pages.
4. **Search.** Match at word starts, drop filler words, search the descriptions too, rank the results,
   and add review 2's newcomer synonyms. The index lists only what a page really shows (review 1, R4).
   Every option the inventory found is indexed. The Deskbar menu search ranks Control Panel pages above
   the Legacy folder, so nothing is listed twice.
5. **Pages with controls.** A page that only lists settings and opens an app gets one button per listed
   setting, labelled with the setting ("Change the keyboard layout…", not "Open Keymap…"). Pages are then
   rebuilt one at a time with real controls (decision 9). Empty pages get their bullets now.
6. **Legacy settings.** Every preference app stays installed and working at its path and signature;
   nothing is deleted.
   - An app that a page fully replaces opens that page by default, through a shared redirect helper. The
     page offers "Open legacy app", and `--legacy` opens the app itself (tests and scripts use it). The
     Deskbar clock's message to Time is forwarded.
   - ScreenRecording never redirects: app_server runs it by path as the capture agent
     (`ScreenCaptureManager.cpp:1252`).
   - The Deskbar's Preferences menu becomes "Settings", which opens the Control Panel, with "Legacy
     settings" as a submenu.
7. **Safety first.** Displays gets a keep-or-revert countdown (15 s, then the old mode) before any other
   Displays work.
8. **Scaling and looks.** These are review 3's fixes, in its order:
   - pages reflow so none scrolls sideways at 12-24 pt on 1024x600;
   - the sidebar scrolls to the open page, category rows are not selectable, and the sidebar narrows to
     icons on narrow windows;
   - the Devices columns are sized from the font;
   - the window size is remembered and fitted to the screen;
   - the search field has focus at launch, with a placeholder and Cmd+F/Escape; the arrow keys browse
     results without opening them;
   - colours come from `ui_color()`, never literals;
   - every page has an HVIF icon in the Renga style.
9. **Gaps.** New pages and controls:
   - Power and screen off;
   - E-mail accounts;
   - File types and translators;
   - Storage and memory (swap, auto-mount);
   - the Media add-on settings on Audio;
   - hardware video decoding on Displays (gives `system/video_acceleration` its GUI).
   Default applications and start-up programs need their own designs and are listed in the roadmap
   (F-28), not built here. One scale is still open: the Displays scale, Renguin's display scale, the
   toolkit variables and the leftover Wayland switch. It is decided with F-38 (HiDPI) in batch 21; until
   then the Displays scale is the one shown.
10. **Translation.** Every page title, description and listed setting is marked with `B_TRANSLATE`.

## Build order (one PR each, each with its tests)

| # | Piece | Proof |
| --- | --- | --- |
| 1 | Displays keep-or-revert countdown | UI test: a mode change reverts after the countdown without "Keep"; "Keep" keeps it |
| 2 | Search: word starts, descriptions, ranking, synonyms; index lists only real settings; full index | `control_panel.search_*` checks for each review-2 newcomer query; a check that every indexed setting's page shows it |
| 3 | Sidebar: scroll to the open page, categories not selectable, focus at launch, search keys | UI test: open page highlighted at 200 %; keyboard walk |
| 4 | Reflow pages, Devices columns from the font, window size remembered | Tour plus a check: no page scrolls sideways at 12-24 pt on 1024x600 |
| 5 | New tree and titles, old ids as aliases; B_TRANSLATE | `--pages` order check; `--page <old id>` opens the new page |
| 6 | One button per listed setting; bullets for empty pages | UI test: each button opens the right app or panel |
| 7 | Redirect helper and the Legacy settings group; Audio first; Deskbar "Settings" menu | `--legacy` opens the app; a bare launch opens the page; the clock-to-Time message still arrives |
| 8 | Startup and recovery completed, then BootMenu redirected | boot tests with `--legacy` |
| 9 | Displays completed (workspaces moved to Windows, video decoding), then Screen redirected | displays tests; a check that video_acceleration is written |
| 10 | Storage and memory, File types and translators, E-mail accounts, Power pages | one UI test per page |
| 11 | Remaining built-in pages one by one, each followed by its app's redirect | per page |
| 12 | Page icons (HVIF), the sidebar narrowing to icons, the literal-colour lint, dark theme pass | tour in both themes; lint check |

Every piece runs `controlpanel`, `largefont` and the tour, and puts the 100/150/200 % screenshots of the
pages it changed on the relay (M-15 item 5e). Each piece also gets a status line in F-28.
