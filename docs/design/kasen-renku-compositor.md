# Kasen's compositor: RenkuOS's compositor family compared with Renga's plans

Status: design note for M-22 item 2 (2026-12-18). No app_server code has been written yet: app_server is a
protected path, and the outline and recommendation go to the maintainer on the relay first.

Decisions this note follows:

- M-22 item 2: Kasen (A-18) is built on RenkuOS's compositor family, compared first with Renga's plans (F-33,
  F-47, GpuPresent) and adapted, not replaced wholesale. It is off by default in its first image, always off
  in safe mode, and every PR passes the F-61 gate. The CPU path is the fallback; GPU composition comes after
  the batch 20 GPU stack.
- M-23 and M-24: Renga's own code is the base. Imports are ported onto it where they add something.
- M-30: tear-free drawing on every display path without a GPU driver, default on, with a switch; safe mode
  keeps the plain path.
- A-25 item 1: Appearance has reserved places for Kasen's settings (shadows, rounded corners, transparency,
  animations, tear-free drawing, the decorator choice).

Look-first (M-10): the roadmap register has F-33 "Compositor" (Not Started, "optional compositing app_server,
off by default") and F-47 (Designed: overlay bitmaps with GPU buffers, a flip queue, direct scanout). There
is nothing compositing in `docs/design/`, `3rdparty/ce/PORTING.md` or `docs/THIRD-PARTY-IMPORTS.md`. The
ledger rows are in `docs/design/renku-imports/graphics-ui.md` (rows #331 to #959, all "option",
section d). Renga's only compositor is its Wayland compositor for Renguin clients; it does not draw the
native desktop.

## What RenkuOS has

RenkuOS (remote `renku/main`, 1bc93cc89c; MIT, author idumych) builds the compositor in four layers. The
rest of the series depends on the first three commits.

| Layer | Commits (ledger #) | What it does | Size |
| --- | --- | --- | --- |
| Window buffers | #331 a6fb863683, #332 c1e4c1c50f | `WindowShape` (a window's outline); `WindowBuffer`, a B_RGBA32 kernel area per window, offset so that drawing code takes screen coordinates unchanged; it grows in 128-pixel steps, shrinks below half, and is capped at 512 MB | ~1.35k |
| Composition | #334 9ece3c26e5, #335 51272ce5b5, #336 f3fd05722e, #532 7a6e6a9269 | Builds the screen from the buffers into app_server's existing back buffer, back to front; frees hidden windows' buffers; the setting (off by default, off in safe mode) and an Appearance tab | ~0.7k |
| Frame pacing | #337 4e80389657, #450 1b8f0c27d2, #454 8a82614749, #435 bc7401fea8 | A compositor thread that sleeps on a semaphore until there is damage, builds at most one frame per refresh, and copies it in the vertical blank (or paces with a timer); bands on several CPUs; page flipping between two pages of the frame buffer; BDirectWindow through the compositor | ~1.0k |
| Effects | #338, #340, #341, #377, #451, #452, #531, #604, #605, #762, d27aa24fe5, #959, #760 | Shadows and glow, rounded corners, see-through windows while dragging, per-pixel transparency (`B_TRANSPARENT_WINDOW`, `is_composited_desktop()`), glass blur, wobbly windows (spring model), minimise "lamp" | ~3.5k |
| Decorator styles | #358 d140c299bf, #359 (6 commits) | A canvas and engine for decorator styles, StyleDecorator on TabDecorator, public add-on header `DecorStyle.h` | ~1.5k |
| Next to it | #440 a925c549f9 (rotation), #630/#656/#657 (window previews) | Screen rotation in HWInterface; `get_window_preview()` from compositor buffers | ~0.8k |

In all, about 8,000 lines, nearly all in `src/servers/app/`.

## What Renga has today

- **app_server always draws into a back buffer.** `AccelerantHWInterface` always allocates `fBackBuffer`
  (a `MallocBuffer` in B_RGBA32) and copies damaged regions to the frame buffer through `FrontCopy`, which
  has plain, stream and changed-pixel SIMD modes (4e8d4a26bb, f99374e18e). The copy runs whenever a region is
  invalidated, not once per frame and not timed to the retrace, so a fast-moving window can tear. Drawing
  never happens mid-frame into the visible buffer, so the first half of M-30 item 1 is already true.
- **MultiOutput and MultiHead.h v2** (a55e2329f8): one frame buffer per head, each with its own front copy.
- **WaitForRetrace** exists in HWInterface (`B_ACCELERANT_RETRACE_SEMAPHORE`), but app_server's drawing path
  does not use it.
- **GpuPresent.h version 1** (744fa9b41e, provisional): flips, vblank events and imported GPU buffers for
  Quasar. app_server does not call it yet; gpu-stack.md step 3 is "land GpuPresent v2 in app_server".
- **Kasen window management** (F-25, afec25b4c7 and later): snap layouts, the window menu and workspaces in
  `Desktop` and `Window`. These are small diffs (Desktop.cpp +121, Window.cpp +14).
- **CapturePrivacy** (49102adffa): screen capture needs permission, and windows can hide from capture.

## Comparison

| Question | Renku | Renga's plan | Result |
| --- | --- | --- | --- |
| Where windows draw | Their own buffer, when composited | The shared back buffer (F-33: "per-window buffers" not started) | Take Renku's `WindowBuffer`; it is the piece F-33 is missing |
| When the screen is updated | Once per refresh, in the vblank, on its own thread | Immediately per invalidation (FrontCopy) | Take the pacing thread. It is also the core of M-30, and it does not need window buffers (see phase 1) |
| Tearing on panels that read ahead | Page flipping between two pages (#454) | M-30 item 2: flip or vblank-timed copy where the driver can | Same design; port it onto MultiOutput (one pair of pages per head) |
| Copy cost | Window buffer to back buffer: a row `memcpy` per damaged rect. Back buffer to screen: `HWInterface::PresentRegion` | Back buffer to screen: FrontCopy changed-pixel SIMD | Keep FrontCopy as the back-to-screen step, behind `PresentRegion`. With page flipping, the hidden page is a frame behind, so changed-pixel compares need the page's own damage history (Renku keeps "what the page missed"; reuse it) |
| GPU path | None; CPU only | F-47: GPU buffers in overlay bitmaps, a flip queue, direct scanout, composition as the fallback when windows overlap | Compatible. Renku's `_Copy`, `_Blend` and `_Fill` become a backend interface with the CPU backend first; a GPU backend comes after the batch 20 GPU stack. A fullscreen window with no effects on top is unredirected and scanned out directly, as F-47 plans |
| Imported GPU buffers in windows | None | GpuPresent: buffer descriptors over `app_server_send_fd()` | The compositor treats an imported buffer as one more layer; flips go through GpuPresent's queue. This sets one requirement for GpuPresent v2: a buffer can be presented either as a plane or as a texture the compositor samples |
| Memory | One RGBA32 buffer per visible window (a maximised 1080p window is about 8 MB); hidden windows' buffers are freed | No per-window memory | Report it under F-61, and in the Appearance page next to the switch |
| Idle cost | The thread sleeps on a semaphore; no timer when nothing changes | — | Matches F-61 idle rules. Wobble animation schedules frames only while it moves |
| BDirectWindow, BWindowScreen | Direct windows draw through the compositor; the compositor stays off the screen while a BWindowScreen owns it | Unchanged upstream behaviour | Take both |
| Public API | `B_TRANSPARENT_WINDOW` = 0x80000000 and `is_composited_desktop()` in headers/os; `DecorStyle.h` | Add-only ABI | No collision in Renga today, but the top flag bit may be claimed upstream. Use a private call first (`BPrivate::` in headers/private), and add public API only by an architect decision |
| Capture | `get_window_preview()` reads other teams' buffers | CapturePrivacy | Previews go through CapturePrivacy, or are not taken |
| Rotation | In HWInterface, conflicting with MultiOutput and FrontCopy | None | Later, as a rework onto MultiOutput (ledger #440) |

Nothing in Renku's family replaces something Renga does better. The one overlap, FrontCopy against Renku's
plain copy, is kept on Renga's side.

## Recommendation

Port the family in phases. Each phase is one PR with `Architect-Approved: yes`, its own suites and the F-61
gate.

1. **Tear-free drawing without composition (M-30).** Port the pacing thread of #337 and the page flipping
   of #454 onto Renga's existing back buffer, FrontCopy and MultiOutput, without window buffers. Damage is
   collected and copied once per frame: in the vblank where the driver has a retrace semaphore, and timed
   to the mode's refresh where it has none (UEFI GOP). Page flipping is used where the driver can move the
   display. The setting is "Tear-free drawing", default on (M-30); safe mode keeps the plain path.
2. **Window buffers and composition, off by default.** #331, #332, #334, #335, #336, #450, #435 and the
   second commit of #532, built on phase 1's thread. The draw routines sit behind a small backend
   interface, with the CPU backend first. Setting: "Composited desktop" in Appearance, off by default and
   always off in safe mode.
3. **Effects, each with its own switch** in Appearance's reserved places (A-25): shadows and glow, rounded
   corners, see-through while dragging, per-pixel transparency (private API first), glass, wobble and the
   minimise animation. Each effect needs phase 2.
4. **Decorator styles** (#358, #359, d27aa24fe5) once `DecorStyle.h` is decided, since it adds a public
   add-on header.
5. **GPU backend and direct scanout** with GpuPresent v2, after the batch 20 GPU stack (gpu-stack.md step 3).

Rotation (#440) and window previews (#630 and the rest) stay options, as the ledger has them.

## Tests

- **Tearing check (M-30 item 5):** a moving test pattern read back frame by frame on the framebuffer, VESA
  and virtio paths. It must fail on today's code before phase 1 lands.
- **Composition equals direct drawing:** with composition on and every effect off, a screen read-back must
  match the non-composited desktop pixel for pixel for the same scene.
- **Buffer lifetime:** opening, resizing, hiding and closing windows returns their areas (`listarea`), and
  the 512 MB cap fails cleanly.
- **Safe mode:** composition and tear-free drawing are off.
- **F-61 numbers for each PR, before and after:** idle CPU and wakeups, memory (including the window
  buffers), frame time and input latency. Screenshots and numbers go on the relay. These are QEMU Tested;
  a real-machine run is reported separately.

## Open points for the maintainer

1. Phase 1 changes today's default drawing for everyone (M-30 says default on), while the compositor stays
   off. Recommendation: yes, as M-30 asks, with the F-61 numbers showing no regression first.
2. Per-pixel transparency: a private interface first, with `B_TRANSPARENT_WINDOW` in headers/os only by a
   later architect decision. Recommendation: private first.
3. Glass blur and the wobble and lamp animations are the largest effects (~2k lines). Recommendation: take
   them, as M-22 lists them, each behind its own switch and default off.
