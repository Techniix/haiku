# Ledger: graphics-ui (RenkuOS scan, M-9, 2026-12-13)

Scope: `slice-graphics-ui.json`, 105 units (app_server, accelerants, Interface and App Kits, input_server,
preferences). RenkuOS is scanned up to `renku/main` 25d5ad3271. The comparison is with Renga `origin/ce/main`
and upstream `haiku-upstream/master` (2026-12-13).

Baseline facts that decide many rows:

- **Upstream has its own hardening series.** Between 2026-12-02 and 2026-12-12 upstream fixed most of the
  wainohito, 12akakor and idumych reports, which are the same reports behind Renku's audit PRs. Renga has none
  of these commits: it forked on 2026-11-08, and `git log origin/master..origin/ce/main --grep=wainohito`
  returns nothing. The commits are 87f513bd4d, 7d13dd8e8d, 53aae88778, 3a78189a29, 2e2af77e2c, 9879ce43ce,
  b0e75634c4, 00963f8e69, aa1a2e466a, 131ed760c1, a073b19265, 6f487e5707, 17416d5b6b, 08ab2a8f6f,
  1143c74b2d, e18eb8e306, 60b1c09ce5, d0a08291e8, fc2bb90afe, 1e7a9808e5, 8e153d5d6c, aa7771e5cf,
  8bf39ccf93, 84ff67d52b, 5946f05b3b, 287a6d7459 and 4e7196a021. Where Renku and upstream fix the same bug,
  the decision is `upstream`, plus a `port` of whatever Renku covers and upstream does not.
- **Renga's app_server has no compositor.** Renga's app_server changes are listed below; none of them
  composites:
  - Kasen (formerly Lumina) snap layouts, the window menu and workspaces (afec25b4c7, 743638a025, 77a8e2ffa3);
  - MultiHead.h v2 and MultiOutput (a55e2329f8);
  - FrontCopy changed-pixel SIMD copies (4e8d4a26bb, f99374e18e);
  - screen capture with permission and CapturePrivacy (4d383de9e7 and later);
  - fd passing (FdTransferServer) and GpuPresent.h (744fa9b41e);
  - the hardware drag cursor (aa1cd0dad5);
  - the Ctrl shortcut key (23ca376808).

  Renku's in-server compositor (WindowBuffer, Compositor and the effects built on them) would be a second
  desktop path beside Renga's direct drawing and its Wayland compositor. Under rule 3 the whole family is an
  `option`, recorded for the architect and not for batch 19.
- **The accelerants are untouched upstream code in Renga,** apart from a55e2329f8 (virtio MultiHead).
  Accelerant rows come from a sub-scan; see the second table.
