# Control Panel review 3 of 3: looks, scaling and accessibility

Scope: the 112 screenshots of `control_panel_tour` (run 20261216-151516) (28 pages x 100/125/150/200 %, 1280x800, light theme only) and the sources in `src/apps/controlpanel/` plus the views it embeds (`src/preferences/screen/DisplaysView.cpp`, `src/preferences/audio/*`, `src/apps/renguinmanager/RenguinView.cpp`, `headers/private/shared/ScreenFit.h`). Screenshot names below drop the `screen-tour_` prefix. Horizontal scroll bars were confirmed by a pixel diff of every shot against the Appearance page at the same size, and checked by eye.

## 1. Page x size

Key: ok; **H** = horizontal scroll bar, right side of page clipped (text runs under the edge, controls cut off); **T** = truncated table cells; **S** = the selected page is scrolled out of view in the sidebar, so nothing in the sidebar is highlighted; **E** = stub page, mostly empty (a heading, 0-6 bullet lines and one button in a window sized for the widest page).

| Page | 100 | 125 | 150 | 200 |
|---|---|---|---|---|
| displays | ok | ok | ok | H |
| audio | ok | ok | H | H |
| gamepads | E | E | E | E |
| devices | ok (State column empty, wasted) | T | T | T (6 rows visible) |
| input | E | E | E | E |
| keymap | E | E | E | E |
| printers | E | E | E | E |
| bluetooth | E | E | E | E |
| network | E | E | E | E |
| streaming | ok | ok | ok | H |
| screenrecording | E | E | E | E (row half visible) |
| notifications | E | E | E | E S |
| boot | ok | ok | ok | H S |
| software | E | E | E | E S |
| renguin | ok | H | H S | H S |
| doctor | E | E | E S | E S |
| welcome | E | E | E S | E S |
| time | E | E S | E S | E S |
| locale | E | E S | E S | E S |
| memory | E | E S | E S | E S |
| appearance | E (row half visible) | E S | E S | E S |
| workspaces | ok, S | ok, S | H S | H S |
| backgrounds | E S | E S | E S | E S |
| deskbar | E S | E S | E S | E S |
| tracker | E S | E S | E S | E S |
| shortcuts | E S | E S | E S | E S |
| screensaver | E S | E S | E S | E S |
| sounds | E S | E S | E S | E S |

Totals: 10 page/size combinations scroll horizontally (6 of 28 pages at 200 %); 3 truncate; the selection is out of view on 8/11/14/18 pages at 100/125/150/200 %.

Detail and evidence:
- `200_displays`: horizontal bar; the description "Arrangement, resolution, refresh rate, scale, rotation and th" is cut at the edge. The page is laid out at its min width, which is wider than the view, so the WrappingNote never wraps. The hint column to the right of the menus ("Follows the system font size (Appearance)") is what makes the page wide. `100_displays`: four disabled rows (Scale, Rotation, Colour profile, Position) carry information in grey on grey (measured 1.75-1.9:1).
- `150_audio`, `200_audio`: the Audio page has its own sidebar and search inside the Control Panel's sidebar layout, three columns in all. At 200 % the "Output device" box, the menu and the volume slider are cut on the right.
- `125_devices` .. `200_devices`: ID shows "8086:1..." and Driver "Native o...". At 200 % the State column is off screen and only 6 rows are visible. `100_devices`: State is empty for every row and the list stops about 60 px short of the right edge.
- `200_boot`: all three checkbox labels and "Restore points (saved before ...)" are cut. The spinner label ("Keep at most this many restore points made before replacing Renga packages:") is wider than the page.
- `200_streaming`: "Hide marked windows from captures, recordings and sc" is cut. Disabled sub-options are grey on grey (1.9:1, `200_streaming`).
- `125_renguin`: horizontal bar for about 10 px. "Remove the Linux root..." touches the scroll bar and the page has no right inset. At `200_renguin` the tab bar is cut at "Sett", and so are the button row ("Up..."), "Upda..." and the description.
- `150_workspaces`, `200_workspaces`: the Key/Layout and This workspace/This screen rows are side by side and the long checkbox labels are cut; the Gap slider's "32" label and the zone editor's side controls ("Edit...") are off screen.
- All stub pages at 125 % and up (`125_bluetooth`, `200_keymap`): the window is as wide as the widest page (Renguin/Workspaces), so a two-line page fills about 25 % of a 1240-px window. Bullets are `BStringView`s with a literal "• ", which do not wrap; nothing is cut today, but a long translation will be.
- Every shot: the page's vertical scroll bar is always shown, disabled on short pages, and runs flush to the window's top, right and bottom edges, while the sidebar column has window insets. The two columns do not line up at the top.
- `100_*`: the sidebar does not fit even at 100 %. "Appearance" (category) shows half a row and its seven pages need scrolling. At 200 % only 14 of 33 rows are visible.
- The window opens at the same size for every page of a run: 1016x632 at 100 %, then clamped to 1240 wide at 125/150/200 %. About 80 px is left unused below the window at 200 %, from the `- 30` guess for the tab height.

