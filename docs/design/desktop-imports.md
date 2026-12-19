# Desktop environment imports: ledger and first scan

M-15 item 4 (the maintainer, 2026-12-15) asks Renga to take from efficient desktop environments under the
M-6 and M-9 rules: compare first, never replace what Renga already does better, no regressions, and record
provenance in `docs/THIRD-PARTY-IMPORTS.md`. This document is the ledger for that work, in the shape of
`docs/design/renku-imports.md`. It has one section per topic. Each section lists what Renga does today, what
each source does, and one decision per candidate. Rescan from the commits below before porting a row.

| Item | Value |
| --- | --- |
| Compared with | Renga `batch/21-kasen-name` at `1c461a2e13` (2026-12-16) |
| wlroots | `gitlab.freedesktop.org/wlroots/wlroots` `7fc0a1069a` (2026-12-16). MIT, checked in `LICENSE` at that commit (Drew DeVault, Jari Vetoniemi, the wlroots contributors). Renga already imports wlroots 0.20.2 `d783533489` for the X window manager |
| Sway | `github.com/swaywm/sway` `31fd3b9599` (2026-12-14). MIT, checked in `LICENSE` (Drew DeVault, 2016-2017) |
| Hyprland | `github.com/hyprwm/Hyprland` `67d56b3587` (2026-12-16). BSD-3-Clause, checked in `LICENSE` (vaxerski, 2022-2026). Submodules (`tracy`, `udis86`) were not fetched or used |
| hyprutils | `github.com/hyprwm/hyprutils` `0663665415` (2026-12-15). BSD-3-Clause, checked in `LICENSE` ("Hypr Development", 2024). Hyprland's animation curves live here, not in Hyprland |
| dwm | `git.suckless.org/dwm` `ab7a337149` (2026-12-11). MIT/X Consortium, checked in `LICENSE` |
| bspwm | `github.com/baskerville/bspwm` `e11eff4cb3` (2026-01-08). BSD-2-Clause (two clauses), checked in `LICENSE` |
| Design references only (GPL/LGPL/MPL) | KWin, Xfwm, Openbox, Mutter/GNOME Shell, COSMIC, niri, river, picom, labwc. No code was read or cloned. Behaviour comes from public documentation: niri's `docs/wiki/Configuration:-Animations.md` (main branch, fetched 2026-12-16). Other descriptions are from general documentation and are marked "unverified" |

Decisions: **Take** imports permissive code, with the exact files and the notice to keep. **Port**
re-implements an idea in Renga's own code. **Have** means Renga already does it as well or better.
**Skip** means not worth it, or it needs a compositor. For each idea, the row says whether it fits
app_server's model or needs a compositor. app_server is not a compositor: it draws windows straight into
one back buffer, with no per-window buffers, and copies dirty regions to the screen.

## Method

1. **Renga first.** Renga's code was read at function level:
   - `src/servers/app/SnapLayouts.cpp/.h` and `headers/private/shared/window_layouts.h`;
   - the Workspaces overview (`src/apps/workspaces/Workspaces.cpp`) and `MultiOutput.cpp/.h`;
   - `HWInterface::_CopyBackToFront`, `MagneticBorder`, `DesktopListener` and `Desktop::_ScreenChanged`;
   - the Control Panel's `WindowsPage.cpp`;
   - the Deskbar's timers and threads, the tray replicants, and the Wayland bridge's frame callbacks
     (`src/servers/wayland`).

   Roadmap entries F-25, F-38, F-41, F-61 and F-65 were read, as were `docs/design/renku-imports/graphics-ui.md`
   and `docs/THIRD-PARTY-IMPORTS.md`.
2. **Permissive sources.** The six repositories above were shallow-cloned into a scratch directory. Each
   licence was checked in the repository's own `LICENSE` at the commit read. Every function cited as
   `repo@commit path:function` was read.
3. **Copyleft sources.** They are described in Renga's own words, from documentation only.
4. **Limits.** Nothing was built or run. Findings in Renga's code are from reading it; anything about
   runtime behaviour is marked "unverified". The external Lumina_HaikuOS core (configuration, rules,
   animation; F-25) was not read for this scan.

## Summary

| Topic | Take | Port | Have | Skip |
| --- | --- | --- | --- | --- |
| 1. Tiling trees, dwindle and master layouts | 1 | 3 | 1 | 2 |
| 2. Snap-zone geometry | 0 | 4 | 3 | 0 |
| 3. Damage tracking and frame pacing | 0 | 2 | 2 | 2 |
| 4. Spring and bezier animation curves | 1 | 2 | 0 | 1 |
| 5. Window rules | 0 | 2 | 1 | 1 |
| 6. Overview / exposé layout | 0 | 2 | 1 | 1 |
| 7. Multi-monitor and HiDPI | 0 | 4 | 1 | 1 |
| 8. Low-idle-CPU panels | 0 | 5 | 1 | 1 |