- **Public ABI.** No unit changes `BControlLook`: none touches `ControlLook.h` or adds virtuals to it. Every
  public header change in the slice is add-only:
  - BSlider takes one `_reserved` slot (`bool fUsesLookBarColor; uint32 _reserved[3]`), and the size is
    unchanged;
  - `menu_info` gains `bool zsnake` in its padding, and the size is unchanged;
  - BView, BMenu and BMenuItem gain private non-virtual methods;
  - BLooper and BMessage gain private non-virtual methods (#892);
  - BInputServerMethod gains a non-virtual `SetIcon(const uint8*, size_t)` overload (#679);
  - BTextControl gains `Mask()`, `IsMasked()` and `SetMaskChar()` (#10);
  - new classes, macros, defines and functions: `BMarkdownView` (#10/#76/#253, no reserved slots, and it
    exposes `md4c.h` in `headers/os`), `B_CONTROL_LOOK_UPDATED`, `B_TRANSPARENT_WINDOW` = 0x80000000, the C
    function `is_composited_desktop()`, and a new add-on header `headers/os/add-ons/decorator/DecorStyle.h`.

  Under Renga's add-only rule all of these could be accepted, but each one adds to public API, so each is
  flagged for the architect. Upstream's own #892 equivalent, 1143c74b2d, renames the private non-virtual
  `BLooper::ReadRawFromPort`, which removes a symbol; check this against Renga's ABI rule before taking it.

## 1. Ledger

### 1a. app_server, input_server, kits, preferences (this scan)

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| direct bfc5f326ca (e7e86e8aec) | app_server, input_server | A view token is accepted only for a view in the calling window's own tree (`_HasOwnView`). input_server refuses IS_ACQUIRE_INPUT while the app_server that holds input is alive, and refuses IS_RELEASE_INPUT from other teams (GHSA-f2rm-2xcr-gm9f) | Missing in both. Renga `ServerWindow.cpp:_CreateView` l.589, `_DispatchMessage` l.1147 and `_DispatchViewMessage` l.1284 still use `view->Window()->ServerWindow() == this`. `InputServer.cpp:_AcquireInput`/`_ReleaseInput` have no checks | port (Renga's InputServer.cpp differs; test with Renga's unattended app_server restart) | c | yes (src/servers/app) | none (harness: restart app_server, and confirm a second IS_ACQUIRE_INPUT is refused) | MIT |
| #953 5c26fa8789 | app_server, input_server, registrar, storage | Checks client counts: polygon, shape, clip-shape, line-array and glyph counts with `valid_count()` and NULL allocations; checks workspace columns and rows separately; refuses modifier keys > 0x7f; MIMEManager refuses invalid or `.`/`..` types; checks the length in `Database::Delete`; adds registrar recent-entry checks | Renga has none (`ServerWindow.cpp` l.2958, 2986, 3593, 3732 read `pointCount` unchecked; `Desktop.cpp:SetWorkspacesLayout` l.1129 multiplies first). Upstream 60b1c09ce5 and d0a08291e8 cover the TRoster part only | port (app_server, input_server, MIMEManager, Database::Delete); upstream (60b1c09ce5 for TRoster) | c | yes (src/servers/app) | none | MIT |
| #948 0e59d6f4c1 | app_server | AS_RECONNECT_BITMAP: the area must belong to the client team and the bitmap must fit it; AS_ADD_FONT_MEMORY checks the offset against the area size | Upstream 87f513bd4d (fit check inside `ClonedAreaMemory::Clone`) and 7d13dd8e8d (font offset). Upstream does **not** check the area's owner team | upstream (87f513bd4d, 7d13dd8e8d) + port the `info.team == ClientTeam()` check in `BitmapManager::CloneFromClient` | c | yes | none | MIT |
| #891 272f441a1a, df6d6fb784 | app_server, Interface Kit | AS_GET_STRING_WIDTHS writes a size_t into an int32 array (heap overwrite); BitsLength int32 overflow; gradient stop offsets index the colour array unchecked; ServerBitmap::HasValidSize (width > INT32_MAX/8 wraps the row length); BBitmap counts the +1 row and column | Upstream 2e2af77e2c (string widths), 3a78189a29 (64-bit cast), 53aae88778 (zero size), e18eb8e306 (stop offsets limited to 0..255 in BGradient). Still missing upstream: width/bytes-per-row wrap, since `get_bytes_per_row` overflows for huge widths, and `ServerBitmap::ServerBitmap` then takes `max(bpr, wrapped)` | upstream (the four commits) + port `HasValidSize()` and the BBitmap size check; the Painter clamp is optional defence in depth | c | yes | none (commit says QEMU-checked) | MIT |
| #916 661ec4790c, 32501df1a1 | app_server, App and Interface Kits | Bounds shape points, ReadRegion counts, LinkReceiver areas (owner, name, size), DrawPixels copy, PushPicture debugger, append-to-self, glyph char arrays (terminated, read status checked) | Upstream 9879ce43ce (char arrays), b0e75634c4 (shape points, ReadRegion <0, ReadShape), 00963f8e69 (LinkReceiver area). Still missing upstream and in Renga: `Painter::_IterateShapeData` bezier `while (count)` with count%3≠0 loops forever and reads past the points (arcs read 2 extra); `ServerPicture.cpp` l.646 copies `height * bytesPerRow` into a smaller bitmap; l.1262 calls `debugger("already pushed a picture")`; AS_PICTURE append-to-self; ReadRegion has no upper bound; glyph counts are used after a failed read | upstream (3 commits) + port the residual (Painter and BShapeIterator %3, DrawPixels, PushPicture, self-append, ReadRegion bound, glyph read init) | c | yes | none | MIT |
| #892 c88b8993a5 | App Kit, app_server, registrar | BMessage: sized Unflatten from ports (TLS), full `_ValidateMessage` (hash table, chains end, next_field off-by-one, 64-bit offsets, name and string termination, variable-size items, count 0), area-message ownership, Find<T> copy size, app_server sized unflatten | Upstream a073b19265 and 6f487e5707 (area checks), 1143c74b2d (sized port reads), 5946f05b3b and 287a6d7459 (sized Unflatten and its callers), d0a08291e8 (SET_SIGNATURE strlcpy). Upstream `_ValidateMessage` still has `next_field > field_count` (off by one), int32 offset sums, no chain or termination checks, and `hash_table_size` only checked as `>` | upstream (those 6) + port the rest of `_ValidateMessage`/`_ValidateFieldData`, as a static helper in Message.cpp to keep `headers/os` unchanged | a | yes (headers/os/app if taken as-is) | none (commit says QEMU-checked) | MIT |
| #915 7cbf19cf2c | app_server | Separate lock for the HWInterface listener list (double free when apps open and close windows at once) | Upstream aa1a2e466a fixes the same race with exclusive access (fixes #20293). Bug present in Renga | upstream (aa1a2e466a; apply on Renga's changed HWInterface.cpp and ScreenManager with MultiOutput) | c | yes | none | MIT |
| #962 caceca20dc, e46922b383 | app_server, input_server, App Kit | Lock DecorManager state; input_server: a removed method is not used after unload (falls back to keymap), method menu archived, screen frame locked; delete a removed method outside the list lock; BMessage releases the cached reply-port slot after a timeout | Not in Renga or upstream. `DecorManager.cpp` is unchanged in Renga (no lock). Renga `Message.cpp:_SendMessage` l.2386 leaves `sReplyPortInUse` set when the port is recreated. Upstream 131ed760c1 only locks `_BMethodAddOn_` | port (DecorManager lock; input_server method removal and frame lock without Renku's rotation; reply-port slot). Compositor hunks skip | c | yes | none | MIT |
| #1127 d7227deb00 | app_server Painter | Bilinear and nearest-neighbour scalers keep `column*4` in a uint16, which wraps above 16384 source px (seam); now store the column and multiply at use | Bug present in Renga and upstream (`DrawBitmapBilinear.h` l.554 `(uint16)index` of byte offset; `DrawBitmapNearestNeighbor.h` `xIndices[i] *= 4`) | port (Renku's NearestNeighbor carries the parallel-rows change; 3 files including the .nasm) | c | yes | none | MIT |
| #959 c58c95b104, 68e04841c4 | app_server compositor, styles | Bounds compositor corner masks, wobble size, StyleDecorator tab location, StyleCanvas checks; rounds new window frames | Only Renku's compositor and StyleDecorator; Renga has neither | skip: needs Renku's compositor and decorator styles (take with them if the option is taken) | c | yes | none | MIT |
| #760 e0cc44dfca | app_server | Trims pending cursor damage to the screen so InvalidateRegion doesn't stop at an off-screen rect | `_TakeCursorDamage` and the pending-frame path exist only with Renku's compositor | skip: compositor-only path (note: Renga's `HWInterface::InvalidateRegion` also returns at the first failing rect) | c | yes | none | MIT |
| #434 170a041c48 | app_server, virtio accelerant | Open the graphics device with O_CLOEXEC so input_server doesn't inherit it | Upstream fc2bb90afe (all accelerants and AccelerantHWInterface). Bug present in Renga: `AccelerantHWInterface.cpp:_OpenGraphicsDevice` has no O_CLOEXEC | upstream (fc2bb90afe; apply to Renga's reworked AccelerantHWInterface; it matters for Renga's unattended restart) | c | yes | none (commit tested in QEMU virtio-vga) | MIT |
| #408 0be6983215 | app_server | Two crashes when the decorator or colours change while windows open: NULL TopView in ColorUpdated; a decorator from an unloaded add-on (add-ons are now kept loaded, with a generation counter) | Bug present: Renga `Desktop.cpp:ColorUpdated` l.1890 calls `window->TopView()->ColorUpdated` unchecked, and `DecorManager::SetDecorator` unloads the old image | port (Window.cpp and Desktop.cpp differ in Renga; drop Renku's compositor fields) | c | yes | none | MIT |
| #411 693283b8cc | app_server | Safe mode "Disable user add-ons" loads only system decorators | Upstream 8bf39ccf93 skips decorators in safe mode, with a TODO for the user add-ons case | upstream (8bf39ccf93) + port the user-add-ons check (`DecorManager::_LoadDecor`) | c | yes | none | MIT |
| #297 747b463850 | app_server | Keep a slid tab's position when decorators reload | Not in Renga (`Window::ReloadDecor`) or upstream | take (5 lines; context differs, so cherry-pick with -x and resolve) | c | yes | none | MIT |
| #545 22b3951575 | app_server EventDispatcher | Take the cursor position from mouse down and up as well as moves (touch taps landed at the previous position) | Not in Renga: `EventDispatcher.cpp` l.814 does not update `fLastCursorPosition` for B_MOUSE_DOWN/UP. Complements Renga 1cdd2a5d29 (absolute pointers) | port | c | yes | none | MIT |
| #586 07e7acb818 | app_server VirtualScreen | At a workspace switch, set modes on the screens it holds instead of `_Reset()` (others saw a NULL HWInterface) | Not in Renga or upstream (`VirtualScreen::SetConfiguration` resets). App threads in Renga can also use `Desktop::HWInterface()` during the switch | port (check against MultiHead v2 and f1d9ad14d3) | c | yes | none | MIT |
| #495 8857712a2f | app_server Jamfile | All app_server sources depend on the freetype headers (parallel build race) | Not in Renga; the race is still there with Renga's added sources | port (rebuild the list with Renga's sources) | c | yes (src/servers/app) | build | MIT |
| #332 c1e4c1c50f | app_server | WindowBuffer and Compositor classes | None in Renga (Renga composites only in its Wayland compositor) | taken (batch 21, M-22 item 2, Kasen phase 2, `-x`) | d | yes | compositor_test | MIT |
| #331 a6fb863683 | app_server | WindowShape: a window's outline for a compositor | None | taken (batch 21, M-22 item 2, Kasen phase 2, `-x`) | d | yes | compositor_test | MIT |
| #334 9ece3c26e5, 4041b4e44d | app_server | Composite the desktop from window buffers; round the Default decorator's corners | None | taken (batch 21, M-22 item 2, Kasen phase 2, `-x`; ServerWindow/Window conflicts kept both sides) | d | yes | compositor.window_pixels, uncover_no_redraw | MIT |
| #335 51272ce5b5 | app_server | Free hidden windows' buffers; clicks pass through cut-off corners | None | taken (batch 21, M-22 item 2, Kasen phase 2, `-x`) | d | yes | compositor.buffers | MIT |
| #336 f3fd05722e | app_server, Appearance | Composited desktop setting (off by default, always off in safe mode); Compositor tab | None | taken (batch 21, Kasen phase 2, `-x`; Appearance tab; harness `--composited` for tests) | d | yes | compositor.state | MIT |
| #337 4e80389657 | app_server | Composite on its own thread, paced to the screen | None | taken (batch 21, Kasen phase 2, `-x`; Renga's FramePacer runs only without the compositor) | d | yes | compositor_test, front_copy (composited) | MIT |
| #450 1b8f0c27d2 | app_server | Composite in bands on several threads | None | taken (batch 21, Kasen phase 2, `-x`) | d | yes | compositor_test (composited runs) | MIT |
| #435 bc7401fea8 | app_server | Direct windows (BDirectWindow) draw through the compositor | None | taken (batch 21, Kasen phase 2, `-x`; Renga's M-30 flush kept) | d | yes | screen_read.direct_window (composited) | MIT |
| #454 8a82614749 | app_server | Page flipping on a composited desktop | None (Renga uses FrontCopy back-to-front copies) | option (compositor family) | d | yes | none | MIT |
| #532 45c52f0099, 7a6e6a9269 | app_server | Set the redraw flag before waking the window thread; keep the old picture while a window redraws | 45c52f0099: bug present in Renga and upstream (`ServerWindow::RequestRedraw` posts AS_REDRAW before `atomic_add(&fRedrawRequested, 1)`, so a lost wake-up is possible). 7a6e6a9269 is compositor-only | 45c52f0099 taken (batch 21, Kasen phase 2, `-x`); option 7a6e6a9269 (needs page flipping and wobble first) | c / d | yes | none | MIT |
| #338 15f03bcf89 | app_server, Appearance | Window shadow and rounded-corner options | None | taken (batch 21, Kasen phase 2, `-x`; options in Appearance, as RenkuOS sets them) | d | yes | screenshot compositor_desktop | MIT |
| #340 36698b04be | app_server | A glow instead of a shadow on dark themes | None | taken (batch 21, Kasen phase 2, `-x`) | d | yes | none | MIT |
| #341 db3dd37692 | app_server, Appearance | See-through windows while dragging | None | taken (batch 21, Kasen phase 2, `-x`; Renga's snap drag state kept) | d | yes | none | MIT |
| #377 35189feb3b | app_server, Interface Kit | Windows with a transparent background: B_TRANSPARENT_WINDOW (0x80000000) and `is_composited_desktop()` | None; the flag bit may collide with future upstream flags | taken (batch 21, Kasen phase 2) with B_TRANSPARENT_WINDOW and `is_composited_desktop()` in the private WindowPrivate.h, not headers/os (Q-K2) | d | yes (headers/os) | compositor.transparent | MIT |
| #452 5aa1bf6b2e | app_server | Wobbly windows while dragging | None | option (compositor effects) | d | yes | none | MIT |
| #451 f72fc12b6f | app_server, Appearance | Wobbly-window setting and spring model | None | option (compositor effects) | d | yes | none | MIT |
| #762 f139357474, b194ba68cf | app_server, Appearance | Minimise into the Deskbar like a lava lamp (WindowLamp, with a unit test) | None | option (compositor effects) | d | yes | WindowLampTest (unit, host-buildable) | MIT |
| #604 aba8ae6bf0 | app_server | The shadow follows rounded corners | None | option (compositor effects) | d | yes | none | MIT |
| #531 3ac3313382 | app_server | Redraw the shadow around a sliding tab | None | option (compositor effects) | d | yes | none | MIT |
| #605 d821cc360d | Appearance | Glass settings in the Compositor tab | None | option (compositor effects) | d | no | none | MIT |
| #630 f5ecd0da6d, a14309ef6a | app_server, Interface Kit | `BPrivate::get_window_preview()` from compositor buffers (for Renku Mobile's switcher) | None. Renga has screen capture behind permission (CapturePrivacy). Previews of other teams' windows would get around "Hide from capture" | option (compositor family); if taken, CapturePrivacy must gate it | d | yes | WindowPreviewTest (in-guest app) | MIT |
| #656 5004c5c0ff, 7b4139f1a0 | app_server | Fit and decorator options for get_window_preview() | None | option (with #630) | d | yes | WindowPreviewTest | MIT |
| #657 b32e23589f, 9b3cc10221 | app_server | Keep the last picture of hidden windows for previews | None | option (with #630) | d | yes | WindowPreviewTest | MIT |
| #358 d140c299bf | app_server | The canvas that decorator styles draw on | None | option (decorator-styles family: a new add-on API) | d | yes | none | MIT |
| #359 7efb11c803 … cf49c8ff3d (6) | app_server, DecorStyle.h | Built-in engine for decorator styles, StyleDecorator on TabDecorator, refuses draft styles | None | option (decorator-styles family; new public add-on header `headers/os/add-ons/decorator/DecorStyle.h`) | d | yes (headers/os) | none | MIT |
| direct d27aa24fe5 | app_server, DecorStyle.h | Rounded corners for decorator styles (DECOR_STYLE_API_VERSION 4) | None | option (needs the compositor and styles) | d | yes (headers/os) | none | MIT |
| direct 8c089628f3 | app_server | `parallel_rows()`: back-to-front copy and bitmap scaling on up to 4 cores (StarFive JH7110 uncached FB) | Renga's FrontCopy (4e8d4a26bb) uses SIMD changed-pixel copies on one thread; nothing in parallel | port (optional; merge into FrontCopy rather than `_CopyToFront`; measure on QEMU and real x86 first) | d | yes | none (commit has a benchmark) | MIT |
| #1124 b453381be6, 8ccfcd59cb | app_server Painter | Fast paths for B_ALPHA_COMPOSITE fills and unscaled, tiled and translated bitmaps (WebKit); fixes renderer offset in the direct paths | None in Renga or upstream. The offset bug is latent without the new paths | port (after 8c089628f3 or without its NoScale hunk); bit-exact test included | d | yes | AlphaCompositeExactTest and Benchmark (SimpleTest, run in guest) | MIT |
| #436 859caaf6c2 | app_server fonts | Colour emoji fonts (CBDT, FT_LOAD_COLOR); Noto Color Emoji in fallbacks | None in Renga or upstream | port (d; independent of the compositor; check with Renga's largefont and the Ctrl-key font paths) | d | yes | none | MIT |
| #761 19a892add8 | app_server, Interface Kit | `BPrivate::begin_window_drag()`: app_server drags a self-drawn title bar (Wine) | None; Kasen snapping applies only to tab drags | option (useful for Renguin and Wine with Kasen snapping; protocol code outside the sequential range) | d | yes | none | MIT |
| #428 9513ecc420 | app_server | Screen observer for remote-desktop capture | Renga has ScreenCaptureManager, ScreenReader and CapturePrivacy (4d383de9e7, a22d9aba98), with permission and an indicator | have (Renga's capture API; Renku's has no permission model) | d | yes | none | MIT |
| #440 a925c549f9, 09d5c325bd, de7c48f14d | app_server, input_server, Interface Kit | Screen rotation (ScreenRotation.h; AccelerantHWInterface; touch and tablet turned with it) | None; it conflicts with Renga's MultiOutput and FrontCopy in AccelerantHWInterface | option (architect; a rework onto MultiOutput is needed) | d | yes | ScreenRotation unit test | MIT |
| #442 0ee9101e6c | Screen prefs, screenmode | Rotation menu and `screenmode -r/-R` | None | option (with #440) | d | no | none | MIT |
| #285 d68bba19f8, 32371a3688 | app_server, tests | Tell applications when the control look changes | None | option (with #284) | d | yes | ControlLookSwitchTest (in guest) | MIT |
| #284 8cdccf9ad8, 20512ea57c, c613f71ae8 | Interface Kit | Running applications switch control looks; BSlider bar colour follows the look; no control look in GUI-less teams | None. Public: B_CONTROL_LOOK_UPDATED, BSlider reserved slot, private BView method. BControlLook itself is unchanged | option (new capability; add-only ABI checked, size unchanged) | d | no (headers/os) | via #285 | MIT |
| #280 eafc85abb4 | Appearance, app_server | A switch for ZSnake, saved by app_server | None | option (with #279) | d | yes | none | MIT |
| #279 0161c9db5c … 1118615561 (4) | Interface Kit | ZSnake (Dano's submenu join); off by default; only one thread quits a menu's cached window | None. `menu_info.zsnake` fits in the padding. 1118615561 (a cached-window quit race) is a separate fix | option (ZSnake); take 1118615561: the double Quit() race is present in Renga's `Menu.cpp:_DeleteMenuWindow` (upstream code) | d / c | no (headers/os) | none | MIT |
| #1049 afac7ea2af | Interface Kit BMenuField | Remove the mouse-down filter when tracking ends (after a quick tap no click reaches the window) | Bug present in Renga and upstream: `MenuField.cpp` removes the filter only in MouseUp/DetachedFromWindow | take | c | no | none | MIT |
| #402 2866a707d9 | Interface Kit PicturePlayer | Aligned copies of unaligned picture data (ARM fault) | Not in Renga or upstream (84ff67d52b is a different empty-picture check) | take | a | no | none | MIT |
| #246 b4d59fed21, e2480454c9 | Interface Kit tool tips | Take the reply's tip reference before SendReply (use-after-free race); release the tip SetToolTip(const char*) creates | b4d59fed21: bug present in both (`ToolTipManager.cpp` acquires after SendReply). e2480454c9: Renga and upstream already use `BReference<BToolTip>(…, true)` in `View::SetToolTip(const char*)` | take b4d59fed21; have e2480454c9 (View.cpp) | c | no | none | MIT |
| #190 83fb375925 | App Kit BMessage | PrintToStream copies unaligned fields before printing (ARM fault) | Bug present in both (`Message.cpp` `print_to_stream_type`) | take | a | no | none | MIT |
| #938 16335f64d4 | App Kit MessageAdapter | Keep the what code when converting to KMessage | Upstream 17416d5b6b (also Unset()) | upstream | a | no | none | MIT |
| #914 d647da9a62 | App Kit MessageAdapter | 32-bit sizes in R5 flattened messages on 64-bit | Upstream 08ab2a8f6f (also the Dano unflatten path) | upstream | a | no | none | MIT |
| #935 d59abdd9c8 | Interface Kit TextInput | Multibyte text and Invoke() in the masked BTextControl | Fixes Renku's own masking from #10, which Renga lacks (upstream uses BTextView::HideTyping) | skip: depends on #10 | c | no | none | MIT |
| #455 03a49467c5 | Interface Kit DecorInfo | CurrentDecorator() finds a decorator outside the decorator folders and never returns NULL (Appearance crash) | Bug present in both (`DecorInfo.cpp:CurrentDecorator` returns `FindDecorator(name)`) | take | c | no | none | MIT |
| #10 4e35086642, 507c3d3166, 30c8060b0d, 5d57e00a3d | Interface Kit | BMarkdownView with md4c; password masking for BTextControl | None; upstream has `BTextView::HideTyping`. Public: new class without reserved slots, `md4c.h` in headers/os | skip: new public API without ABI padding; if wanted, rebuild as a private or shared-kit class (architect) | d | no (headers/os) | TestMarkdownView | md4c MIT; rest MIT |
| #30 64470bf77b, #76 4233c205f6, #253 702869e5ab | Interface Kit, shared kit | md4c gcc2 build fix; drop `override`; table-cell wrapping in BMarkdownView | Follow #10 | skip: depends on #10 | d | no | TestMarkdownView | MIT |
| #679 da3bf51dbd, e9d52b55da | input_server | An input method sets a vector icon (public `SetIcon(const uint8*, size_t)`); icons guarded by a lock | Upstream 131ed760c1 locks `_BMethodAddOn_` (a different shape). The vector icon is new public API | upstream (131ed760c1) for the lock; option for the vector icon (public API addition) | c / d | no (headers/os/add-ons) | none | MIT |
| #456 9f75ccfaee | input_server MethodReplicant | Target method submenus recursively; redraw the active icon when it changes | Bug present: Renga `MethodReplicant.cpp` l.283 and 387 use non-recursive `SetTargetForItems` | take | c | no | none | MIT |
| direct 9153b97ee0 | input_server | Scale the input-method Deskbar item; vector "Roman" icon | None; it helps Renga's largefont audit (1f5a9d5774) | port (needs #679's vector icon, or a version with CMAP8 scaling only) | d | no | none | MIT |
| #445 cb9bc57ebb | Input prefs | Select a device asked for by name; InputApplication's `fWindow` was never set (crash when posting) | Bug present: Renga `Input.cpp` l.54, 65 and 71 post to `fWindow`, which is never set | port (fWindow fix as a); name selection is d | a / d | no | none | MIT |
| #1103 d305c527b8 | Printers | Show transport names in sentence case | None | take (UI text; adds catalogue strings) | d | no | none | MIT |
| #1102 1fc30ef3a7 | Printers | Stop the pending-jobs text piling up | Upstream 4e7196a021 (the same fix) | upstream | a | no | none | MIT |
| #754 b0d36e489a | Media prefs | "Show single channels" and a "Mono output" menu (mixer parameter 100) | Needs Renku's mixer #738; Renga has its own audio routing (35ce7b3be0) | skip: depends on Renku's mixer change (offer to the audio area) | d | no | none | MIT (Media-OS port) |
| #735 7470d9f0fb | Media prefs | List each output once (multi_audio spare jack) | The spare jack is Renku and Media-OS multi_audio #326 | skip: Renga's multi_audio has no spare jack (revisit if #326 is imported) | d | no | none | MIT |
| #249 917e0e9e30, 2aee4b6c3c | Media prefs | Rebuild lists on B_MEDIA_FLAVORS_CHANGED; show defaults without setting them back (fallbacks were being saved) | 917e0e9e30: Renga's `MediaWindow.cpp` l.208, 238 and 389 already watch flavors. 2aee4b6c3c: bug present, Renga `MediaViews.cpp:SetDefaultInput/SetDefaultOutput` l.460 and 471 call `SetAudioInput/Output` | have (917e0e9e30); port (2aee4b6c3c, onto Renga's changed MediaViews) | b | no | none | MIT |
| #634 c0991fc8d7 | Screen prefs | Offer the driver's own refresh rates (4K at 30 Hz); drop impossible rates when the resolution changes | None | port (Renga's ScreenWindow is changed by Displays and Wayland) | d | no | none | MIT |
| #441 7927185ccd | Screen prefs | Don't revert workspaces with no original mode (an uninitialised mode was set) | Bug present: Renga `ScreenMode.cpp:Revert` l.316 compares and sets `fOriginal[workspace]` without knowing whether it was filled | port | a | no | none | MIT |
| #401 ebbab57c5c | Screen prefs | Round a single refresh rate like the selected mode's (VESA and framebuffer) | Bug present (upstream code) | take | c | no | none | MIT |

### 1b. Accelerants, graphics drivers, input add-ons (sub-scan; same columns)

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| #904 e4d315d6b0, 562a3359a7 | accelerants/common EDID | edid_decode() read extension blocks past the one 128-byte block callers pass, and decode_cta_block() wrote past `data_blocks[8]`; adds bounded edid_decode_blocks(), reads block 1 over DDC and radeon DP, HDMI mode only with the HDMI VSDB | Bug present in Renga and upstream (CTA parser came with upstream af136a21bd, in base): `decode_edid.c:decode_cta_block` `data_blocks[num_data_blocks++]` unbounded, `edid_decode` loops `raw[i]` for `num_sections` | take (both commits; the radeon_hd hunks need #420 context only loosely) | a | no (headers/private, accelerants) | none | MIT |
| #433 62028aed55 | intel_extreme kernel driver | parse_vbt_from_bios() stops at the device_configs array size, not >10 | Identical to upstream f60dfc88e6 | upstream | a | yes (kernel/drivers) | none | MIT |
| #433 86edef7549 | intel_gart | Gen8+ GGTT: 64-bit PTEs, GGTT at GTTMMADR+8 MB, no PGTBL_CTL write; ADL-N bridge 0x461c | None in Renga or upstream (`intel_gart.cpp:set_gtt_entry` still uses the CHV/BXT 32-bit encoding for all Gen8+) | port (with care: changes every Gen8+ GPU; needs hardware testing on BDW/SKL/KBL/TGL before default) | a | no (kernel/busses not listed; it is a kernel module) | none | MIT |
| #433 f8f758cfb3, 0d88b2bbe1, 5dad7b5cae, 99c4780f64 | intel_extreme Gen12 | Fix Gen12 DDI routing/DDC pins/pipe D, combo PHY PLL (bounded waits, DPLL choice), drive ADL combo PHY ports without BIOS (DP training, DP++), drop per-flip trace | None; Renga `Ports.cpp` has no `_IsComboPhyPort`/`MaxPixelClock` | port (large, ~1.3k lines; take as one series on intel_extreme, after 86edef7549) | a (fixes) / d (BIOS-less lighting) | headers/private only; accelerant not protected | none | MIT (cites Linux i915, MIT) |
| #433 073a4415e0 | intel_extreme | Horizontal "combine" dual-monitor via the nvidia-style TKTK multimon tunnel on ADL pipes A+B | Renga has MultiHead.h v2 (a55e2329f8) as its multi-screen model; only virtio implements it | option (second multi-monitor path; architect to decide whether intel should instead implement MultiHead v2) | d | no | none | MIT |
| #433 a9c6eea36d | intel_extreme, intel_gart | Add ADL-N 8086:46d4 (N150) and host bridge 461c | Not in Renga or upstream | take (after 86edef7549) | d | yes (kernel/drivers id table) | none | MIT |
| #811 385382aea3 | intel_extreme TGL | Keep the BIOS-trained DP link (rate from DPLL) on Tiger Lake combo PHY ports | None | port (depends on #433 0d88b2bbe1) | a | no | none | MIT |
| #635 efca11c65b | intel_extreme | Cap TMDS sinks on combo PHY ports at the EDID range max pixel clock | None | port (depends on #433 MaxPixelClock/DP++ code) | a | no | none | MIT |
| #633 b3754c4097 | intel_extreme | propose_display_mode refuses clocks ComputeHdmiDpll() cannot make, instead of garbled screen | Renga `mode.cpp:intel_set_display_mode` logs port failure and returns B_OK (bug exists for TGL+ HDMI) | port (uses #433 `_IsComboPhyPort`, `_IsPortLit`) | a | no | none | MIT |
| #640 6fa88cbda7 | intel_extreme | LVDS on PCH: fall back to VESA EDID, VBT panel data, BIOS LVDS_PORT_EN when GMBUS EDID fails | Bug present: `Ports.cpp:LVDSPort::IsConnected` PCH branch has only the detect bit + HasEDID(); fallback exists only for gen<=4 | take | a | no | none | MIT |
| #642 d0235114cc | intel_extreme | Write PLANE_OFFSET on BDW and KBL so MOVE_DISPLAY (page flip) actually moves | Bug present: `mode.cpp:set_frame_buffer_registers` lacks BDW/KBL in the HAS-style branch | take | a | no | none | MIT |
| #944 ab50d5051b | intel_extreme | No overlay buffers on Lake family (no OVADD overlay engine there) | Bug present: `hooks.cpp:get_accelerant_hook` B_ALLOCATE_OVERLAY_BUFFER excludes SER5/SOC0 only | take | a | no | none | MIT |
| #703 45dc2bd183 | intel_extreme | Offer 2048x1152…2560x1600 nominal modes on internal panels ≥3000 px wide (panel fitter scales) | None | take | d | no | none | MIT |
| #711 9c5ea08390 | accelerants/common | Horizontal frequency computed as pclk/h_total (was h_total*vfreq/1000, wrong) | Bug present in Renga and upstream: `create_display_modes.cpp:ModeList::AddModes` line 306 | take | a | no | none | MIT |
| #711 7ec043018d, 4b2ce9eb86 | accelerants/common | Base modes may add refresh rates the EDID lacks; add CVT-RB modes up to 225 MHz | None | take (with 9c5ea08390; affects every accelerant's mode list, screen-test on a few monitors) | d | no | none | MIT |
| #48 25ac5d8017 (b62f137433) | intel_extreme, intel_gart | Enable ValleyView Mobile 0f30-0f33, read GGC from the display function, SNB stolen-memory table for VLV/CHV, pipe size | Disabled (`#if 0`) in Renga and upstream | port (with #708/#710; check Renga's id table) | d | yes (kernel/drivers) | none | MIT |
| #708 86cd5bf747 | intel_extreme VLV | Keep firmware mode on VLV instead of writing uninitialised DPLL divisors | Renga `pll.cpp` "TODO: VallyView" path | skip: superseded by #710 (or take only as interim with #48) | a | no | none | MIT |
| #710 065e53e3d7, c2a57770ce | intel_extreme VLV | Program VLV DPIO PLL and PHY for HDMI (new ValleyViewPLL.cpp), pipe off before same-clock mode switch | None | take (after #48, #708) | d | no | none | MIT (new files MIT, from Linux i915 MIT) |
| #420 d4a40ab3cf | radeon_hd | AtomBIOS record offsets were added to a uint16* (doubled), reading outside the BIOS (crash on Stoney) | Bug present: `connector.cpp:connector_probe` lines 802/870/879, `pll.cpp:pll_ppll_ss_probe` 179, `pll_asic_ss_probe` 229 | take | a | no | none | MIT |
| #420 155021747c | radeon_hd | dp_get_lane_count() never below 2 lanes, even for 1-lane sinks | Bug present: `displayport.cpp:dp_get_lane_count` | take | a | no | none | MIT |
| #420 b196cad2b9, 4d1b7c4dc4, 7a2a3afb83, da3feebcce, 542518476a, f92a41909c, e0a687430e, 9698fd2e7b, 4b62480cf3 | radeon_hd DCE 8-11 | APU FB location, LB_DESKTOP_HEIGHT, keep GRPH_CONTROL layout, power gating off, EDID bpc, LUT mem power, eDP ASSR, native-only panel modes, DENORM | None in Renga or upstream | take (series; hardware-tested on Stoney only) | a | no | none | MIT |
| #420 7bdadf1d9b | radeon_hd kernel driver | Enable Stoney Ridge 1002:98e4 | Disabled in Renga/upstream | take (after the series) | d | yes (kernel/drivers) | none | MIT |
| #1162 e3fde55ac6 | radeon_hd | Keep GRPH_CONTROL tiling fields on DCE 4-6 too | None; extends #420 7a2a3afb83 | take (after #420) | a | no | none | MIT |
| #318 3e815aea68, aeefa7d4cf | radeon_hd | PLL pick only for DCE 6.1, SetDCEClock for DCE 11.2, V2 SS names; TMDS and per-chip pixel clock caps, zero-safe EDID range check, check mode at set | None; upstream 8f15a35626/6238910613 touch other pll.cpp hunks (pll_limit_probe, pll_compute) | take (also take upstream 8f15a35626 and 6238910613 as "upstream") | a | no | none | MIT (ported, declared MIT) |
| #370 46f8bef91f | radeon_hd DP | DP pixel clock, DCE 8-11 HPD reg byte offset, sink D3/D0, stop training on CR failure | Bug present: `connector.cpp:connector_pick_atom_hpdid` uses dword index for SEA/VOL/CAR | take | a | no | none | MIT |
| #303 9c2804eac6 | radeon_hd | Halt/resume Evergreen+ CRTCs at their own registers during MC setup | None (Renga halts via AVIVO D1/D2) | take | a | no | none | MIT |
| #421 1dd2925daa | radeon_hd | Retrace semaphore from a thread following CRTC 0 position (no vblank IRQ) | None; Renga app_server falls back to its timer | take | d | no | none | MIT |
| #468 fb90d7ee66 | radeon_hd | HDMI mode + AVI InfoFrame on DCE 4+ (new hdmi.cpp) | None (always DVI mode) | take (after #904's HDMI VSDB gate) | d | no | none | MIT |
| #301 ce993cffb1 | radeon_hd | Delete unused radeon_gpu_reset() | n/a | take (cleanup, trivial) | d | no | none | MIT |
| #73 a1f79d7351, 128a1aeb30 | radeon_hd | CRTC control state tracing fix; Renku UPSTREAM.md ledger entry | Upstream 7f32a78c62, already in Renga's base | have (7f32a78c62); docs commit skip: Renku-specific | a | no | none | MIT |
| #434 25f26e3c1e | virtio accelerant | Don't close the clone fd twice on clone failure | Bug present: `virtio/accelerant.cpp:virtio_gpu_clone_accelerant` err2 falls through to err1 | take | a | no | none | MIT |
| #434 89fe1d2165, a98bcaeb9e, 643569dda0 | virtio_gpu kernel driver | Open counting and shared display, refuse modes larger than the framebuffer, safe mode-switch order, GET_DEVICE_NAME | Bugs present in Renga's per-scanout driver: `virtio_gpu.cpp:virtio_gpu_open` re-creates sem/areas every open, `virtio_gpu_close` deletes commandDone, `virtio_gpu_set_display_mode` has no size check and unrefs the old resource before scanout switch | port (Renga's driver is per-scanout since a55e2329f8; redo the three fixes per displayInfo[i]) | a | yes (kernel/drivers) | none (QEMU virtio-vga runnable in harness) | MIT |
| #568 71eb8325c6 | virtio accelerant + driver | Offer common sizes up to the framebuffer, one mode per size; export framebuffer size | None; Renga `virtio_info.h` changed by a55e2329f8 | port (after #434; also fix framebufferWidth 3240 typo, see notes) | d | yes (kernel/drivers part) | none (QEMU) | MIT |
| #438 e663482c22, 53c19d75a1 | virtio_input keyboard | Translate extended evdev codes; MSB-first key state bits | Upstream a93b43d127 (in Renga's base) rewrote this: `evdev_to_haiku_keymap`, `7 - (code % 8)` | have (upstream a93b43d127) | b | no | none | MIT |
| #565 524eb68e47 | input_server keyboard add-on | Send KB_SET_LEDS from its own thread (USB HID SET_REPORT can block 5 s); open device after threads | Not in Renga/upstream: `KeyboardInputDevice.cpp:_UpdateLEDs` ioctl in the reader thread | take | b | no | none | MIT |
| #184 04fdaf98e4 | input_server mouse add-on | Middle-button scrolling for trackpoints | None; Renga rewrote MouseInputDevice (309c89d93b pointer work) | option (port into Renga's MouseInputDevice behind an Input preference; default off, it removes middle-drag) | d | no | none | MIT |

Accelerant notes: Renga's accelerants are origin/master plus a55e2329f8 only. The virtio frame buffer is 3240 px wide (a typo for 3840) in Renga and upstream, and Renga's per-scanout driver has no mode-size check, so modes 3241 to 3840 px wide overrun it; fix this with the #434 port. #433 86edef7549 rewrites the GGTT for every Gen8+ GPU and was tested only on Alder Lake-N (high risk). #433 073a4415e0 (intel combine mode) is a second multi-monitor model beside MultiHead v2, for the architect. #811, #635 and #633 need #433 first, and #708 is a stopgap superseded by #710.

Accelerant ranking (sub-scan):
1. #420 d4a40ab3cf radeon_hd AtomBIOS offsets: out-of-BIOS reads/crash on every radeon_hd card. Evidence `origin/ce/main:src/add-ons/accelerants/radeon_hd/connector.cpp:connector_probe` (lines 802, 870, 879 `(uint16*)gAtomContext->bios + tableOffset`), `pll.cpp:pll_ppll_ss_probe`/`pll_asic_ss_probe` (179, 229). 10-line take.
2. #904 EDID decode bounds: `accelerants/common/decode_edid.c:decode_cta_block` writes `data_blocks[num_data_blocks++]` with no bound against `[8]` (`headers/private/graphics/common/edid.h:141`); `edid_decode` reads `raw[1..num_sections]` beyond the single block callers pass. Monitor-supplied data, every accelerant.
3. #711 9c5ea08390: `create_display_modes.cpp:ModeList::AddModes` line 306 hfreq = `h_total * vfreq / 1000` (wrong formula), so EDID range checks reject/accept wrong base modes. One line.
4. #434 25f26e3c1e: `virtio/accelerant.cpp:virtio_gpu_clone_accelerant` double close.
5. #434 a98bcaeb9e (ported): `virtio_gpu.cpp:virtio_gpu_set_display_mode` no size check; Renga's framebuffer is 3240x2160 (`virtio_gpu_open`), so a 3840-wide mode makes the host read past the area. QEMU-testable.
6. #640 LVDS PCH fallback: `intel_extreme/Ports.cpp:LVDSPort::IsConnected` PCH branch.
7. #642 BDW/KBL PLANE_OFFSET: `intel_extreme/mode.cpp:set_frame_buffer_registers` (page flips do nothing on KBL; matters for any page-flipping presentation, e.g. GpuPresent).
8. #944 Lake overlay: `intel_extreme/hooks.cpp:get_accelerant_hook` (green colour key instead of video on TGL+).
9. #420 155021747c DP lane count: `radeon_hd/displayport.cpp:dp_get_lane_count`.
10. #370 radeon DP HPD/D3: `radeon_hd/connector.cpp:connector_pick_atom_hpdid` dword-vs-byte offset.
11. #565 keyboard LED thread: `input/devices/keyboard/KeyboardInputDevice.cpp:_UpdateLEDs` blocking ioctl in reader thread.
12. #434 89fe1d2165/643569dda0 (port): `virtio_gpu.cpp:virtio_gpu_open`/`virtio_gpu_close` reinit and sem deletion per open; mode-switch order.
13. #318 radeon PLL/pixel-clock limits, #303 CRTC halt, rest of #420 series, #1162.
14. #421 radeon retrace semaphore, #468 HDMI InfoFrame, #703, #711 modes, #568.
15. #433 intel_gart Gen8 GGTT + Gen12 series, then #811, #635, #633 (big, depends on hardware testing).
16. #48 + #710 ValleyView enable (device id enable in protected kernel driver).

## 2. Ranked list (highest value at the lowest risk first)

The evidence comes from `origin/ce/main` unless a row says otherwise. Items marked [accel] come from the
accelerant sub-scan.

1. **#916 residual, shape iteration.** In `src/servers/app/drawing/Painter/Painter.cpp:_IterateShapeData`,
   `while (count)` with `count -= 3` never ends for a bezier count that isn't a multiple of 3, and reads past
   the points. This is still true upstream after b0e75634c4. Any client can trigger it with one AS_FILL_SHAPE.
   Take upstream b0e75634c4, 9879ce43ce and 00963f8e69 first, then the Renku residual: the BShapeIterator and
   Painter %3, `ServerPicture.cpp:CanvasCallbacks::DrawPixels` (l.646 `height * bytesPerRow`),
   `ServerPicture::PushPicture` (l.1262 `debugger()`), the AS_PICTURE self-append, and the ReadRegion upper
   bound.
2. **#891 and #948.** Take upstream 2e2af77e2c, 3a78189a29, 53aae88778, e18eb8e306, 87f513bd4d and 7d13dd8e8d.
   Then port `ServerBitmap::HasValidSize()`: `ServerBitmap::ServerBitmap` takes
   `max(bytesPerRow, get_bytes_per_row(width))`, and the latter wraps for widths above INT32_MAX/8. Also port
   the area-owner check in `BitmapManager.cpp:CloneFromClient`, which has no team check, upstream included.
3. **bfc5f326ca (GHSA-f2rm-2xcr-gm9f).**
   - `ServerWindow.cpp:_CreateView` l.589, `_DispatchMessage` l.1147 and `_DispatchViewMessage` l.1284 read
     `view->Window()` of a view token that may belong to another window being deleted.
   - `InputServer.cpp:_AcquireInput` lets any team take over input, and `_ReleaseInput` lets any team release
     it.
   - Small; test it with Renga's unattended restart.
4. **#953, app_server and input_server parts.**
   - `ServerWindow.cpp:_DispatchViewDrawingMessage` and `_DispatchPictureMessage` (l.2958, 2986, 3593 and
     3732) read `pointCount`, `opCount` and `ptCount` unchecked into `new BPoint[count]`.
   - `Desktop.cpp:SetWorkspacesLayout` l.1129 `newColumns * newRows` wraps.
   - `InputServer.cpp:HandleSetModifierKey` has no key bound.
   - Also port MIMEManager `is_valid_type` (`.` or `..` used as a path) and `Database::Delete`.
5. **#434 170a041c48, taken as upstream fc2bb90afe.** `AccelerantHWInterface.cpp:_OpenGraphicsDevice` opens
   without O_CLOEXEC, so input_server keeps the device open across app_server restarts. This matters for
   Renga's unattended restart.
6. **#915, taken as upstream aa1a2e466a.** HWInterface `fListeners` is changed from app and window threads
   without a lock: `HWInterface.cpp:AddListener`/`RemoveListener` (upstream #20293).
7. **#892: upstream a073b19265, 6f487e5707, 1143c74b2d, 5946f05b3b, 287a6d7459 and d0a08291e8.** Then port the
   residual `_ValidateMessage` checks: in `Message.cpp:_ValidateMessage`, `next_field > field_count` (off by
   one), the 32-bit offset sum, hash chains that may not end, and unterminated names and strings. Make it a
   static helper to keep `headers/os` unchanged.
8. **[accel] #420 d4a40ab3cf.** `radeon_hd/connector.cpp:connector_probe` and `pll.cpp:pll_ppll_ss_probe`
   double AtomBIOS offsets through a `uint16*`, so reads land outside the BIOS.
9. **[accel] #904.** `accelerants/common/decode_edid.c:decode_cta_block` has no bound on `data_blocks[8]`, and
   `edid_decode` reads blocks it was not given. The data comes from the monitor.
10. **#408.** `Desktop.cpp:ColorUpdated` l.1890 follows a NULL `TopView()`, and `DecorManager::SetDecorator`
    unloads an add-on a window being created still uses.
11. **#962.**
    - `DecorManager` has no lock, though it is used from several threads.
    - The input_server active method is used after its add-on unloads (`InputServer::_MethodizeEvents`,
      `AddOnManager::_UnregisterAddOn`).
    - `Message.cpp:_SendMessage` l.2386 never frees the reply-port slot after a recreate, so the cache
      drains.
12. **#246 b4d59fed21.** `ToolTipManager.cpp:ToolTipWindow::MessageReceived` acquires the tip reference after
    `SendReply`, a use-after-free race.
13. **#1049.** `MenuField.cpp:_MenuTask` never removes `fMouseDownFilter` after a quick tap; the window then
    ignores clicks.
14. **#455.** `DecorInfo.cpp:DecorInfoUtility::CurrentDecorator` returns NULL for a decorator outside the
    folders, and Appearance crashes.
15. **#279 1118615561.** `Menu.cpp:_DeleteMenuWindow` can call `Quit()` twice, from Esc and from tracking.
16. **#532 45c52f0099.** `ServerWindow.cpp:RequestRedraw` sets the flag after posting, which can lose a redraw.
17. **#1127.** `DrawBitmapBilinear.h` l.554 and `DrawBitmapNearestNeighbor.h` store the byte offset in a
    uint16, which leaves a seam above 16384 px. The fix is correct; it is not a memory-safety issue.
18. **[accel] #711 9c5ea08390.** `create_display_modes.cpp:ModeList::AddModes` uses the wrong formula for the
    horizontal frequency.
19. **[accel] #434 virtio.** `virtio/accelerant.cpp:virtio_gpu_clone_accelerant` closes the fd twice.
    `virtio_gpu.cpp:virtio_gpu_set_display_mode` has no size check against a frame buffer allocated 3240 wide;
    port this into Renga's per-scanout driver.
20. **#445 fWindow.** `preferences/input/Input.cpp` posts to a `fWindow` that is never set.
21. **#441.** `ScreenMode.cpp:Revert` sets uninitialised `fOriginal` entries.
22. **#249 2aee4b6c3c.** `MediaViews.cpp:SetDefaultInput`/`SetDefaultOutput` save fallbacks as the user's
    choice.
23. **#456, #401, #297, #545, #411 residual, #402 and #190 (ARM alignment), #495, and #586 (medium; it touches
    VirtualScreen with MultiHead).**
24. **[accel] intel #640, #642, #944; radeon #420 155021747c, #370; #565.** Then the remaining accelerant
    series, as ranked in the sub-scan below.
25. **New capability worth a later batch:** #1124 (alpha-composite fast paths, with a bit-exact test), #436
    (colour emoji), 8c089628f3 (parallel copies, folded into FrontCopy), #761 (begin_window_drag for
    Wine/Renguin), #634, and 9153b97ee0 with #679 (scaled input-method icons, for largefont).

## 3. Notes

- **Order of work for group c.** Take the upstream series first, as `upstream` cherry-picks of the 27 commits
  listed at the top. After that, the Renku-only residuals listed above are small and well delimited. Taking
  Renku's versions instead would conflict with upstream on the next sync, in every hunk of `ServerApp.cpp`,
  `ServerWindow.cpp`, `LinkReceiver.cpp` and `Message.cpp`.
- **Conflicts with Renga's own app_server work.**
  - aa1a2e466a, fc2bb90afe, #586 and #440 touch `AccelerantHWInterface`, `HWInterface`, `ScreenManager` and
    `VirtualScreen`, which Renga reworked for MultiOutput, FrontCopy and the hardware cursor.
  - bfc5f326ca and #953 touch `ServerWindow.cpp`, which Renga changed by 41 lines.
  - #545 touches `EventDispatcher.cpp`, which Renga changed.
  - #408 and #297 touch `Window.cpp`, which Renga changed by 14 lines.
  - Renku's diffs also carry its compositor fields (`fCompositeAlpha`, `fTransparentRegion`, and so on). Drop
    them when porting.
- **Unattended restart.** bfc5f326ca makes input_server refuse IS_ACQUIRE_INPUT while the previous app_server
  team still exists. If Renga's restart starts the new app_server before the old team is fully gone, input is
  lost. Test with the harness's app_server restart case before merging.
- **#953 MIMEManager.** The new check rejects every registrar MIME request whose `"type"` field fails
  `BMimeType::IsValid`. Check that no existing caller sends a non-MIME `"type"`, such as the sniffer rule or
  app-hint requests.
- **#630, #656 and #657 window previews** would bypass Renga's capture permission and "Hide from capture"
  (49102adffa). If the compositor option is ever taken, CapturePrivacy must gate them.
- **The compositor family** (#331, #332, #334 to #338, #340, #341, #358, #359, #377, #435, #450 to #452,
  #454, #531, #532 second commit, #604, #605, #630, #656, #657, #762, d27aa24fe5, #959, #760) is about 8k lines
  in a protected path. It is off by default in Renku and always off in safe mode. Renga's FrontCopy
  changed-pixel path and GpuPresent.h (direct scanout) are its natural counterpart. This is an architect
  decision, not batch 19.
- **Public API additions for the architect:** B_TRANSPARENT_WINDOW (it uses the top window-flag bit),
  `is_composited_desktop()`, `DecorStyle.h`, B_CONTROL_LOOK_UPDATED, the BSlider reserved slot, `menu_info`
  padding, `BInputServerMethod::SetIcon(data, size)`, BMarkdownView, and BTextControl masking. No change to
  BControlLook or to any class size was found.
- **Tests.** Renku's app_server tests (WindowPreviewTest, WindowLampTest, AlphaCompositeExactTest,
  ControlLookSwitchTest) belong to option features. None of the hardening units adds a test; the commits cite
  manual QEMU runs. Regression tests for #916, #891, #948, #953 and bfc5f326ca would be a client that sends
  the malformed link messages. A harness test in Renga's `3rdparty/ce/tests/appserver` would cover them.
- **Licence:** every file in the slice is MIT; md4c is MIT, and the gfx8 AMD headers are MIT (Linux,
  AMD-copyright). No CDDL or GPL was found.

## 4. Batch 20: Renku's GPU stack in radeon_hd (description for docs/design/gpu-stack.md, no decision)

**What is in `renku/main` (25d5ad3271).** These are PRs #739 to #749, branch series `idumych/radeon-gfx8/01..11`,
from 2026-11-28 to 2026-12-07, plus dd4c1fd9c7, "drivers: check user pointers and stop trusting shared
graphics areas". They are not in this slice; they belong to the drivers slices.

- **Files.**
  - `headers/private/graphics/radeon_hd/radeon_gpu.h`, the UAPI.
  - `src/add-ons/kernel/drivers/graphics/radeon_hd/render_node.{cpp,h}`, about 2.6k lines.
  - `VramAllocator.{cpp,h}`.
  - `gfx8/{Engine,Fence,GfxRing,Gmc,Gpu,GpuVm,IhRing,Smu8}.cpp`, about 3.5k lines, with `Steps.h` and
    `RingInternal.h`.
  - `gfx8/amd/*.h`: AMD register and firmware headers from Linux v6.12, trimmed by a script, with a README.
  - `src/tests/add-ons/accelerants/radeon_hd/gpunode/` (gpunodetest, Shaders).
  - Small changes in radeon_hd `device.cpp`, `driver.cpp` and `radeon_hd.cpp`, and in the accelerant's
    `mode.cpp`.
- **Design.**
  - The device is a render node at `/dev/gpu/radeon_hd/<n>`. Each open fd is one client, and everything the
    client holds is freed on close or team death. Clients must open with O_CLOEXEC, and only the opening team
    may use the fd.
  - The interface is a set of ioctls with an exact-size check:
    - GET_INFO and QUERY_INFO;
    - BO_CREATE, BO_FREE and BO_MAP_CPU, with VRAM (the carve-out) or GTT (locked, snooped system pages)
      domains, a 64 MB maximum BO and 256 MB GTT per client;
    - VA_MAP and VA_UNMAP, with a per-client GPU address space on VMIDs 2 to 15, so 14 clients at once;
    - CS_SUBMIT and WAIT, with user fences in the client's VMID;
    - DEBUG_* test ioctls, compiled in only with `RADEON_GPU_DEBUG_IOCTLS`.
  - The kernel brings up the GFX8 engine itself: SMU8 firmware load, RLC, CP gfx ring 0, interrupt-driven
    EOP fences through the IH ring, and GPU VM. VM faults are redirected to a dummy page, as Linux does.
    Freed BOs are released after the client's work finishes, and a hang is recovered from.
  - Only GFX8 is covered, and only Stoney Ridge (APU, carve-out VRAM) has been tested. The first 32 MB of the
    carve-out stay with the display, and the last 2 MB with the engine.
- **Is it vendor-neutral?** Not as found. The UAPI is radeon-specific (`RADEON_GPU_*`, amdgpu-like but not the
  amdgpu or libdrm ABI), and nothing in `renku/main` abstracts it for other vendors. Renku's other GPU
  driver, `src/add-ons/kernel/drivers/gpu/powervr_jh7110`, has its own interface.
- **RADV, Zink and VK_RENKU_surface are not in `renku/main` at 25d5ad3271.** There are no Mesa or winsys files,
  and no `VK_RENKU_surface` string. They probably live in a separate Renku repository (a Mesa or haikuports
  fork). Their source, licence and design have to be fetched from there before gpu-stack.md can describe them.
  This scan cannot.
- **Licence.**
  - The new Renku files are MIT (Ian Dumych, SPDX MIT).
  - The `gfx8/amd/*.h` files are AMD's MIT notice from Linux `drivers/gpu/drm/amd`, which d5727f67f3 keeps
    in each file.
  - The gfx8 `.cpp` files that port Linux amdgpu logic carry AMD's notice too ("AMD's notice in the ported
    gfx8 files").
  - No GPL text was found, but the amdgpu-derived `.cpp` files should be checked file by file, since amdgpu
    is MIT but some drm core files are GPL.
- **How it relates to Renga.**
  - Renga's GpuPresent.h (744fa9b41e, provisional, version 1) is the presentation side: buffers as fds over
    SCM_RIGHTS, flip and vblank events. It is vendor-neutral by design, with feature code 'RGA', NVIDIA
    Quasar and LinuxKPI dma-buf in mind.
  - Renku's render node is the rendering and submission side for one AMD generation. They could meet if a
    radeon BO could be exported as an fd for GpuPresent; Renku has no BO export or dma-buf today.
  - The render node touches `src/add-ons/kernel/drivers/` (protected).
  - The questions for the architect: whether a second, radeon-only UAPI is acceptable next to Renga's LinuxKPI
    DRM route (amdgpu via LinuxKPI would give real RADV and libdrm ABI compatibility), and whether "Renku
    vendor-neutral" refers to a layer that has not been published yet.