## 2. Causes in code

Window and sidebar (`src/apps/controlpanel/ControlPanel.cpp`):
- 975: initial frame `BRect(80, 60, 900, 620)`. It is replaced by ResizeTo at 1069-1077, but the clamp uses `- 30` as a guess for the tab height (1074) and `- 20` as a fudge in `pageMaxWidth` (1036). The decorator size should come from `DecoratorFrame()`.
- 1026: `+ 4` sidebar frame fudge.
- 1028-1031: the sidebar is fixed to exactly its widest item (min = max). It can never shrink or collapse.
- 1029: sidebar min height `plain * 16`. Its preferred height is not set, so the default window cuts the list even at 100 %.
- 1051-1052: the card layout's preferred size is the largest of all 28 pages, so every page gets the widest page's width (the E rows).
- 936-941 `scrolling()`: a horizontal scroll bar whenever page min width > `pageMaxWidth`. This is the fallback that the H rows show. 880-885: min height `plain * 16`.
- 1172-1180 `_ShowPage()`: `fSidebar->Select()` without `ScrollToSelection()` (the S rows).
- 1001-1002: category rows are selectable `PageItem`s with no page. Arrowing onto one selects a row and changes nothing.
- 988-989: `fResults->SetSelectionMessage(kMsgResultInvoked)`. Arrowing in the results list jumps to the page and leaves the results, so the results cannot be browsed by keyboard.
- 976-978: `BTextControl("search", NULL, ...)`, a search field with no label, placeholder or tooltip. The Audio page's own search has a label ("Search:") and a tooltip (`AudioSettingsView.cpp:1780-1783`).
- No `MakeFocus()` anywhere: on launch nothing has focus. No `AddShortcut` (no Cmd+F for search, no Escape to clear it).
- No frame persistence: no settings read or written for the window; `B_QUIT_ON_WINDOW_CLOSE` with no `QuitRequested` override.
- 185-187 and `WindowsPage.cpp:711-713`, `AudioSettingsView.cpp:1795-1797`: page headings at 1.4x and sub-headings at 1.3x. On Audio, "Audio" (1.4) and "Output" (1.3) sit next to each other at almost the same size.

Fixed pixel sizes (not font-relative):
- `ControlPanel.cpp:475`: Boot restore list `BSize(300, 90)`.
- `ControlPanel.cpp:709-716`: Devices columns 220/80/130/170 px (min 60/40/60/60, max 500/120/300/400); `717`: list min `BSize(400, 220)` (the T rows).
- `DisplaysView.cpp:87`: arrangement `BSize(320, 140)`; `107` inset 12; `120` inset 2; `123` corner radius 4.
- `WindowsPage.cpp:239`: zone number drawn at `frame.top + 14`, a fixed baseline. At 24 pt the digit overflows the zone's top edge. `90-92`: uses `size/12` scaling, which is acceptable. `349`: rule list min height 60.
- `AudioSettingsView.cpp:355`: meter min width 200; `402`: text inset 4; `1416`: device list min height 90; `1789`: inner sidebar `StringWidth("Applications") * 1.6 + 20`, an untranslated measuring string, so a longer translation is cut.
- `AudioMixingPages.cpp:424` (60), `1003` (110): list min heights.
- `RenguinView.cpp:1087`: program icons are always `BRect(0, 0, 31, 31)` with `B_LARGE_ICON`, then drawn scaled to the row height (463-465): a 32 px bitmap stretched or shrunk, blurry at 200 %. `463`/`470`: offsets 4 and 12.

