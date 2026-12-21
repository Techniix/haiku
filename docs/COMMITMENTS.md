# Renga commitments (relay M-35)

One row per committed item and maintainer idea, with its source, batch, owner, state and evidence. Rules (M-35):
- every status line ends with the rows not moved for 3 days or whose batch has passed;
- at a batch end, an unfinished row is carried into the next batch with a reason in the decisions log, or raised as a Q-; never dropped;
- before a piece starts, look it up here and write a "Prior work checked:" line in its PR;
- the reconciliation below is repeated at every batch end.

States: Not started / In progress / Built / QEMU Tested / Hardware Tested / Done.


Built 2026-12-18 (local), read-only. Handle: Techniix (maintainer).
Sources: relay `answers.md` (M-1 to M-44, A-1 to A-31, addenda) and `questions.md` (Q-1 to Q-25, status entries) at `origin/infra/maintainer-relay` (tip 2026-12-18 20:09 -05:00); `relay/status.md`; roadmap on `origin/ce/main` (`e50608758f`, 2026-12-14) and on the newest unmerged roadmap branches `origin/docs/decisions-m33` (`54f4269ada`) and `origin/batch/21-kasen-compositor` (`949d8ab48d`); `docs/SESSION-HANDOVER.md`; Renguin checklist `docs/design/renguin-completion.md`; import ledgers; GitHub PR lists (Techniix/haiku 224 PRs, RengaPorts 10, nvidia-haiku/Chromium-HaikuOS/OBS-Studio_HaikuOS 0); Quasar `origin/renga` `42b2f25` (`docs/RENGA-REQUESTS.md`, `docs/RENGA-STATUS.md`); renga-builds releases.