## Findings in Renga's own code (read, not run)

These came out of the comparison. They are defects or gaps in what Renga has, so they rank above new
features.

- **F1. Snap layouts do not know about MultiOutput outputs.** `SnapLayouts.cpp:display_for()` iterates
  `VirtualScreen::ScreenFrameAt()`. With the MultiHead v2 spanning desktop (`MultiOutput`, batch 6), all
  outputs are one `Screen`. So:
  - zones, the `display <index>` setting and edge snapping cover the whole span;
  - the inner edges between outputs never snap.

  `MultiOutput::OutputFrameAt()` and `PrimaryFrame()` exist but have no caller outside `MultiOutput.cpp`.
  Zoom (maximise) on a span: unverified.
- **F2. The pointer area is the bounding box of the outputs.** `Desktop::_ScreenChanged()` passes
  `screen->Frame()` to `InputManager::UpdateScreenBounds()`. With outputs of unequal size, the pointer and
  windows can enter areas that no output shows. Runtime effect unverified.
- **F3. Every Wayland toplevel wakes at the refresh rate, even when idle.** `WaylandView` has
  `B_PULSE_NEEDED`, and `WaylandWindow::UpdateRefreshRate()` sets the pulse to the main screen's refresh
  rate (25-144 Hz). The pulse runs even when no frame callback is pending, and also for hidden or
  minimised windows. `WaylandView::Pulse()` then often finds an empty list.

  Two more problems in the same code:
  - the refresh rate always comes from `B_MAIN_SCREEN_ID`;
  - `WaylandServer.cpp` polls for screens every 2 s with a `BMessageRunner`.
- **F4. The Deskbar polls when it is vertical.** `TExpandoMenuBar::monitor_team_windows()` runs in a thread
  that wakes every 150 ms whenever the Deskbar is vertical (`StartMonitoringWindows()`). Each time it locks
  the window and calls `get_window_info` for each expanded team. This is upstream Haiku behaviour.

  F-25's rework explicitly says "no polling".