Colours (dark theme):
- `AudioSettingsView.cpp:387-388`: `make_color(220, 60, 50)`, `(230, 190, 40)`, `(90, 180, 80)` level-meter colours. These are the only literal colours found. They ignore the theme; use `ui_color(B_FAILURE_COLOR)`, `B_SUCCESS_COLOR`, and a tint between them.
- `DisplaysView.cpp:121-125` and `WindowsPage.cpp:227-237`: `B_PANEL_TEXT_COLOR` drawn on `B_CONTROL_HIGHLIGHT_COLOR`. In the light theme the contrast is about 7:1; in a dark theme light text on the default blue highlight is about 3:1. Pick the text colour by the fill's brightness, or use the list-selection pair.
- Everything else uses `ui_color`/`SetViewUIColor`/`SetHighUIColor` and tints, which is good. `WrappingNote` handles `B_COLORS_UPDATED` (ScreenFit.h). Not verified at runtime: the tour has no dark-theme shots.

## 3. Window

- Default size is the layout's preferred size, clamped to the screen: 1016x632 at 100 % on 1280x800 and 1240 wide from 125 %. At 1024x600 the window is clamped to about 1004x550. That fits, because the min height is about 16 lines, but at 200 % the sidebar alone is about 300 px (30 % of the width) and the six H pages scroll sideways. At 4K and 100 % the window opens at about 1016x632, which is acceptable. At 4K and 200 % it opens at the widest page's width, and stub pages are mostly empty.
- The sidebar does not collapse: its min and max widths are fixed (1028-1031), and there is no narrow mode, menu field or hide toggle.
- The window does not remember its size or position. It is centred on every launch.

## 4. Icons

- The sidebar is text-only (`PageItem : BStringItem`, 960-979). `PageInfo` (`control_panel_index.h:35-43`) has no icon field, and there are no page icons anywhere in the panel.
- The app icon is HVIF (`ControlPanelIcon.rdef`, `vector_icon`, generated by `make_renga_app_icons.py`). This is consistent with the requirement.
- Renguin's list shows Tracker icons as fixed 32 px bitmaps (see section 2). It should take vector icons at `be_control_look->ComposeIconSize()`.

## 5. Accessibility

- Contrast: body text is black on #D8D8D8 (about 13:1), which is good. Disabled controls are 1.75-1.9:1 (`100_displays`, `200_streaming`), and Displays uses disabled controls for information ("Needs driver support"). The inactive sidebar selection is #BEBEBE on white (about 1.9:1 as a row marker), which is weak, and at most sizes the selection is off screen anyway.
- Focus: the BeOS keyboard-navigation colour is used by default, but no view gets initial focus, so the first Tab is a guess. Nothing in the tour shows a focus ring.
- Keyboard: Tab order is the layout order (search, sidebar, page), which is acceptable. Problems: arrow keys stop on 5 dead category rows; arrows in the search results leave the results (selection message = invoke); no Cmd+F or Escape; the sidebar does not scroll to the page opened by `--page` or a search result.
- Text scaling: fonts follow `be_plain_font`. Layout reflow does not: the H rows show content clipped instead of wrapped at 150-200 %.
- Colour alone: the audio level meter is red/yellow/green. It also shows the dB number (402), which is good.

## 6. Fixes, ranked by impact (each one PR)

1. **No horizontal scrolling at 200 % on 1024x600.** Reflow the six wide pages:
   - Boot: wrapping checkbox labels; spinner label on its own line.
   - Streaming: wrapping labels.
   - Workspaces: stack the paired menu rows in a `BGridLayout` that drops to one column.
   - Renguin: let the button rows wrap or stack; give the page a right inset.
   - Displays: put the hint text under the menu, not beside it.
   - Audio: replace the inner sidebar with a `BTabView` or a menu field.

   Possibly split into 2-3 PRs. Test: the tour runs every page at 12/15/18/24 pt on 1024x600 and 1280x800 and fails if `page->MinSize().width > pageMaxWidth`. Log it from `scrolling()` (ControlPanel.cpp:938) as `ControlPanel: hscroll <id>` and grep the serial log; expect zero hits.