Key fact behind most states: **`ce/main` has not moved since 2026-12-14** (`e50608758f`, merge of #149). PRs #150-#224 (75) are all open; none of batch 19, 20 or 21 is merged. So nothing after batch 18 can be "Done". The newest published images are the pre-release `renga-2026.12.14-batch18` (from ce/main) and `renga-2026.12.16-batch19-audio-preview` (ce/main + #150 + #151 + #156 + #158, not from ce/main).

States: Not started / In progress / Built / QEMU Tested / Hardware Tested / Done (merged to ce/main and in a published image, or closed by the maintainer). No row is Hardware Tested: no maintainer hardware report was found for anything after batch 14.
STALE: last moved on or before 2026-12-16 (3 days before 2026-12-19), or batch 19/20 (passed: the roadmap has no batch 19 or 20 completion and work moved on to batch 21). Exception: the batch 20 GPU item and M-36 rows, restarted "now" by M-35/M-36 on 2026-12-19, are not marked STALE for the batch rule. Rows for batches 22-25 are STALE only by the 3-day rule (their last movement is the plan itself).

## Batch 19

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-1 | Full upstream Haiku merge as batch 19's first piece, with A-15 (accepted ABI removals) and A-16 (guard skips upstream-identical files) tool changes | A-14, A-15, A-16 | 19 | Renga | Done (merged, QEMU Tested) | 2026-12-19 | PR #150 open (`batch/19-upstream-merge`); in preview image 2026.12.16-batch19-audio-preview, sweep 1890/1890/1887/2594 on tree 3fecb178 (status 2026-12-16 18:10); merged in group 1 (A-28), see MERGE-LOG |
| C-2 | Upstream merge every batch after 19 | A-14 | 20, 21 | Renga | Not started, STALE | 2026-12-14 | no later upstream-merge branch in `git branch -r` |
| C-3 | F-69 remainder: rest of the ranked native API list (/proc/self/exe, gettid, sysinfo, sysctl subset, header gaps, mmap flags, CLOCK_BOOTTIME ...) | M-5, Q-8, A-8, A-30 | 21, after the GPU steps (A-30) | Renga | Not started | 2026-12-19 | last F-69 commit `36bc962829` ("carry to batch 19"); `git log --all --grep` F-69/sysinfo/gettid finds no implementation after 2026-12-05; roadmap F-69 "Remaining"; A-30: carried into batch 21 after the GPU steps (the GPU item and Kasen took priority under M-35 and M-22) |
| C-4 | Pass removing now-unneeded patches in RengaPorts and partner ports | A-8, Q-8, A-30 | 21, after the GPU steps (A-30) | Renga (partners for their ports) | Not started | 2026-12-19 | no RengaPorts branch or PR for it (RengaPorts PRs #1-#10); no haiku branch; A-30: carried into batch 21 after the GPU steps (the GPU item and Kasen took priority under M-35 and M-22) |
| C-5 | R19 Renguin syscall coverage, LTP subset as the measure | M-2, A-6 | 19 | Renga | Done (merged, QEMU Tested) | 2026-12-19 | PR #151 open; sweep 1886/1886/1883/2590 (status 2026-12-14); merged in group 1 (A-28), see MERGE-LOG |
| C-6 | R19 continued: LTP pieces (EBADF/ESRCH, read/iovec, socket checks, PDEATHSIG, brk, CPU-time timers, errno answers) | M-2 | 19 | Renga | Built, STALE | 2026-12-14 | `origin/batch/20-renguin-ltp` `a023f8412b`, 11 commits on top of #151, **no PR**; worktree wt-r19 has 1 uncommitted tracked file |
| C-7 | Linux audio R10 part 1: Pulse-protocol server on the Media Kit, playback, off switch, labelled Experimental | M-21 | 19 | Renga | Done (merged, QEMU Tested) | 2026-12-19 | PR #156 open; smoke run screenshots relay/files/batch19-linux-audio; pulse identity fix `8189f66ec0` on the branch; in preview image; merged in group 1 (A-28), see MERGE-LOG |
| C-8 | Network stack interface removal/bring-up race (kernel panic found by the preview sweep) | status 2026-12-16 | 19 | Renga | Done (merged, QEMU Tested) | 2026-12-19 | PR #158 open; net_interface_race_test 758/0 (status 2026-12-16 15:10), fix `4764058558`; merged in group 1 (A-28), see MERGE-LOG |
| C-9 | Batch 19 RenkuOS import pieces (a)-(d) | M-9 | 19 | Renga | Done (closed by maintainer: replaced by M-22) | 2026-12-16 | M-22 "This replaces them" |
| C-10 | OBS O-14 (VideoAccelEncoder details) and O-15 (openh264 in the software reference encoder), with F-31 phase 5 | Q-13, A-13 | 19 | Renga | Not started, STALE | 2026-12-14 | only request-table commits `731a1d486f`, `6c3868b4b9`; no code found (git log --all --grep for O-14, O-15, openh264, VideoAccelEncoder) |
| C-11 | fd.h `user_fd_kernel_ioctl()` linkage fix coordinated with Quasar; check upstream after the batch 19 merge | M-11 item 3 | 19 | Renga + Quasar | Not started, STALE | 2026-12-14 | only relay/partner-note commits `6670080b69`, `dbe9cd1b16` |
| C-12 | WoW64 Wine and Proton (R16's Proton part, may move to 19 per A-6) | M-2, A-6, A-29 | 22 (A-29) | Renga | Not started | 2026-12-19 | Wine 10 classic multiarch merged (#146); roadmap line "WoW64 Wine, Proton and the Renguin Manager install button open"; no branch; A-29: the WoW64/Proton part carried into batch 22 |
| C-13 | Batch 19 four-way sweep and image from ce/main | standing batch rule | 19 | Renga | Not started (only a pre-merge preview image), STALE | 2026-12-16 | release renga-2026.12.16-batch19-audio-preview (pre-merge); no batch 19 merge |

## Batch 20

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-14 | Driver choice layer (policy store, Devices and drivers page, boot menu entries, Doctor, ifconfig, crash-twice, history), pieces 1-4 | M-12 item 1, M-13, M-14 | 20 | Renga | QEMU Tested, STALE | 2026-12-16 | PR #155 open; sweep 1988/1988/1985/2710, tree c3d111574f (status 2026-12-16 19:40) |
| C-15 | Driver page fixes: real device names, readable Why column, 100/150/200% | M-15 item 1 | 20 | Renga | QEMU Tested, STALE | 2026-12-16 | `1a8fa0f1d6` on #155; screenshots relay/files/batch20-driver-choice/m15-*.png |
| C-16 | Deferred Linux-audio test suite (paplay via harness device, one app per program, volume/mute, switch off, fallback to silence, no hang) | M-21 item 4, A-30 | 21, after the GPU steps (A-30) | Renga | Not started | 2026-12-19 | listed in roadmap batch plan (docs/decisions-m33 line 77); only `media_pulse_identity_test` exists (`8189f66ec0`); A-30: carried into batch 21 after the GPU steps (the GPU item and Kasen took priority under M-35 and M-22) |
| C-17 | GPU item: DRM render node for Linux programs, Vulkan through Quasar, GpuPresent v2 / zero-copy; interfaces and headers first (status line per step, QUASAR.md catch-up) | A-6, A-8, M-16, M-35 item 1 | 20 (restarted now) | Renga | In progress (steps 1, 2a-2c, 3a, 3b and 3c scanout QEMU Tested) | 2026-12-19 | PR #225 (interfaces, runs 203246 31/0, 203528 42/0); PR #227 (render nodes 2a, run 213136 210/0; 2b sysfs, run 20261218-222931 renguin_test 191/0; 2c device allowlist and its security review, run 20261218-234323 192/0); PR #228 (3a composited GpuSurface, runs 20261219-003707 49/0, 20261219-003921 183/0); PR #229 (3b scanout through virtio-gpu GpuPresent v2, run 20261219-015407 29/0); sweep gpu21 on #229's head 640dc28d4c: 1896/1896, 1895/1896 under --smp 2 (virtio_sound.capture.phase2.record_cycles overruns; passed on retry, run 20261219-035930), 1893/1893 UEFI, 2599/2599 renga-raw; PR #230 (3c scanout per output, runs 20261219-040510 27/0 on --displays 2, 040813 41/0, 040932 127/0; fails on 3b's controller, run 040613); next driver buffers with Quasar, then overlay planes, vblank events and device loss on Quasar hardware |
| C-18 | gpu-stack.md step 2: RenkuOS GPU interface compared; rules for native render nodes | M-9, M-22 item 3 | 20 | Renga | Built (docs), STALE (batch) | 2026-12-18 | PR #212 open; Quasar answered (RENGA-REQUESTS.md 2026-12-18) |
| C-19 | USB on the Devices and drivers page, `drivers use` for USB | M-35 item 2; status 2026-12-16, A-30 | 21, after the GPU steps (A-30) | Renga | Not started | 2026-12-19 | roadmap batch plan line 82 ("batch 20 piece 4 left both out"); A-30: carried into batch 21 after the GPU steps (the GPU item and Kasen took priority under M-35 and M-22) |
| C-20 | Quasar R-7 VRR, R-10 DPMS, R-11 gamma/LUT call in MultiHead.h, R-12 overlay planes, R-15 brightness/HDR/10-bit (Renga side) | Q-13, A-13, A-30 | 21, with GPU step 3 (A-30) | Renga | Not started | 2026-12-19 | Quasar table: "Decided (A-13): batch 20"; Quasar driver halves Built (R-7, R-11, R-15 DDC); no Renga branch; A-30: carried into batch 21 after the GPU steps (the GPU item and Kasen took priority under M-35 and M-22) |
| C-21 | Quasar R-8 Resizable BAR in the PCI bus manager | A-13 | 20 | Renga | Not started, STALE | 2026-12-14 | Quasar table row R-8 |
| C-22 | Quasar R-9 driver shutdown hook | A-13 | 20 | Renga | Not started, STALE | 2026-12-14 | Quasar table row R-9 |
| C-23 | Quasar R-13 GPU monitoring interface, shown in ActivityMonitor | A-13 | 20 | Renga | Not started, STALE | 2026-12-14 | Quasar table row R-13 |
| C-24 | R20 performance baselines; A-17 static unmarked programs claimed from any team | M-2, A-6, A-17 | 20 | Renga | QEMU Tested, STALE | 2026-12-14 | PR #152 open (runs 20261214-055327 old fails); futex/epoll gate waits for hardware |
| C-25 | security_regress_test follow-up to #149 | status 2026-12-14 | 20 | Renga | Built, STALE | 2026-12-14 | PR #153 open |
| C-26 | Fresh trees build again (Alpine pins, flatpak root, audio catalogs) | status 2026-12-16 | 20 | Renga | QEMU Tested, STALE | 2026-12-16 | PR #157 open; renguin 196/0 |
| C-27 | chromium.pins update and chrome.usable_quit wait | #157 note | 20 | Renga | QEMU Tested, STALE (batch) | 2026-12-18 | PR #198 open; 208/0 |
| C-28 | Chromium image 1800 MB for --linux-chromium | status 2026-12-18 | 20 | Renga | QEMU Tested, STALE (batch) | 2026-12-18 | PR #203 open; renga-raw 214/0 |
| C-29 | Partner status rows; merge-time check for stale partner table rows | M-11 items 1-2 | 20 | Renga | Built, STALE | 2026-12-16 | PR #154 open (`batch/20-partner-status`) |
| C-30 | M-27 direction and R-22 in QUASAR.md | M-27, M-28 | 20 | Renga | Built (docs), STALE | 2026-12-17 | PR #168 open; watcher follows open partner-note PRs (status, M-29 addendum) |
| C-31 | Quasar code-complete ("Built") by the end of batch 20; parity with Linux's open stack | M-27 + addendum | 20 | Quasar | In progress, STALE (batch) | 2026-12-18 | RENGA-STATUS.md M-27 checklist: rows 1-6, 8-12 Built; row 7 zero-copy Not started (waits C-17); 2 Blocked (R-5 pinning, F-50), suspend Not started; Quasar `42b2f25` |
| C-32 | Quasar build path without the RTX 5070 (R-22) | M-28 | 20 | Renga | QEMU Tested | 2026-12-17 | Quasar build VM; package quasar-570.133.07-1 built; `infra/buildvm-plain-image` PR #176 open |
| C-33 | One Quasar hardware run on the RTX 5070 (`renga-test.sh run`, futex-basic, OBS push_sync) | M-27 item 3, Quasar Q-M1 | 20 | maintainer | Not started, STALE | 2026-12-16 | Quasar Q-M1 working answer (a) "as soon as convenient"; no report on the relay |

## Batch 20 GPU phase: M-36 (issued 2026-12-19, due with the GPU phase)

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-34 | Pass M-36's Quasar parts on in QUASAR.md "Maintainer direction"; add every item to the commitments table | M-36 | 20 GPU | Renga | Built (docs) | 2026-12-19 | QUASAR.md "Maintainer direction" in PR #225 (1d4445f54c); rows C-34 to C-47 here |
| C-35 | Look and feel: own HVIF icon and artwork, naming "Quasar, graphics driver for NVIDIA GPUs", version/build in About, Devices and drivers, Doctor; release notes | M-36 item 1 | 20 GPU | Quasar (Renga for Devices page/Doctor display) | Not started | 2026-12-19 | no evidence found (searched nvidia-haiku `origin/renga` log and tree) |
| C-36 | Branding rules and the NVIDIA trademark notice in About, installer and package; licences of open modules and GSP firmware shown | M-36 item 1 | 20 GPU | Quasar | Not started | 2026-12-19 | `git grep 'trademarks of NVIDIA'` on `origin/renga`: none |
| C-37 | Quasar Setup 2a: detect supported GPUs by PCI ID, refuse unsupported cards with reason | M-36 2a | 20 GPU | Quasar | Not started | 2026-12-19 | no evidence found |
| C-38 | Quasar Setup 2b: find and clean old Quasar/Nebula/legacy nvidia/non-packaged leftovers, disable via driver choice, backup before removal | M-36 2b | 20 GPU | Quasar (uses Renga C-14) | Not started | 2026-12-19 | no evidence found |
| C-39 | Quasar Setup 2c: install as hpkg through the package kit with a restore point | M-36 2c | 20 GPU | Quasar | Not started | 2026-12-19 | package exists (`tools/make-package.sh`); no Setup app |
| C-40 | Quasar Setup 2d: verify (attach, GSP boot, modes, vulkaninfo, Zink GL, render test, syslog), pass/fail report saved to Doctor | M-36 2d | 20 GPU | Quasar | Not started | 2026-12-19 | `renga-test.sh` exists (M-27 row 4); no Setup verify |
| C-41 | Quasar Setup 2e: automatic rollback through driver choice's switch-verify-revert | M-36 2e | 20 GPU | Quasar (Renga C-14) | Not started | 2026-12-19 | no evidence found |
| C-42 | Quasar Setup 2f: uninstall and repair, no files left (test) | M-36 2f | 20 GPU | Quasar | Not started | 2026-12-19 | no evidence found |
| C-43 | `quasar-setup` install, verify, repair, remove on the command line | M-36 2g | 20 GPU | Quasar | Not started | 2026-12-19 | no evidence found |
| C-44 | Quasar packages published in RengaPorts (signed), updated through Renga Depot | M-36 3a | 20 GPU | Renga | Not started | 2026-12-19 | no RengaPorts branch or recipe for Quasar (RengaPorts branches listed) |
| C-45 | Detection offer "Recommended driver: Quasar for <model>" in Devices and drivers and first boot, with a switch | M-36 3b | 20 GPU | Renga | Not started | 2026-12-19 | no evidence found |
| C-46 | Offline: Quasar packages as an optional local repository on the image; installer "Install recommended drivers"; safe mode keeps framebuffer/VESA | M-36 3c | 20 GPU | Renga | Not started | 2026-12-19 | no evidence found |
| C-47 | build.txt names the Quasar version carried | M-36 3d | 20 GPU | Renga | Not started | 2026-12-19 | no evidence found |
| C-48 | QEMU tests with a stubbed GPU: install, verify, repair, uninstall, leftover cleanup, forced failure rolls back | M-36 item 4 | 20 GPU | Quasar (Renga harness support) | Not started | 2026-12-19 | no evidence found |
| C-49 | Setup's hardware verification added to the RTX 5070 test plan | M-36 item 4, M-27 | 20 GPU | Quasar, then maintainer | Not started | 2026-12-19 | no evidence found |
| C-50 | Quasar R-24: a Control Panel page and search entries registered by an add-on package (for Graphics preferences) | Quasar RENGA-REQUESTS 2026-12-18 | 20 GPU (needed by M-36) | Renga | Not started (proposed, P2) | 2026-12-18 | Quasar table row R-24 |

## Batch 21

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-51 | Retire "Lumina"; desktop named Kasen (one define), credits | M-15 items 2-3, A-18 | 21 | Renga | QEMU Tested, STALE | 2026-12-16 | PR #159 open; partial 210/0 |
| C-52 | Desktop performance gate (desktop_perf, renga-perf-compare) and desktop-imports ledger | M-15 item 4 | 21 | Renga | QEMU Tested, STALE | 2026-12-16 | PR #160 open; first numbers idle CPU 0.94% (status 2026-12-16 20:45) |
| C-53 | Gate baseline C: per-PR vs base plus stock-Haiku idle comparison; per-batch drift history | A-19 | 21 | Renga | In progress (stock build profile missing), STALE | 2026-12-16 | #160 `--mode stock/drift/--history`; "stock check ... not reported as passed" (status 2026-12-16 23:55) |
| C-54 | Control Panel audit: inventory, three reviews (incl. looks and ease of use), decisions | M-15 item 5, M-19 item 1 | 21 | Renga | Built (docs), STALE | 2026-12-16 | PR #161 open; screenshots relay/files/control-panel-audit |
| C-55 | Control Panel audit pieces 1-12 (revert countdown, search, sidebar, reflow, tree, buttons, legacy, startup, displays, new pages, piece 11 pages, icons/dark theme) | M-15 item 5 | 21 | Renga | QEMU Tested | 2026-12-18 | PRs #162-#175, #180-#188, #190-#193, #196 (all open); sweep batch21-cp2 default/smp2/UEFI 1887/1887/1882, renga-raw fixed by `c74db1e386` (status 2026-12-18 10:10) |
| C-56 | Legacy settings: Deskbar "Legacy settings" items open the legacy apps with --legacy | M-15 5c, Q-19, A-21 | 21 | Renga | QEMU Tested | 2026-12-17 | PRs #170, #178 open |
| C-57 | No switch for remembering the Control Panel window frame | A-20 | 21 | Renga | QEMU Tested | 2026-12-17 | PR #166 open |
| C-58 | Dual-head settings stay in Screen; Displays shows a button only with that driver interface | Q-21, A-23 | 21 | Renga | QEMU Tested | 2026-12-17 | PR #172 open |
| C-59 | displays_multi_test harness fixes (first-login phase, no pass without Deskbar) and Deskbar started when missing | Q-22, A-24 | 21 | Renga | QEMU Tested | 2026-12-18 | PR #179 (run 20261217-032543 baseline), PR #223 (28/0) open |
| C-60 | Built-in pages Appearance (with reserved Kasen slots), Desktop background, Screen saver, Locale, Sounds | Q-23, A-25 items 1, 3 | 21 | Renga | QEMU Tested | 2026-12-18 | PRs #188, #190-#193, #196 open; run 20261217-160231 210/0 |
| C-61 | Gamepads page built in together with bluetooth_hid / F-42 import | A-25 item 2 | 21 | Renga | Not started | 2026-12-17 | plan line `534c4f4d2f`; bluetooth_hid landed in #218 but no page commit |
| C-62 | Kasen desktop phase 1 (A-30 name; M-17's "Kasen phase 1"): snapping and tiling, title bars, overview, find window, profiles | M-15 item 4, M-17, A-18, A-30 | 21 | Renga | Not started, STALE | 2026-12-19 | only the ranked list in desktop-imports.md (`b9b9539e2d`); no app_server snapping commit (git log --all --grep for snap zones, Stack & Tile, S1-S8) |
| C-63 | Snapping/tiling expansion on F-25: S1-S8 automated, Stack & Tile notified of snap moves, Deskbar 150 ms polling removed, per-output snap zones, pointer clamp, settings in Control Panel pages | M-24 | 21 | Renga | Not started, STALE | 2026-12-16 | desktop-imports.md "Base" section and rows F1-F6 (`b9b9539e2d`); no implementation |
| C-64 | Kasen compositor design (Renku compositor family vs F-33/F-47/GpuPresent v2), Q-K1..Q-K3 working answers | M-22 item 2 | 21 | Renga | Built (docs) | 2026-12-18 | PR #213 open |
| C-65 | Kasen compositor phase 1: tear-free drawing on the back buffer, paced once per frame, switch, safe mode plain; virtio retrace semaphore | M-30 items 1, 3, 4 | 21 | Renga | QEMU Tested | 2026-12-18 | PR #214 open; app_server+largefont 171/0, CP 51/0, virtio 28/0 |
| C-66 | Page flipping / vblank-timed copies on real drivers (Renku #454 onto MultiOutput) | M-30 item 2 | 21 | Renga | Not started (needs hardware) | 2026-12-18 | status 2026-12-18 ("waits for real hardware") |
| C-67 | Tearing test: harness check plus a small hardware test app (moving bar) | M-30 item 5 | 21 | Renga | In progress (harness retrace check in #214; app not started) | 2026-12-18 | `front_copy.tearfree_retrace`; working answer "I write it later in the batch" |
| C-68 | Kasen compositor phase 2: window buffers and composition, off by default; first phase-3 effects behind switches | M-22 item 2 | 21 | Renga | QEMU Tested | 2026-12-19 | PR #224 open; composited 104/0, two displays 39/0 |
| C-69 | Kasen phase 3 rest: glass, wobble, minimise animation, each its own switch (Q-K3) | M-22 item 2 | 21 | Renga | Not started | 2026-12-18 | PR #213 plan |
| C-70 | Kasen phase 4: decorator styles once DecorStyle.h is decided | M-22 item 2 | 21 | Renga | Not started | 2026-12-18 | PR #213 plan |
| C-71 | Kasen phase 5: GPU composition backend with GpuPresent v2 | M-22 item 2, M-35 item 1 | 21 (after C-17) | Renga | Not started | 2026-12-18 | PR #213 plan; depends on C-17 |
| C-72 | F-38 multi-monitor and HiDPI (Control Panel scaling depends on it) | M-17 | 21 | Renga | Not started, STALE | 2026-12-15 | no F-38 commit after the plan (`813be0aeb2`); Displays multi-output work only in CP pieces |
| C-73 | F-61 responsiveness gate numbers on every desktop PR | M-15 item 4, A-19 | 21 | Renga | In progress | 2026-12-18 | gate in #160; #214 states F-61 numbers |
| C-74 | M-22 a stability imports: BFS #981/#553, spawn/abort #829/#671/#1082, fork #695, malloc #1034/#697 (A-27 whole), UDP #1039/#1081, TCP #1041 correctness, tty #1078, kernel rows #563/#343/#1095/#972, env lock #673, BFS keys #715, TCP #146; #912 already in | M-22 1a, A-27 | 21 | Renga | QEMU Tested | 2026-12-18 | PRs #199-#201, #204-#208, #215-#217 open; runs in questions.md status entries (e.g. 100200, 104609, 120551, 123100) |
| C-75 | #1041's two TCP tuning commits | M-22 1a | 21 | Renga | Not started (wait for a throughput check) | 2026-12-18 | status 2026-12-18 17:10 |
| C-76 | Intel CPU microcode, packaged separately | M-22 1a | 21 | Renga | QEMU Tested (hand-built package) | 2026-12-18 | RengaPorts PR #10 open; HaikuPorter build not done |
| C-77 | M-22 b native Bluetooth fixes, key stores, bluetooth_hid into Renga's gamepad path | M-22 1b, M-23 | 21 | Renga | QEMU Tested | 2026-12-18 | PR #218 open; bluetooth suite 130154 51/0 |
| C-78 | Bluetooth HID host in the Bluetooth server (nothing feeds bluetooth_hid yet) | status 2026-12-18 18:25 | 21 | Renga | Not started | 2026-12-18 | "the server's HID host still does not exist" |
| C-79 | M-22 c laptop input (InterTouch, PTP, Elan, ThinkPad keys) with Control Panel switches | M-22 1c | 21 | Renga | QEMU Tested (drivers need hardware) | 2026-12-18 | PR #210 open; 107/0, 42/0 |
| C-80 | ThinkPad mic-mute LED | M-22 1c | 21 | Renga | Not started | 2026-12-18 | status 2026-12-18 19:20 ("still to do") |
| C-81 | M-22 d audio imports (hda, media_server, mixer, multi_audio, usb_audio) | M-22 1d | 21 | Renga | QEMU Tested | 2026-12-18 | PR #219 open; 20261218-151914 592/0 |
| C-82 | M-22 d USB imports (hub, EHCI/OHCI, isochronous, usb_hid, input bounds) | M-22 1d | 21 | Renga | QEMU Tested | 2026-12-18 | PR #220 open; 154329, 154445, 154602 |
| C-83 | M-22 e package kit autoremove and hold in pkgman and Renga Depot | M-22 1e | 21 | Renga | QEMU Tested | 2026-12-18 | PR #211 open; pkg_autoremove 25/0 |
| C-84 | Second-card audio checks judged in the guest (played_buffers query) | Q-20, A-22, Q-24, A-26 | 21 | Renga | QEMU Tested | 2026-12-18 | PR #209 open; media 20261218-094424 |
| C-85 | EFI loader divide by zero without HPET (VirtualBox); kernel refuses invalid HPET period; `--no-hpet`; name it in next build.txt | M-32 | 21 | Renga | QEMU Tested | 2026-12-18 | PR #194 open; gate renga-gate-m32-efi-hpet; maintainer VirtualBox recheck pending |
| C-86 | VitruvianOS as design reference (ledger row, F-26 line) | M-33 | 21 | Renga | Built (docs) | 2026-12-18 | PRs #197, #202 open |
| C-87 | Guard refuses the override for pushes to ce/main and master | M-34 item 3 | 21 | Renga | QEMU Tested (selftest) | 2026-12-18 | PR #222 open; selftest main-needs-merge |
| C-88 | Harness: a program that fails without printing a check fails the run | status 2026-12-18 | 21 | Renga | QEMU Tested (selftest) | 2026-12-18 | PR #221 open |
| C-89 | Harness `--network` option | status 2026-12-17 | 21 | Renga | Built | 2026-12-17 | PR #189 open |
| C-90 | Decisions-log rows A-19 to M-33 (stacked docs branches) | M-10 item 6 | 21 | Renga | Built (unmerged) | 2026-12-18 | PRs #177, #184, #195, #202 open |
| C-91 | Batch 21 four-way sweep and image | standing batch rule | 21 | Renga | In progress (partial sweep on the CP stack only) | 2026-12-18 | batch21-cp2 (status 2026-12-18 10:10) |

## Batch 22

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-92 | F-26 LinuxKPI redesign: one shared module, driver database | M-17, roadmap F-26 | 22 | Renga | Not started, STALE | 2026-12-15 | plan line (docs/decisions-m33 line 82) |
| C-93 | Track FreeBSD LinuxKPI and 802.11 each batch; record differences in F-26 | M-12 items 2a, 2d | 22 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-94 | iwlwifi, rtw88, rtw89 from FreeBSD | M-12 2b | 22 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-95 | DRM bridge on FreeBSD drm-kmod, compared with Renku radeon_hd; study VitruvianOS KMS backend | M-12 2c, M-33 | 22 or later | Renga | Not started, STALE | 2026-12-15 | F-26 line (#197) |
| C-96 | mwx(4) as the optional second MT7921/7922 driver under driver choice | M-9 rule 3, M-12, M-13 | 22 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-97 | Wi-Fi data-path asymmetry (19 vs 110 Mb/s) and MT7922 hardware checklist | A-4 item 5, M-17 | 22 | Renga, then maintainer | Not started, STALE | 2026-12-15 | plan only |
| C-98 | F-36 USB, including USB rows on Devices and drivers and `drivers use` for USB (see C-19) | M-17, M-35 | 22 | Renga | Not started, STALE | 2026-12-15 | plan line 82 |
| C-99 | Bluetooth through LinuxKPI (F-70): btusb, btmtk first, then btintel/btrtl/btbcm; HID, A2DP/HFP into the Media Kit | M-17, M-18 item 2 | 22 | Renga | Not started, STALE | 2026-12-15 | F-70 entry (`813be0aeb2`) |
| C-100 | Bluetooth Control Panel page built in with F-70 | A-25 item 2 | 22 | Renga | Not started | 2026-12-17 | plan line `534c4f4d2f` |
| C-101 | Driver choice hardware check: MT7922 switched mt7921e to mwx and back | M-13 item 9 | 22 | maintainer | Not started, STALE | 2026-12-15 | needs C-96 |

## Batch 23

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-102 | R10 rest: capture behind the permission prompt, PipeWire protocol, patchbay | M-21 item 4, A-11 (1) | 23 | Renga | Not started, STALE | 2026-12-15 | plan line 83 |
| C-103 | D-Bus session bus and portals (F-43 phase D) | M-17 | 23 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-104 | Renguin Manager polish (R18), including A-12's one-click Wine install with size shown | M-2, A-12, M-17, A-29 | 23 | Renga | Not started, STALE | 2026-12-19 | renguin-completion R18 "report and root choice open"; roadmap line 908 "install button open"; A-29: A-12's one-click Wine install carried into batch 22 (rest of R18 stays 23) |
| C-105 | Remaining COVERAGE.md calls | M-17 | 23 | Renga | Not started, STALE | 2026-12-15 | R19 row "242 implemented, 7 stubbed, 101 missing" (ce/main) |
| C-106 | F-52 rest: renameat2, O_TMPFILE, statx, prctl for native programs, POSIX AIO | M-17 | 23 | Renga | Not started, STALE | 2026-12-15 | plan only |

## Batch 24

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-107 | F-37 power management and suspend/resume, with Quasar R-9's suspend part | M-17, A-13 | 24 | Renga (+Quasar) | Not started, STALE | 2026-12-15 | plan only; Quasar "Suspend/resume hooks: Not started" |
| C-108 | F-30 periodic NTP | M-17 | 24 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-109 | F-48 | M-17 | 24 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-110 | F-50 game mode (Quasar R-4 hook) | M-17 | 24 | Renga | Not started, STALE | 2026-12-15 | plan only; Quasar "Game mode hook: Blocked" |
| C-111 | F-22 rest: graphical animated boot menu with icons, remember-last, boot next device, GPT on BIOS | M-18 item 5 | 24 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-112 | F-67 Test Station and a real-hardware test campaign (checklist per image) | M-17 item 2 | 24 | Renga, maintainer | Not started, STALE | 2026-12-15 | plan only |

## Batch 25

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-113 | F-24 partition manager in full (Disk Utility/GParted hybrid DriveSetup, Write image, file systems, resize/move, SMART, Storage page, CLI; libbe crash on oversized tables; triple review; disk-image tests only) | M-19 item 2, M-20 | 25 | Renga | Not started, STALE | 2026-12-15 | plan line 85 |
| C-114 | System-updates audit end to end (install, update keeping settings/packages, restore point, rollback, failed-update recovery), triple review, fixes; A-7's "B later" | M-18 item 4, A-7 | 25 | Renga | Not started, STALE | 2026-12-15 | plan line 85 |
| C-115 | F-23 installer work on the shared engine | M-19, M-17 | 25 | Renga | Not started, STALE | 2026-12-15 | plan only |
| C-116 | Translation catalog pass for strings since F-17 | M-17 item 2 | 25 | Renga | Not started, STALE | 2026-12-15 | plan only |

## Standing / unscheduled

| ID | Item | Source | Batch | Owner | State | Last moved | Evidence |
|---|---|---|---|---|---|---|---|
| C-117 | Commitments table at the top of the roadmap, one row per committed item | M-35 item 2 | now | Renga | In progress (this harvest; no roadmap commit yet) | 2026-12-19 | no commit (`git log --all --grep Commitments`) |
| C-118 | Every status line ends with stale/passed rows; batch-end carry or Q-, never dropped | M-35 item 3 | standing | Renga | Not started | 2026-12-19 | no status line yet |
| C-119 | Commitments before new requests; say so when a request pushes one back | M-35 item 4 | standing | Renga | Not started | 2026-12-19 | rule only |
| C-120 | "Prior work checked:" line in every PR body | M-35 addendum c | standing | Renga | Not started | 2026-12-19 | PR #224 body has none (issued after it) |
| C-121 | Reconciliation and table summary at every batch end | M-35 addendum d | standing | Renga | Not started | 2026-12-19 | first run is this job |
| C-122 | Weekly cross-check of the table against the relay | M-35 addendum e | standing | maintainer (cloud) | Not started | 2026-12-19 | rule only |
| C-123 | Durable records: every A/M entry a decisions-log row the same batch | M-10 item 6 | standing | Renga | In progress: A-26, A-27, M-34, M-35, M-36 have no row on any roadmap branch | 2026-12-18 | grep of 10.3 on docs/decisions-m33 and batch/21-kasen-compositor |
| C-124 | Hand-over "continue from here" kept current after every merged piece | M-10 item 6 | standing | Renga | Not started for batches 19-21 (no section; file unchanged since 2026-12-13 on every branch), STALE | 2026-12-13 | `docs/SESSION-HANDOVER.md` last commit `d92055e5b1` on all branches |
| C-125 | renga-guard port-visible gate: warning first, then failure | M-10 item 5 | standing | Renga | In progress (warning only), STALE | 2026-12-13 | `da414f81c6` (merged via #147) |
| C-126 | RenkuOS rescan as the first piece of every batch | M-9 rule 8 | 19, 20, 21 | Renga | Not started since the first scan, STALE | 2026-12-14 | "Last Renku commit scanned 25d5ad3271 (2026-12-14)" on every branch |
| C-127 | Import ledger take/port/upstream/option rows outside M-22's list (419 Renku PRs with a batch-19 group a-d) | M-9, M-22, A-29 | none | Renga / maintainer | Not planned (A-29: kept in the ledger, revisited at each RenkuOS rescan) | 2026-12-19 | ledger parse: 519 rows, 460 PRs; 41 covered by M-22 or status entries |
| C-128 | R11 V4L2 webcams for Linux programs | M-2, A-6, A-29 | 22 (A-29) | Renga | Not started | 2026-12-19 | renguin-completion.md R11 "Not started"; absent from the batch 21-25 plan; A-29: carried into batch 22 |
| C-129 | R15 Steam client launching a game; QEMU bootstrap check, hardware check | M-2, A-11 (3), A-29 | 22 (A-29) | Renga | Not started | 2026-12-19 | R15 row "64-bit SDL game started outside a client (batch 14)"; absent from plan; A-29: carried into batch 22 |
| C-130 | R17 native feel (file panel portal, tray, notifications, live themes, badge on tab) | M-2, A-29 | 22 (A-29) | Renga | In progress (partly) | 2026-12-19 | R17 row "Partly"; rest unscheduled; A-29: carried into batch 22 |
| C-131 | Linux Chromium sandbox on by default (R6) and Chromium usable in a window | A-4 item 4, A-5, M-2 | 17 | Renga, maintainer HW | QEMU Tested (batch 17), Hardware test pending | 2026-12-05 | renguin-completion R6; image 2026.12.05-batch17 |
| C-132 | XWayland native, started on demand | A-11 (2) | 18 | Renga | Done | 2026-12-08 | #132, #134, #142 merged; image batch18. Not recorded: renguin-completion R12 still "Not started" |
| C-133 | Wine optional, tested through the extra-package path | A-12, Q-12 | 18 | Renga | Done (Manager button open, see C-104) | 2026-12-14 | #146 merged, image batch18 |
| C-134 | Native futex() and robust mutexes; R-3 landed | R16, M-11 item 1 | 18 | Renga | Done | 2026-12-14 | #144 merged `08402b1570`, image batch18 |
| C-135 | Package integrity and boundary guard (pkgman, Depot, HaikuPorter cannot replace Renga packages) | M-3, M-4 | 17 | Renga | Done | 2026-12-05 | #75, #78, #97 merged; RengaPorts #4, #5, #6 merged; image batch17 |
| C-136 | Reuse-first and licence rules; THIRD-PARTY-IMPORTS | M-6 | standing | Renga | Done (rule recorded) | 2026-11-29 | #80 merged |
| C-137 | Licence items: xdg-decoration and MIT server-decoration, mt76 label, own rtprio.h, XInput note | A-9, A-10 | 17 | Renga | Done | 2026-12-03 | #83, #85 merged; image batch17 |
| C-138 | M-10 partner coordination: catch-ups, request tables, rules, gpu-stack.md, READY | M-10 | 18 | Renga | Done | 2026-12-14 | #147 merged |
| C-139 | First RenkuOS scan and ledger | M-9 | 18 | Renga | Done | 2026-12-14 | #148 merged |
| C-140 | December security fixes from upstream and RenkuOS | A-14 | 18 | Renga | Done | 2026-12-14 | #149 merged |
| C-141 | Keep-alive (renga and quasar), idle rule, start-sessions.sh, auto mode, watcher | M-8, M-25, M-26, M-29, M-31 | standing | Renga | Done (scripts, outside the tree) | 2026-12-17 | status 2026-12-17 01:45, 02:40, 11:40, 16:35 |
| C-142 | Windows logon task and `defaultMode: auto` in ~/.claude/settings.json | M-26 items 1, 3 | standing | maintainer | Not started / no evidence found | 2026-12-17 | steps posted (status 2026-12-17 02:40) |
| C-143 | Chromium native port: camera through a Media Kit back end; device enumeration through Haiku APIs in PORTING.md | Q-13 item 4, A-13 | none | Renga | Not started | 2026-12-14 | request tables only |
| C-144 | Quasar R-21 futex on a device-mapped shared page | Quasar request 2026-12-14 | none | Renga | Not started (proposed, no answer) | 2026-12-14 | Quasar table R-21 |
| C-145 | Quasar R-23 HDMI/DP audio: GPU HDA function, NVIDIA codecs in hda | Quasar request 2026-12-17 | none | Renga | Not started (proposed, no answer) | 2026-12-17 | Quasar table R-23 |
| C-146 | Quasar R-25 pkgman uninstall that keeps dependencies for one call | Quasar request 2026-12-18 | 21 (with #211) | Renga | Not started (proposed) | 2026-12-18 | Quasar table R-25 |
| C-147 | Quasar R-2 scanout/window buffer export, R-5 long-term page pinning (blocks VK_EXT_external_memory_host) | Quasar requests | GPU stage, no batch | Renga | Not started | 2026-12-14 | Quasar table R-2, R-5 |
| C-148 | Later option: automated tests on the real RTX 5070 (passthrough or bare metal) | M-16 | not scheduled | maintainer | Not started (idea) | 2026-12-15 | M-16 last sentence |
| C-149 | Accessibility and disk encryption | M-17, M-18 items 1, 3 | known gaps | maintainer | Done (closed: recorded as known gaps, not scheduled) | 2026-12-15 | plan "Known gaps" |
| C-150 | After batch 25: F-33 rest, F-40, F-55, F-62, F-64, F-65, F-54, F-53, F-56, F-44, F-46, F-68 | M-17 | after 25 | Renga | Not started, STALE | 2026-12-15 | plan line "After batch 25" |
| C-151 | Upstream report candidates (section 10.2 bugs, fd.h linkage, EFI HPET divide) | M-9 rule 9, M-11, M-32 | none | maintainer | Not started (his own reports) | 2026-12-18 | roadmap 10.2; status 2026-12-17 23:30 |
| C-152 | Hardware test lists owed to the maintainer (batch 14 list, Wi-Fi A-4, Chromium sandbox, gamepads, laptop input, Bluetooth radio, microcode, HPET in VirtualBox) | A-2, A-4, M-7, M-9 rule 7 | standing | maintainer | Not started (no hardware report found after batch 14) | 2026-12-18 | status.md lists; no maintainer report in answers.md |
| C-153 | Merge the batch 19-21 backlog into ce/main myself, stack order, four-way sweep per group, merge log, revert not rewrite | A-28 | 21 | Renga | In progress | 2026-12-19 | Group 1 merged (#150 #151 #156 #158) and #231; group 2 merged 2026-12-19 (23 PRs, sweep merge-group2c four ways, ce/main tree 0f7c649bb5 = swept tree); next: the branches that conflict with ce/main (merge ce/main in, test, merge), #226 last; docs/MERGE-LOG.md |
| C-154 | Next image after the backlog is merged and swept (build.txt lists contents, HPET fix and Linux audio included) | A-28 item 5 | 21 | Renga | Not started | 2026-12-19 | waits C-153 |
| C-155 | Sandbox device classes: recommended defaults (gamepads, sound, graphics on; cameras, video capture off), per-application overrides (Default/Allow/Deny per class) in the Renguin Manager and its Control Panel page, ask on first use for off-by-default classes (Allow once / Always / Don't allow, via the permission prompt and CapturePrivacy, switch to turn prompting off), "Reset to recommended", CLI equivalent, tests and screenshots | A-31 (Q-29) | 21, after the carried items (A-30) | Renga | Not started | 2026-12-19 | relay A-31; the Manager's per-class switches exist (global defaults) |
| C-156 | Quasar hardware test kit for the batch 19 preview image (installer package, one report script, C:\Quasar\kit\ with README, reports read from C:\Quasar\reports\) | M-37 | now (high priority) | Quasar (Renga helps on request) | Passed to Quasar | 2026-12-19 | QUASAR.md "Maintainer direction" M-37 on #230's branch (77b8f091e1), noted in quasar:0 by the watcher 10:39 |
| C-157 | Installer and DriveSetup readable on real hardware: windows resizable and sized for the screen, columns sized to content (name, file system, size, free, mount point), readable file system names, sizes in human units, tooltips, pending-changes box sized to content; tests at 100/150/200% and large fonts with several disks; screenshots | M-38 item 1 (hardware, his PC, batch 19 preview) | soon (21) | Renga | Not started | 2026-12-19 | photos relay/files/hardware-2026-12-19/drivesetup-*.jpg |
| C-158 | Real-disk Apply flow and dual-boot safety (high priority, data safety): never show the engine's --allow-real-disks message; summary of what is erased, typed confirmation, table backup, then write; other systems detected and their partitions protected (unlock with a warning), the shared EFI partition never formatted, install alongside by default; plain-language messages; tests on disk images like his layout | M-38 addendum | soon (21), high priority | Renga | Not started | 2026-12-19 | photo drivesetup-apply-refused-photo.jpg |
| C-159 | Double review of the installer flow and its DriveSetup now (correctness and data safety; ease of use and looks), findings fixed with tests; the full triple review later with F-23/F-24 in batch 25 (M-20) | M-38 items 2-3 | 21 (double), 25 (triple) | Renga | Not started | 2026-12-19 | |
| C-160 | Desktop and icon-view windows: new icons never land on existing ones (Tracker pose placement); harness test with N files and several icon sizes; upstream Trac checked (the maintainer files himself) | M-39 (hardware, also stock Haiku) | 21 (Kasen desktop work, after the current pieces) | Renga | Not started | 2026-12-19 | |
| C-161 | Permission prompts (session_bus_prompt, CapturePrivacy) open on top and cannot fall behind; Deskbar lists an app whose only window is a prompt and brings it forward; test | M-40 (hardware: Linux Chromium's secret-service prompt worked) | 21/22, low priority | Renga | Not started | 2026-12-19 | photos session-bus-prompt-photo.jpg, deskbar-no-windows-photo.jpg |
| C-162 | mt7921e kernel panic "illegal usage of GetUnchecked" in the "/dev/net/mt7921e/0 consumer" thread under heavy traffic, software-crypto receive path; fix with a high-rate RX test; check driver choice's fallback | M-41 item 1 and addendum 2 (hardware) | now, high priority | Renga | Fix merged (QEMU Tested); hardware confirmation pending | 2026-12-19 | Merged 395bbedddd (PR #231): socket_acquire() 0->1 race (the GetUnchecked KDL, exposed by upstream 42849aa102 via #150; not reproduced in QEMU) and a socket_aborted()/socket_connected() double removal (found by the new test, old code KDL 5/5 at smp 2/4, fixed passes smp 1/2/4); sweep fix-net-socket passed four ways; photo kdl-mt7921e-photo.jpg (no stack trace); his logs relay/files/hardware-2026-12-19/renga-hwcheck-20261219-1249.*; C:\Renga\reports\ not readable from WSL yet |
| C-163 | Linux programs' popup menus without ghost borders on the plain desktop (popup alpha honoured, or no shadow margins reserved, consistently for Chromium/Ozone, GTK, Qt); tests with screenshots | M-41 item 2 (must fix) | 21 | Renga | Not started | 2026-12-19 | photo linux-menu-ghost-border-photo.jpg |
| C-164 | Linux Chromium on software rendering: record as the GPU item's baseline; quick check of raster threads on 12 CPU threads | M-41 item 3 | 21 | Renga | Not started | 2026-12-19 | hardware observation |
| C-165 | Renga's report drop folder C:\Renga\reports\: read at each hourly check, record as hardware results, move processed files to done/ | M-41 item 4 | standing | Renga | In progress (WSL gets "Permission denied" on the folder; asked the maintainer) | 2026-12-19 | |
| C-166 | renga-hwcheck.sh folded into Renga as a maintained tool (tools/renga/hwcheck or Renga Doctor), output format kept, lkpictl drivers/wifi-stats/diagnose/report, extended per batch; the `file` command in the base image | M-41 item 5, M-42 notes, M-44 item 3 | 21 | Renga | Not started | 2026-12-19 | relay/files/hardware-2026-12-19/renga-hwcheck-20261219-1249.txt |
| C-167 | Wi-Fi on the MT7922: associated as 802.11n(g) on 2.4 GHz to a Wi-Fi 6/7 router (band and standard selection); "Card does the encryption" made it faster (his words), consider it the default once C-162 is understood | M-41 addendum, M-42 notes | 21 | Renga | Not started | 2026-12-19 | hwcheck report |
| C-168 | Real-hardware basics from the hwcheck: the kept KDL crash report not found in the next boot's syslog; time zone and RTC mode asked by the installer or first boot (clock labelled GMT showing EST); syslog floods (wlan_control several times a second, linuxkpi softirq run lines) quiet unless verbose | M-42 notes, M-44 item 4 | 21 | Renga | Not started | 2026-12-19 | hwcheck logs |
| C-169 | Quasar's first hardware results: Setup verification PASS on the RTX 5070 (Hardware Tested); vk-external-share resets the machine (2 of 2), a second reset elsewhere; kit fixes (executable bits, per-step sync and markers, skip list, --only, kernel log mirror) | M-42 and addenda 1-8 | now | Quasar | Passed to Quasar | 2026-12-19 | QUASAR.md "Maintainer direction" M-42 on #230's branch (8dbafdb2b6); reports copied to C:\Quasar\reports\ |
| C-170 | Wi-Fi "Store this configuration" does not stick: written? read before the device is up? a slow first join reported as a wrong password; expected: joins at boot, retries quietly, asks only after a real authentication failure; upstream Trac checked | M-43 (hardware) | 21, with C-162 | Renga | Not started | 2026-12-19 | photo wifi-store-configuration-photo.jpg |
| C-171 | glibc Linux programs out of the box under Renguin (a glibc runtime beside Alpine, chosen by the program's interpreter, gcompat at least); a clear terminal message and exit 127 instead of a bare "Killed", a Tracker alert too; raw block devices for Linux programs only with a consent prompt | M-44 and addendum (hardware: his EncoreOS Media Creator) | 21/22 (decide with M-22/M-23 rules) | Renga | Not started | 2026-12-19 | screenshots renguin-*.png |
| C-172 | Live wallpapers for Kasen, after frame-rust's ideas: evaluate its parser/scene/render crates on Renga (lavapipe, NVK with Quasar), then design; off by default, own GUI switch, pauses when covered, fullscreen or on battery; budgets as acceptance tests (under 100 MB RAM in total for a typical scene, no measurable GPU/CPU when covered or paused, cold-load time) on the RTX 5070 and on lavapipe; no Wallpaper Engine or Workshop content without a separate decision | M-46 and addendum | unscheduled (after Kasen compositor phase 2) | Renga, Quasar for GPU | Planned | 2026-12-20 | relay M-46 |
| C-173 | WSL stopped at 07:01 EST on 2026-12-20 (both sessions gone): find the cause and make the sessions self-healing | M-47 | 21 | Renga | Done (cause found; watchdog task live) | 2026-12-20 | relay status 2026-12-20 17:45 UTC; Windows task "Renga session watchdog"; ~/renga/session-watchdog.sh |
| C-174 | Disk space: free it now, cleanup after each merge group, image and sweep, a free-space floor before big jobs, free space in each status | M-48 | 21 | Renga | In progress: 85 GB freed in WSL and ~/renga/disk-guard.sh live; harness PR to drop raw captures (sdl-out.raw, audio.wav, cetarget.img) from passing runs still to do | 2026-12-20 | relay status 2026-12-20 17:45 UTC |
| C-175 | Give the freed WSL space back to Windows: one-time compaction of ext4.vhdx (186.6 GB for 132 GB used) and sparse mode from then on; needs WSL stopped, so the maintainer runs it when both sessions are idle | M-48 item 4 | 21 | Maintainer, steps from Renga | Waiting for the maintainer | 2026-12-20 | steps in relay status 2026-12-20 17:45 UTC |

# Reconciliation (2026-12-19)


Checked 2026-12-18 (local) after `git fetch origin` in ~/renga/wt-pulse/haiku. 242 remote refs, 212 local branches, 46 worktrees of Techniix/haiku; 5 worktrees of RengaPorts; ~/quasar/nvidia-haiku (branch `renga`, `42b2f25`, clean, level with origin). PRs: Techniix/haiku 224 (149 merged, 75 open, 0 closed unmerged), RengaPorts 10 (9 merged, 1 open), nvidia-haiku, Chromium-HaikuOS, OBS-Studio_HaikuOS 0. Row numbers (C-n) refer to table.md.

Top-level finding: `origin/ce/main` is at `e50608758f` (2026-12-14). Every PR from #150 to #224 is open, many stacked 10-20 deep (Control Panel chain #167 to #196; import chain #199 to #217; docs chain #154, #177, #184, #195, #202). Nothing after batch 18 is merged or in an image built from ce/main.

## Branches with no PR

- `origin/batch/20-renguin-ltp` (`a023f8412b`, 2026-12-14): 11 commits on top of #151 (LTP pieces: EBADF/ESRCH, read/iovec, socket checks, PDEATHSIG, brk, CPU-time timers, errno answers), plus 1 uncommitted tracked file in worktree wt-r19. Resolution: finish (commit the known-failures file, sweep, open a PR stacked on #151); row C-6.
- `origin/wip/batch12-depot-renguinscale` (2026-11-21, "WIP ... unfinished, untested", 1 commit, not in ce/main). Display scale and Depot part 1 landed as PR #6 (`d05e49ecda`). Resolution: clean up (superseded).
- `origin/batch/12-depot-renguinscale`, `origin/batch/13-chrome-window`, `origin/batch/13-installer-destination`, `origin/wip/x87-old-kernel`: every commit is patch-equivalent to one in ce/main (`git cherry`). Resolution: clean up.
- `origin/batch/14-appimage` ("WIP appimage diagnostics", 1 commit, not in ce/main) and `origin/wip/appimage-diagnostics` (merged). AppImage landed in batch 14. Resolution: clean up.
- `origin/wip/flatpak-step1` (2026-11-27, 5 WIP commits, "not compiled, not tested"). Flatpak landed as R5 in batch 17 (renguin-completion R5 QEMU Tested). Resolution: clean up (superseded).
- `origin/wip/r13a-old-kernel-probes`, `origin/wip/r1a-oldcode-check` (2026-11-29, review evidence, "not for merging"). Resolution: clean up.
- `origin/infra/maintainer-relay`: transport branch, no PR by design. No action.
- RengaPorts `origin/eglantine` (2026-11-09, no PR). Resolution: raise as Q- (keep or delete; Eglantine is Quasar's Vulkan work, M-27 row 8).
- Local only, never pushed: `fix/renguin-recvmsg-fds` (`e63af083a6`, 2026-12-08, renguin test commit) plus 2 uncommitted tracked files in wt-r4 (`renguin/ia32.cpp`, `renguin/net.cpp`). Related fixes landed (#137, #140). Resolution: raise as Q- or finish (check whether the uncommitted ia32/net changes are still needed), else clean up.
- Local only: `wip/r12b-backup`, `wip/r12b-backup-2` (2026-12-06/07; R12b WIP). R12b merged as #134. Resolution: clean up.
- Local only: `batch/21-gpu-interfaces` (worktree wt-pulse) at `3dc3b33490`, the head of #212; no new commits. It is the start of the GPU item (C-17). Resolution: finish (it becomes the GPU interfaces PR).
- Local only: `test/batch19-audio-preview` (the preview image's merge tree), `local/crash-capture-do-not-push`, `local/usable-trace-do-not-push`, `relay-k`, `batch/18-integration`, `prb-r3`, `fix/x87-initial-cw-work`, `fix/linux-deskbar-entries`, `batch/17-ia32-compat-work`: contained in ce/main or in another origin branch, or private test trees. Resolution: clean up when convenient.

## PRs with no row

- None among the 75 open PRs: #150-#224 all map to rows (C-1, C-5, C-7, C-8, C-14, C-18, C-24 to C-30, C-32, C-51 to C-60, C-64, C-65, C-68, C-74, C-77, C-79, C-81 to C-90). RengaPorts #10 maps to C-76.
- Merged PRs #1-#149 (Techniix/haiku) and RengaPorts #1-#9 belong to batches 12-18 and their images; they are covered by the batch history in the roadmap and hand-over, not by single rows, except where a maintainer item depends on them (C-132 to C-140).

## Started and abandoned

- R11 V4L2 webcams, R15 Steam client, R16's WoW64/Proton part, R17 native feel (rest): planned for batch 18 by M-2/A-6 (agent U's list in the hand-over: "R10, R11, R17, R15, R18"), not done there, and absent from the batch 19-25 plan. Evidence: renguin-completion.md on ce/main (R11 "Not started", R15 "64-bit SDL game ... (batch 14)", R17 "Partly"); roadmap line 908 "WoW64 Wine, Proton and the Renguin Manager install button open". Resolution: raise as Q- for the maintainer (schedule in batch 23 or drop explicitly); rows C-12, C-128 to C-130.
- F-69 remainder (C-3) and the patch-removal pass (C-4): batch 19 work that never started; batch 19 was taken over by audio, upstream merge, R19 and driver choice. Resolution: carry into a named batch with a reason in the decisions log, or raise as Q-.
- OBS O-14/O-15 (C-10), scheduled for batch 19 by A-13: no work found. Resolution: carry with a reason or raise as Q-.
- Renku rescan at the start of each batch (C-126): not done since 2026-12-14 (batches 19, 20, 21 started without it). Resolution: finish (rescan from `25d5ad3271`).
- Upstream merge cadence (C-2): no merge after #150. Resolution: finish in the batch 21 end or raise.
- `batch/20-renguin-ltp` (C-6) idle since 2026-12-14 with an uncommitted file: started, not abandoned on purpose. Resolution: finish.
- `fix/renguin-recvmsg-fds` with uncommitted changes (2026-12-08). Resolution: see above.
- Orphan commit in worktree wt-sec-old (detached `8335e5513e`, security_regress_test, on no branch); the same change landed as `f457258eec`. Resolution: clean up.
- Directory ~/renga/wt-chromepins exists but is empty (not a registered worktree); RengaPorts has a prunable worktree at a deleted /tmp path. Resolution: clean up.

## Finished but not recorded

- XWayland R12/R12b merged (#132, #134, #142; image 2026.12.14-batch18) but renguin-completion.md on ce/main still says R12 "Not started"; R10 also "Not started" though part 1 is QEMU Tested on #156. Resolution: record (update the checklist).
- Roadmap header "Last updated: 2026-12-13" and no batch 18 status paragraph (batch 18 merged and imaged 2026-12-14) on any branch. Resolution: record.
- `docs/SESSION-HANDOVER.md` unchanged since `d92055e5b1` (2026-12-13) on every branch: no "Batch 19/20/21: continue from here" although M-10 item 6 asks for it after every merged piece; the current state lives only in relay status lines. Resolution: record.
- Decisions-log rows missing on every roadmap branch for A-26, A-27, M-34, M-35, M-36 (C-123). Resolution: record.
- Kasen phase numbering: PR #213/#214 call tear-free drawing "Kasen phase 1", but M-17's "Kasen phase 1" is snapping/tiling, title bars, overview, find window, profiles (C-62), which has not started. A reader can take phase 1 as done. Resolution: record (rename to "compositor phase 1" or list both scopes).
- Quasar finished items that Renga's tables don't reflect: R-11 driver side and R-15 DDC/CI brightness Built (2026-12-17), retrace semaphore for the tear-free pacer (note 2026-12-18), MultiHead mode lists per output (`96b23ed`). Resolution: record in QUASAR.md's request table.
- Batch 21 pushes: the relay status says all 8 waiting branches are pushed with PRs #215-#222 (verified: all present on origin). No action.

## Possible duplicates

- PR #179 (`batch/21-multi-test-fixes`, A-24: "no pass without a Deskbar", 2026-12-17) and PR #223 (`harness/multi-test-deskbar`: "start the Deskbar when the image has none", 2026-12-18). Both handle the missing Deskbar in displays_multi_test; #223 was found again as "known failure ... I'll look at it next". Resolution: merge into row C-59 (check that #223 builds on #179 rather than redoing it).
- PR #155's Devices and drivers page (`DriversPage.cpp`, columns grow with the font, `1a8fa0f1d6`) and PR #166 ("Devices columns from the font", ControlPanel.cpp, independent of #155). Two separate column-sizing changes for device lists, on two pages. Resolution: merge into row C-55/C-15 (check that there is one Devices page after both land).
- "Kasen phase 1": the same name for two scopes (see above). Resolution: record.
- `batch/21-gpu-interfaces` (local) and `docs/gpu-renku-compare` (#212): same commit; not a duplicate yet. Resolution: none.
- Renku #1034 malloc: `1b28b1f309` is Renku's original on `renku/main`, `27c163f865` the cherry-pick on #205. Not a duplicate.
- `batch/20-renguin-ltp` is a continuation of #151, not a duplicate.

## Worktrees with uncommitted changes

- ~/renga/wt-r19/haiku (`batch/20-renguin-ltp`): 1 tracked file modified, 0 untracked. Resolution: finish (C-6).
- ~/renga/wt-r4.FFCaY4/haiku (`fix/renguin-recvmsg-fds`, local only): 2 tracked files modified, 0 untracked. Resolution: raise as Q- or clean up.
- All other 44 haiku worktrees and the 4 live RengaPorts worktrees: 0 tracked changes, 0 untracked non-generated files.

## Merged branches with a worktree still present (cleanup candidates)

- haiku: r1c.8A44j6 (`batch/17-seccomp-tsync`, #84), wt-b15.JNyZ (`batch/15-mesa-a`, #53), wt-b16status.PWS4 (`batch/16-status`, #73), wt-buildvm-ports (`infra/buildvm-ports-sync`, #74), wt-m10 (`batch/18-m10-records`, #147), wt-m4 (`batch/17-package-boundary-design`, #78), wt-pins.En0Q (`batch/17-ffmpeg6-pin`, #90), wt-pkgint.lPqo (`batch/17-package-integrity`, #75), wt-prc.Qidbxc (`infra/harness-hygiene`, #105), wt-r13dyn.2oNr (`batch/18-ia32-aslr`, #138), wt-r13tls.to1n (`batch/18-ia32-tls`, #133), wt-r14.GE5T (`batch/18-native-futex`, #144), wt-r6.aDUacJ (`batch/18-ia32-abi`, #131), wt-r7.T39jiu (`fix/ptrace-followups`, #106), wt-r8.FfLM7u (`fix/unix-dgram-free`, #100), wt-rld.zaSZ (`fix/rld-fini-order`, #51), wt-secmodel.otXH (`batch/17-security-model`, #71), wt-syslog.8e454d (`infra/guest-syslog`, #107), wt-usbunplug.69w8 (`fix/media-usb-unplug`, #70), wt-userns.VEzvNW (`batch/17-userns`, #86), wt-wifi.XRFU/{ampdu-rx,band,counters,hwccmp} (#67, #66, #69, #68), wt-wine.gP7i (`batch/18-wine-i386`, #146); ~/renga/haiku detached at `c5368a04de` (in ce/main); wt-sec-old (orphan, see above). Resolution: clean up.
- RengaPorts: wt-update-repo-guards (#4), wt-update-repo-remove (#5), wt-xwl.w86s9V (`xwayland`, #9); prunable /tmp worktree (`infra/renga-package-marker`, #6). Resolution: clean up.

## Ideas found with no clear state

- Q-K1, Q-K2, Q-K3 (Kasen compositor: default-on tear-free, private transparency call first, take glass/wobble/minimise): working answers only, no maintainer answer and no Q- number on the relay questions list (they sit inside a status entry). Resolution: raise as Q- properly.
- Import ledger: 519 rows (460 Renku PRs) marked take/port/upstream/option with a batch-19 group a-d; 41 PRs are covered by M-22's list or the status entries. M-22 replaced groups a-d with its own list, so about 419 PRs (the 73 "option" rows included, such as mwx) have no batch now. Some "upstream" rows may arrive with #150. Resolution: raise as Q- (confirm they are dropped, or schedule a second pass) and record per row.
- Quasar requests with no Renga answer: R-21 (futex on device-mapped page), R-23 (HDMI/DP audio), R-24 (add-on Control Panel page; needed for M-36), R-25 (pkgman uninstall keeping deps). Resolution: answer in QUASAR.md within the batch (M-10 3b); rows C-50, C-144 to C-146.
- Quasar notes 2026-12-18: the Displays page greys mode menus for non-primary outputs though `MultiHead.h` `mode_count/get_mode_list` exist; the brightness slider sends every move (DDC/CI is slow). Resolution: record as rows under C-72 (F-38) or the Control Panel stack.
- virtual_camera node never marks itself a physical input, so it can never be the default video input (status 2026-12-18 20:55). No fix found. Resolution: record a row and finish.
- usb_webcam still caps isochronous packets at `& 0x7ff` (CamDevice.cpp) (status 2026-12-18 21:55). Resolution: record a row.
- Control Panel colour lint not wired into the gates (status 2026-12-18 05:00, waits for a protected change). Resolution: raise as Q- or record.
- Intermittent checks seen once and not filed: `chrome.usable_window_size`, `thread_stack.bad_pointer_logged`, `snap.s4_stock_x20`, `media.input_record`. Resolution: record (watch list in the batch summary).
- M-10 item 5's guard gate is still warning-only (C-125). Resolution: finish.
- Batch 11 open list in the hand-over (large-font audit of every window, Linux Chromium zygote and GPU process, window initial size, several inputs at once, AppImage through the roster, Open with copy flaky, Chrome 10 of 10, system bus socket in the Linux root): no current state found for most of these. Resolution: raise as Q- or merge into rows (C-130, batch 23).
- M-16 later option (automated tests on the RTX 5070) and M-17's hardware campaign: no row besides C-112/C-148. Resolution: record.
- Maintainer actions without an acknowledgement: Windows logon task and `defaultMode: auto` (M-26), Quasar Q-M2 (SSH/serial for the OBS freeze), Q-M4 (ModesetTool), VirtualBox recheck of the M-32 fix. Resolution: list in the next status line as waiting on the maintainer.