- **F5. The clock wakes the whole tray window every second.** `TReplicantTray::AttachedToWindow()` sets
  the Deskbar window's pulse to 1 s for `TTimeView::Pulse()`, even when seconds are hidden.
  `NetworkStatusView` adds a 3 s `kTickInterval` runner (Renga's own addition), and PowerStatus polls its
  driver every 2 s.
- **F6. The work area is found by a heuristic.** `SnapLayouts.cpp:work_area()` looks for a window with the
  Deskbar signature, titled "Deskbar", that spans more than half an edge. Other panels (Kasen's panel,
  F-65 widgets) cannot reserve space.

## 1. Tiling trees, dwindle and master layouts

**Renga now.** There is no automatic tiling. Placement goes by zones: `SnapLayouts::PlaceWindow()` resizes
a window to fill a zone. A window that cannot take the size (`B_NOT_RESIZABLE`, or limited on one axis) is
centred in the zone instead. `RestoreWindow()` returns a window to its frame from before snapping.

F-25 promises "automatic tiling as a per-workspace option" and "neighbours resize together". Neither
exists yet.

**Sources.**
- dwm@ab7a337 `dwm.c:tile()`: the master-stack layout, in 25 lines.
  - The first `nmaster` clients share a master column of width `mfact` × the monitor's width.
  - The rest share the remaining column, each getting an equal part of what is left.
- bspwm@e11eff4 `src/tree.c:insert_node()`: a binary space partition.
  - A new window splits the focused leaf.
  - With the `longest_side` scheme, the split runs across the leaf's longer side. `alternate` and `spiral`
    are the other schemes.
  - "Presel" lets the user choose the side first, and shows feedback.
  - `apply_layout()` walks the tree and subtracts gaps and borders. "Pseudo-tiled" clients are centred at
    their own size.
  - `balance_tree()` and `equalize_tree()` reset the split ratios.
- Hyprland@67d56b3 `src/layout/algorithm/tiled/dwindle/DwindleAlgorithm.cpp`, a similar binary tree:
  - `SDwindleNodeData::recalcSizePosRecursive()` gives the first child `box/2 × splitRatio`, with the
    ratio clamped to 0.1-1.9.
  - `addTarget()` splits side by side when `w > h × split_width_multiplier`.
  - With `smart_split`, the side comes from the pointer's angle against the box's diagonal, so dropping a
    window on the right third splits to the right.
  - `MasterAlgorithm.cpp` (1,410 lines) and a scrolling layout (about 3,200 lines) also exist.
- Sway@31fd3b9 `sway/tree/arrange.c:apply_horiz_layout()/apply_vert_layout()`: split containers keep a
  fraction per child.
  - A new child gets the average fraction.
  - The fractions are normalised to sum to 1, and inner gaps are capped so no child goes below a minimum.
  - The last child takes the remaining pixels, so rounding never leaves a gap.
- Design references: niri and Hyprland's scrolling layout (a strip of columns scrolled sideways); river
  (layouts in a separate process). Unverified beyond public documentation.

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| Sway's child fractions with normalisation and the last child taking the remainder (`arrange.c:apply_horiz_layout`, `apply_vert_layout`) | **Take** (adapted, in a new `src/servers/app/TileLayout.cpp`). MIT notice and sway's `LICENSE` text (copyright 2016-2017 Drew DeVault) at the top; Renga changes marked "Renga:" | Yes: only moves and resizes windows | This is the arithmetic both "neighbours resize together" in zones and automatic tiling need. About 80 lines, MIT, already proven. Renga's `zone_frames()` uses fixed fractions and cannot rebalance |
| BSP insertion: bspwm's `longest_side` scheme plus Hyprland's pointer-angle `smart_split` for drops | **Port** (own code in the same file) | Yes | A per-workspace automatic tiling mode. The split direction under the pointer matches Renga's drag-to-zone feel. bspwm's code is tied to XCB and its own tree, and Hyprland's to its target and config types, so writing it fresh is cheaper than adapting it. Credit both as design sources in the file header |
| dwm's master-stack `tile()` | **Port** (own code, a second mode) | Yes | It is trivial (25 lines) and X-specific. A line-for-line copy gains nothing. Credit dwm as the source of the layout |
| Ratio clamp and "equalise" commands (Hyprland's 0.1-1.9 clamp, bspwm `equalize_tree`) | **Port** (with the BSP mode) | Yes | Cheap guards against degenerate splits, and a "reset sizes" item in the window menu |
| Centring windows that cannot take the tile's size (bspwm pseudo-tiled) | **Have** | Yes | `PlaceWindow()` already centres fixed-size windows in their zone and respects the per-axis `B_NOT_*_RESIZABLE` flags |
| Scrolling or strip layouts (niri, Hyprland's scrolling layout) | **Skip** | Yes in principle | Large (about 3,200 lines in Hyprland), far from the BeOS desktop the maintainer chose (concept A), and every scroll step resizes or moves windows that clients must redraw. Revisit only if asked |
| Layouts in a separate process (river's protocol) | **Skip** | Yes | Adds a process and IPC round-trips to every arrangement; F-25 says "no extra server process" |

## 2. Snap-zone geometry

**Renga now.**
- `window_layouts.h:zone_frames()` turns fractional zones into frames:
  - a whole gap at the edges of the work area, half a gap between zones;
  - presets from 1x2 to 6x6, and custom layouts from the Control Panel's zone editor (`WindowsPage.cpp:ZoneEditor`).
- `zone_at()` picks the zone under the pointer, or the nearest one.
- `span_frame()` joins zones while the span key is held.
- `edge_zone()` snaps without a key, within 3 px of an edge:
  - left or right edge: that half;
  - a corner (the edge plus the top or bottom quarter of the height): that quarter;
  - top edge: the whole work area;
  - bottom edge: nothing.
- Layouts can be set per display and per workspace. Saved arrangements, zone shortcuts
  (Command+Control+digit) and the window menu's "Snap to" also exist.
- Haiku's `MagneticBorder::AlterDeltaForSnap()` snaps to screen edges only, within 8 px. Stack & Tile
  joins windows when Option is held.

**Sources.**
- Hyprland@67d56b3 `src/layout/LayoutManager.cpp:performSnap()`: while a floating window is moved or
  resized, its edges snap to:
  - other windows' edges, but only when the two ranges overlap on the other axis;
  - the monitor's edges.

  Separate gaps apply for each (`snap:window_gap`, `snap:monitor_gap`). An option lets borders overlap.
- Design references (unverified):
  - KWin's quick tiling (halves and quarters at edges and corners) and its custom tile editor;
  - Windows 11's layouts that appear when hovering the maximise button, and its "snap assist", which offers
    the other windows for the remaining zones.

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| Zones per output on a MultiOutput desktop, with snapping on inner edges (finding F1) | **Port** | Yes | `display_for()` should ask the `HWInterface`'s `MultiOutput` for output frames (`OutputFrameAt`) when there is one. `edge_zone()` then snaps at inner edges too. wlroots' `wlr_output_layout_output_at` shows the same per-output lookup. A defect against F-38's goal, and small |
| Window-to-window magnetic edges (Hyprland `performSnap`), as an extension of `MagneticBorder` | **Port** (own code) | Yes | The idea is small: an edge test against visible windows with an overlap test on the other axis. It is a natural part of the BeOS feel, and is off by default or switched in the Control Panel. Hyprland's code depends on its target and config types, so a copy is not worth it |
| A work-area or exclusive-zone API instead of the Deskbar heuristic (finding F6). Model: wlr-layer-shell exclusive zones as Sway's `desktop/layer_shell.c:arrange_layers()` uses them | **Port** | Yes | F-25 already lists a "work-area API". Panels and widget hosts (F-41, F-65) need one, and Zoom and snapping should honour it. Add-only: a new private message, and the Deskbar sets its band |
| A layout flyout on hovering the zoom button, then snap assist | **Port** (own design; behaviour known from Windows 11 and KWin) | Yes | Already approved in F-25 and not implemented (no code found). Snap assist ("fill the other half") could reuse the window list |
| Fractional zones, gaps, custom zone editor, per-display and per-workspace layouts | **Have** | Yes | At least what KWin's quick tiling and custom tiles offer (from documentation, unverified), with a GUI and per-workspace layouts |
| Edge and corner snapping | **Have** | Yes | Same behaviour as KWin and GNOME (unverified), with the bottom edge left free on purpose |
| Spanning zones with a modifier | **Have** | Yes | Not found in the permissive sources |

## 3. Damage tracking and frame pacing

**Renga now.**
- app_server tracks dirty regions per window (`Desktop` clipping, `_TriggerWindowRedrawing`).
- `HWInterface::_CopyBackToFront()` copies the dirty rectangles to the screen.
  - In FrontCopy's "changed" mode (Renga, batch 7), rectangles are widened to 16-pixel blocks so that
    unchanged blocks are skipped later.
  - A `DamageListener` feeds screen capture.
- `MultiOutput::Push()` then copies each rectangle to each output.
- There is no vblank pacing. A retrace semaphore is only handed to clients (`AS_GET_RETRACE_SEMAPHORE`).
- The Wayland bridge sends frame callbacks on `WaylandView::Pulse()` (finding F3).

**Sources.**
- wlroots@7fc0a10 `types/wlr_damage_ring.c`: damage is kept per swap-chain buffer, so a buffer that comes
  back is repainted only where the other buffers changed. Above `WLR_DAMAGE_RING_MAX_RECTS`, the region is
  collapsed to its extents.
- Sway@31fd3b9 `sway/desktop/output.c:send_frame_done_iterator()`:
  - frame-done goes only to surfaces whose primary output is the one that just presented;
  - with `max_render_time`, frame-done is delayed so clients draw just before the next vblank.
- Design reference: picom (a compositor for X), unverified. Renku's in-server compositor family, which is
  already ranked as an "option" in `renku-imports/graphics-ui.md` rows #337 and #454.

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| Frame callbacks only when pending and visible, and paced by the window's own output (Sway `send_frame_done_iterator` behaviour; finding F3) | **Port** (own code in `src/servers/wayland`) | Yes (Wayland bridge) | Turn on the per-window pulse only while frame callbacks are queued. Stop it for hidden or minimised windows. Take the rate from the window's screen or output. This removes 25-144 wake-ups per second per idle Wayland window. High value, small |
| Collapse many small rectangles to their extents before `MultiOutput::Push` (the wlroots damage-ring heuristic) | **Port**, measure first | Yes | Can lower per-rectangle overhead when there are many small updates, but can copy more bytes. Keep it only if the F-61 suite shows a gain |
| Region damage tracking and skipping unchanged blocks | **Have** | Yes | `_CopyBackToFront` with FrontCopy is the right tool for a direct-drawing server. wlroots' ring only helps a swap chain of buffers |
| Damage listener for capture | **Have** | Yes | `HWInterface::fDamageListener` |
| Damage per buffer age (wlroots damage ring) | **Skip** | Needs page flipping or a compositor | Renga copies back to front and does not flip buffers. Revisit with Renku's compositor option (#454) or F-33 |
| vblank-paced presentation and `max_render_time` | **Skip** | Needs a compositor | Pacing direct drawing would add latency to every draw. The Renku compositor rows (#337) are the place for it |

## 4. Spring and bezier animation curves

**Renga now.** There is no animation code in the tree: no hits for spring, bezier or easing in
`src/servers/app` or the Interface Kit. F-25 says the Lumina_HaikuOS core had an animation module tested on
the host. That module was not read for this scan, so whether it exists in usable form is unverified.
F-25 asks for "animations on the app_server's own timing, never blocking drawing" and "snap with spring
motion" (S3).

**Sources.**
- hyprutils@0663665 `src/animation/Spring.cpp:advanceSpring()` (56 lines): steps a damped
  mass-spring towards 1.0 with the closed-form solution for under-, critically and over-damped cases. Being
  exact for any time step, it does not depend on the frame rate. `SSpringCurve` defaults: stiffness 250,
  damping 25, mass 1, and value and velocity epsilons of 0.001.
- hyprutils@0663665 `src/animation/BezierCurve.cpp` (107 lines): a CSS-style cubic bezier, pre-baked into
  255 points and looked up by binary search on x, with linear interpolation.
- Hyprland@67d56b3 `src/animation/AnimationManager.cpp:frameTick()/scheduleTick()`: the animation timer is
  armed only while animated variables are active (`shouldTickForNext()`), so an idle desktop gets no ticks.
- Design reference niri (documentation, fetched): springs set by damping ratio (0.1-10), stiffness and
  epsilon, with the mass fixed at 1. Easing curves include `cubic-bezier`. A global `off` switch and a
  `slowdown` factor exist.

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| `Spring.cpp` and `BezierCurve.cpp` (plus the `SSpringCurve` struct from `include/hyprutils/animation/AnimationManager.hpp`, and `include/hyprutils/animation/BezierCurve.hpp`) | **Take** into a header-only or small private library (for example `src/kits/shared/Animation*.cpp`, `headers/private/shared/`) | Yes: pure math | About 160 lines, BSD-3, exact and frame-rate independent. The files have no per-file headers, so keep a copy of hyprutils' `LICENSE` (`LICENSE.hyprutils`, "Copyright (c) 2024, Hypr Development") beside them. Add a notice at the top of each file. Replace `Vector2D` and `std::chrono` with `BPoint` and `bigtime_t`, marked "Renga:" |
| Tick only while an animation is active (Hyprland `frameTick`/`scheduleTick`) | **Port** (own code) | Yes | Matches the lean rule: zero wake-ups at rest. Use a one-shot timer in the desktop thread |
| Animate what app_server can move cheaply: the snap overlay's highlight gliding between zones, and window moves for snap, restore and zone shortcuts (moves copy pixels on screen) | **Port** (first uses) | Yes | Moves are cheap in app_server because the window's pixels are copied, with no client redraw. A global on/off switch, a speed factor (niri's `slowdown`) and reduced motion belong in the Control Panel |
| Animated resizes, fades, wobbly windows and minimise effects | **Skip** | Needs a compositor | Every resize step makes the client redraw, and fades need per-window buffers. They belong to Renku's compositor option (#451, #452, #762) or F-33 |

## 5. Window rules

**Renga now.**
- Rules are `rule <signature> <zone>` lines in `window_layouts`.
- `SnapLayouts::WindowShown()` applies them once per window, the first time it is shown
  (`sRulesApplied`). The match is the application signature, case-insensitive. The only action is "open in
  zone N".
- The rules are edited on the Control Panel's Windows page, and switched as a group (`rules`).

**Sources.**
- dwm@ab7a337 `dwm.c:applyrules()`: substring match on class, instance and title. Actions: tags
  (workspaces), floating, monitor.
- Sway@31fd3b9 `sway/criteria.c`:
  - criteria cover `app_id`, class, instance, title (regex), shell, floating or tiling, workspace, PID,
    sandbox app ID and tag;
  - `for_window` runs commands, and `assign` sends windows to a workspace or output;
  - `sway/tree/view.c:view_execute_criteria()` runs again when a title changes, but keeps a list of
    criteria already run for each view (`executed_criteria`), so each rule fires once per window.
- Hyprland@67d56b3 `src/desktop/rule/`: match engines for regex, integer, bool, tag and workspace.
  `windowRule/WindowRuleApplicator.cpp` separates static effects (applied at map) from dynamic ones,
  which are applied again when watched properties change.
- Design reference KWin (unverified): rules per property with a policy: "apply initially", "remember",
  "force", "force temporarily". Matching on class, role, title and type.

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| More matches and actions: title substring; actions workspace, always on top (with the window menu's item), minimised, size or frame, and "no snap"; an "initially" or "always" policy per rule (KWin's idea) | **Port** (own code; extend `WindowLayouts::Rule` add-only, as new keys in the settings file) | Yes | Today's rule does one thing. These are the actions users expect from every desktop listed. The settings file is line-based, so new keys keep old files working |
| Rules again on title change, each at most once per window (Sway `executed_criteria`) | **Port** | Yes | Browsers and editors set their title after the window opens. Needs a title-change hook (`DesktopListener` or `Window::SetTitle`) |
| Matching by application signature | **Have** | Yes | A Haiku signature is a stable, unique identifier, better than X class strings and equal to Wayland's `app_id` |
| Regex match engines and a rules language (Sway and Hyprland) | **Skip** | Yes | The GUI-first rule says rules should be picked from lists. Substring on the title is enough; a regex engine in app_server is a cost with little gain |

## 6. Overview / exposé layout

**Renga now.**
- `Workspaces.cpp:OverviewWindow` shows every workspace large, keeping the screen's aspect ratio.
  app_server draws the previews as window outlines with tabs, not window contents.
- It opens with Command+Control+Up (`SnapLayouts::HandleKey`), the switcher's menu, or
  `Workspaces --overview`. A click switches, and Escape closes it.
- There is no per-window exposé. F-25 approved "a window overview on one key showing every window side by
  side (live with the compositor, scaled snapshots without it)".

**Sources.**
- None of the permissive sources has a built-in window exposé. Hyprland's overview is a separate plugin
  that was not read.
- Design references (unverified): KWin's "Overview" and "Present Windows" (a natural layout that keeps
  windows near their real positions); GNOME Shell's workspace view (windows in rows of similar height, each
  row scaled to fit); COSMIC's workspaces view.

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| A window exposé of cards: each window drawn as a box at its scaled position, with the app's icon, the title and the tab colour. Laid out in rows (own algorithm: rows of similar height, each scaled to fit, order kept by position, as in GNOME's described behaviour) | **Port** (own code; in app_server beside the overview drawing, or the Workspaces app) | Yes | Gives the approved "never lose a window" feature without a compositor. A click activates; typing filters by title (shared with "find window", F-25 and F-62). Keyboard navigation is needed |
| Static snapshots of the visible parts of windows, taken from the front buffer when the exposé opens | **Port**, optional | Partly | Only the unobscured parts exist on screen; covered parts fall back to the card. Must respect CapturePrivacy ("hide from capture"), as `graphics-ui.md` row #630 notes |
| Workspaces overview | **Have** | Yes | Already shipped with names, adding and removing workspaces, and Control Panel settings |
| Live window thumbnails and animated zoom into the exposé | **Skip** | Needs a compositor | Needs per-window buffers: Renku's compositor family (#630, `get_window_preview`) or F-33 |

## 7. Multi-monitor and HiDPI

**Renga now.**
- `MultiOutput` (batch 6) is stage 1: a spanning desktop. One frame buffer is copied to each output.
  Mirroring is done in hardware. The arrangement lives in the `displays` settings file.
- Not done yet: Deskbar and workspaces per output, hot-plug (`event_fd()` is unread), and a hardware
  cursor per output.
- HiDPI comes from font size and BControlLook spacing.
- F-38: global scale (8) and multi-monitor (9) are Not Started.
- The Wayland bridge sends a per-client "Renguin display scale" (`HaikuOutput.cpp`). Scaled buffers are
  drawn with bilinear filtering (`WaylandView::Draw`).
- See findings F1 and F2.

**Sources.**
- wlroots@7fc0a10 `types/wlr_output_layout.c`:
  - `wlr_output_layout_output_at()`;
  - `wlr_output_layout_closest_point()`: the closest point on any output to a given point, used to keep
    the cursor on real pixels;
  - `wlr_output_layout_adjacent_output()` and `wlr_output_layout_farthest_output()`.
- Sway@31fd3b9 `sway/tree/output.c:output_evacuate()`: on unplug, workspaces and sticky windows move to
  another output. Sway also scales and filters per output (`config/output.c`). It chooses linear filtering
  when scaling down (`desktop/output.c:get_scale_filter`).
- Design references (unverified): KWin and Mutter (fractional scale per output; windows rescale when moved
  between outputs).

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| Zones and edge snapping per output (F1) | **Port** (see section 2) | Yes | Defect today on any multi-output setup |
| Keep the pointer on real pixels: clamp to the closest point on any output (`wlr_output_layout_closest_point` behaviour) (F2) | **Port** (own code in `InputManager`/`EventStream` with `MultiOutput`'s frames) | Yes | A few lines with `BRect`. Copying the wlroots function would bring its list types for no gain. Credit it as the reference |
| Zoom (maximise), new window placement and Deskbar per output; windows moved off a removed output (Sway `output_evacuate` behaviour) | **Port**, staged with hot-plug | Yes | Makes the spanning desktop behave like separate screens to the user. `output_evacuate` is the model for hot-plug once `event_fd()` is read |
| Wayland frame pacing and refresh per output (F3) | **Port** (see section 3) | Yes | `UpdateRefreshRate()` uses `B_MAIN_SCREEN_ID` for every window |
| Bilinear filtering for scaled client buffers | **Have** | Yes | `WaylandView::Draw` already does it; Sway's choice by direction is a refinement with no visible gain at Renga's scales |
| Fractional scale per output for native apps | **Skip** for now | Needs a compositor, or a per-output scale model in the Interface Kit | Haiku apps scale by font size, which is global. A per-output scale would need either a compositor scaling window buffers (F-33) or a new Interface Kit model. Belongs to F-38's global-scale item (8), not to this ledger |

## 8. Low-idle-CPU panels (event-driven, no polling)

**Renga now.**
- See findings F4 and F5.
- The Deskbar's team list is already event-driven: `be_roster->StartWatching` gives `B_SOME_APP_LAUNCHED`
  and `B_SOME_APP_QUIT`.
- NetworkStatus already watches the network monitor; its 3 s tick is for signal, routes and the internet
  check.
- The switcher's 100 ms pulse runs only while it is shown (`TSwitcherWindow::Show/Hide`).
- app_server has `DesktopListener` hooks for window added, removed, moved, activated, workspace and
  minimised changes. Stack & Tile uses them, but no client can subscribe to them. F-25 plans a "built-in
  ShellListener".

**Sources.**
- Sway@31fd3b9 `sway/ipc-server.c`: clients subscribe to `window`, `workspace` and `output` events and
  get pushed JSON. Swaybar and others update only on events.
- dwm@ab7a337: the bar redraws only on X events. The status text is set from outside (root window name).
- Hyprland@67d56b3 `AnimationManager.cpp`: no timer at rest (section 4). Its IPC event socket works like
  Sway's (seen in `src/ipc`, details unverified).

| Candidate | Decision | Fits app_server? | Reason |
| --- | --- | --- | --- |
| Window events pushed to subscribers: a private `BMessage` notification from app_server on window add, remove, title, minimise, workspace and activation, driven by `DesktopListener` (the Sway IPC subscription model) (F4) | **Port** (own code; this is F-25's ShellListener) | Yes | Replaces `monitor_team_windows()`'s 150 ms loop, and is the base for the grouped window list (F-41) and widgets (F-65). Rate-limit title changes. Keep the polling path as a fallback for an old app_server only if needed |
| Clock aligned to the next minute (or second, when seconds are shown) with a one-shot runner instead of a 1 s window pulse (F5) | **Port** | Yes | Removes about 59 of every 60 wake-ups of the Deskbar window when seconds are hidden. Small; needs a time-change hook for the system clock and time zone |
| Stop the Wayland per-window pulses at rest (F3) | **Port** (section 3) | Yes | Same rule |
| Screen changes in the Wayland bridge from `B_SCREEN_CHANGED` and later hot-plug events, instead of the 2 s `checkScreens` runner | **Port** | Yes | Event-driven; the runner stays until hot-plug events reach user space |
| NetworkStatus's 3 s tick: tick only while the menu is open, or while a check is pending; otherwise rely on the network monitor | **Port** | Yes | Renga's own addition; recover its idle cost |
| Roster-driven team list and the switcher's pulse only while shown | **Have** | Yes | Already event-driven |
| PowerStatus' 2 s driver poll | **Skip** for now | Yes | Needs battery events in the ACPI driver; low gain per effort until F-61 measures idle wake-ups |

## Ranked Take and Port rows (value per effort)

| Rank | Row | Decision | Effort | Why first |
| --- | --- | --- | --- | --- |
| 1 | Snap zones and edge snapping per output (F1) | Port | S | Defect on every multi-output setup; uses existing `MultiOutput` frames |
| 2 | Wayland frame callbacks only when pending and visible, paced per output (F3) | Port | S | Removes up to 144 wake-ups per second per idle Wayland window |
| 3 | Clock aligned to the minute, not a 1 s window pulse (F5) | Port | S | The Deskbar's main idle wake-up |
| 4 | hyprutils `Spring.cpp` and `BezierCurve.cpp`, plus tick-only-while-active | Take + Port | S | About 160 lines of proven math; unlocks F-25's S3 "snap with spring motion" |
| 5 | Animate the snap highlight and window moves | Port | S-M | Visible polish, without a compositor |
| 6 | Pointer clamped to real outputs (F2) | Port | S | Defect with outputs of unequal size |
| 7 | Window events pushed from app_server (ShellListener), replacing the Deskbar's 150 ms loop (F4) | Port | M | Removes polling and is the base for F-41 and F-65 |
| 8 | Sway child fractions: neighbours resize together | Take (adapted) | M | Promised in F-25; the exact arithmetic is ready |
| 9 | Work-area API (F6) | Port | M | Needed by the Kasen panel and widgets |
| 10 | Richer window rules, and rules again on title change | Port | M | Expected by users of every desktop compared |
| 11 | Window-to-window magnetic edges | Port | S | Small, optional |
| 12 | Window exposé with cards | Port | M | Approved F-25 feature without a compositor |
| 13 | BSP or master-stack automatic tiling per workspace | Port | M-L | Promised in F-25; build on row 8 |
| 14 | Zoom-button layout flyout and snap assist | Port | M | Approved in F-25; decorator work |
| 15 | Network tick only on demand; Wayland screen polling by events | Port | S | Lean rule |
| 16 | Collapsing damage rectangles in `MultiOutput::Push` | Port | S | Only if F-61 shows a gain |

## Base: Renga's own window management (M-24, 2026-12-16)

Kasen builds on the snapping and tiling Renga already has (F-25, `afec25b4`, in app_server, QEMU Tested
2026-11-20): snap layouts, the window menu and visible workspaces. Every row in this ledger is compared
with that code and ported onto it only where it adds something (per-output zones, tiling layouts,
animation curves, overview, damage tracking); nothing starts over. Open items on the base, finished in
batch 21 alongside the imports:

- The S1-S8 acceptance checklist (rewritten for the in-tree design; S7/S8 not applicable), automated in
  QEMU.
- Known limitations: Stack & Tile is not notified of moves made by snapping; the Deskbar panel polls
  (F4 below, the 150 ms snooze).
- Snapping and tiling settings in the Control Panel pages from the audit
  (`docs/design/control-panel-audit.md`).

## First pieces for batch 21

1. **Snap layouts per output** (F1) and **the pointer clamped to real outputs** (F2), with harness checks
   on a two-output QEMU `virtio` setup (`MultiHead` v2). These touch protected paths (`src/servers/app/`),
   so they need an architect brief.
2. **Idle wake-ups.** Wayland frame callbacks only when pending and visible (F3), and the minute-aligned
   Deskbar clock (F5). Before and after counts of idle wake-ups, as the first F-61 "lean figures".
3. **Animation core.** Take hyprutils `Spring.cpp` and `BezierCurve.cpp` with `LICENSE.hyprutils` and a
   `THIRD-PARTY-IMPORTS.md` row, plus host unit tests against the closed-form values. Then animate the snap
   highlight and window moves, on by default, with a switch and a speed setting in the Control Panel.
4. **ShellListener design brief:** the window-event notification from app_server, replacing
   `monitor_team_windows()`. The design only in batch 21, because it adds a private protocol in a protected
   path.
5. **Sway fractions import (adapted)** for "neighbours resize together" between snapped windows, as the
   first step to automatic tiling.

## Provenance notes for `docs/THIRD-PARTY-IMPORTS.md` (when a Take lands)

- hyprutils `0663665415`, `src/animation/Spring.cpp`, `src/animation/BezierCurve.cpp`, the headers named
  above. BSD-3-Clause; notice `LICENSE.hyprutils` beside the files, and a note at the top of each file.
  The files carry no headers of their own, so the notice is the only copyright statement and must be
  kept.
- Sway `31fd3b9599`, `sway/tree/arrange.c` (`apply_horiz_layout`, `apply_vert_layout`), adapted. MIT;
  sway's `LICENSE` text at the top of the adapted file.
- Design credits (no code): dwm (master-stack), bspwm (longest-side BSP, presel), Hyprland (smart split,
  window snapping, idle-free ticking), wlroots (closest point on outputs, damage-rectangle cap), Sway
  (frame-done pacing, output evacuation, IPC subscriptions). For copyleft projects, behaviour only: KWin
  (rule policies, overview), GNOME Shell (row layout), niri (spring parameters, slowdown).

## Not verified

- No runtime test of findings F1-F5. They come from reading the code.
- The Lumina_HaikuOS animation, rule and profile core (external repository) was not read. It may already
  hold a spring model; compare before the Take in piece 3.
- KWin, GNOME Shell, COSMIC and picom behaviour comes from general documentation. Only niri's animation
  page was fetched (the KDE documentation URLs tried returned 404).
- Hyprland's IPC event socket and its hyprexpo plugin were not read.
- Zoom (maximise) behaviour on a spanning MultiOutput desktop.