2. **Sidebar shows the current page.** Call `ScrollToSelection()` after `Select()` (1176). Make category rows non-selectable (skip them on arrow keys, or select their first page). Set the sidebar's preferred height to its full list so the default window shows all 33 rows where the screen allows. Test: for each page, after `--page <id>`, the screenshot or a scripted check that `fSidebar->ItemFrame(CurrentSelection())` is inside `Bounds()`.
3. **Devices columns scale with the font.** Widths from `StringWidth` of the header and the widest cell (or `x plain/12`); list min size in lines, not pixels; hide or fill State when empty. Test: at 24 pt no cell in `200_devices` ends in "..." for the QEMU device set (check `BStringColumn` truncation in a unit test, or OCR the tour shot).
4. **Collapsing sidebar.** Below a width threshold (sidebar + page min > window width) switch to a compact sidebar (icons only) or a `BMenuField` "Category > Page" above the page; restore it when wider. Test: a window resized to 600 px wide at 200 % has no horizontal bar and the page is still reachable by keyboard.
5. **Sidebar icons, HVIF.** Add an `icon` field (a resource or the preference's signature) to `PageInfo`; draw it with `BIconUtils` at `ComposeIconSize(16)`; use the same generator as `make_renga_app_icons.py` so the style matches; fix Renguin's 32 px bitmaps the same way. Test: every `kPages` entry has an icon that loads (`--pages` prints an icon status), and a size check at 24 pt (icon height = `ComposeIconSize(16)`).
6. **Remember the window frame.** Save `Frame()` in `~/config/settings/Renga/ControlPanel` on quit; on launch restore it clamped to `BScreen().Frame()` and the layout minimum (screen changes between 4K and 1024x600). Replace the `- 30` and `- 20` guesses with `DecoratorFrame()`. Test: quit, relaunch, same frame; then change the screen to 1024x600 and the window is fully on screen.
7. **Keyboard and search.** Initial focus on the search field; placeholder or label "Search settings" and a tooltip; Cmd+F focuses it and Escape clears it; results use invocation only, not selection, so arrows browse them. Test: a scripted key sequence (type, Down, Down, Enter) opens the second result; Tab from launch reaches the sidebar in one step.
8. **No literal colours, dark-theme contrast.** Meter colours from `B_SUCCESS_COLOR`/`B_FAILURE_COLOR` (`AudioSettingsView.cpp:387-388`); label text on highlight fills chosen by the fill's brightness (DisplaysView 121-125, WindowsPage 227-237). Test: a lint in the build or CI that fails on `make_color(`, `rgb_color x = {`, or `Set(High|Low|View)Color(` with numeric arguments in `src/apps/controlpanel` and the embedded sources. Also run the tour once with a dark colour set and check text/background contrast of at least 4.5:1 at sampled label pixels.
9. **No pixel literals in layout and drawing.** Express the remaining sizes in font units (`plain * n`, `be_control_look->DefaultItemSpacing()`, `font_height.ascent`), especially WindowsPage 239 (baseline 14), DisplaysView 87, ControlPanel 475/709-717, Audio 355/1416/1789 and AudioMixingPages 424/1003. Use a translated or measured string, not `"Applications"`, at 1789. Test: a lint that fails on `BSize(<digit>` and on `AddColumn(` with numeric widths unless the line uses `be_plain_font` or `ComposeSpacing`; the 200 % tour shows the zone numbers inside their zones.
10. **Visual polish.** Pages sized to their own preferred width (top-align a narrower card, or size the window to the current page on first show) so stub pages are not 75 % empty; the vertical scroll bar shown only when needed (`BScrollView` with auto-hide, or set the bar's range to 0 and hide it); window-spacing insets on the page column to match the sidebar; one heading scale (1.4 page, 1.15 section); show read-only Displays values as text, not disabled menus. Test: screenshot diff review plus a check that `ScrollBar(B_VERTICAL)->IsHidden()` holds when the page fits.
