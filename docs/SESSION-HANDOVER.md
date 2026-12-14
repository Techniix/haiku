# Renga coordination: session hand-over

This file lets a new coordinating session continue the work exactly as before. The roadmap (`RENGA_MASTER_ROADMAP.md`) is the authoritative plan: its newest "Work order" paragraph near the top says what comes next. This file holds the working method and the standing rules. Read both before doing anything.

## Repositories and paths

- Renga: `Techniix/haiku`, branch `ce/main`. `master` stays identical to upstream Haiku; never touch it or upstream tags.
- Builds: `Techniix/renga-builds`. Each image goes on a branch `build/<YYYY.MM.DD>-<name>` with `parts/<iso>.partNNN` (`split -b 95M -d -a 3`), `<iso>.sha256` and `build.txt`, whose first line must be `iso: <iso>` (for example `iso: renga-2026.11.21-batch11-anyboot.iso`; the Publish workflow fails with "build.txt names no iso" without it; builds from 2026.11.15 to batch 10 lacked it and were fixed by the coordinator). Cut each build branch from current renga-builds main (its `tools/join.sh`). The maintainer publishes it with Actions → "Publish build" and the build name.
- Partner ports read notes that Renga writes: `docs/partners/OBS.md`, `docs/partners/QUASAR.md` (NVIDIA driver, `Techniix/nvidia-haiku` branch `renga`), `docs/partners/CHROMIUM.md` (`Techniix/Chromium-HaikuOS` branch `renga`). Their requests are in each port's `RENGA-REQUESTS.md`. When an entry lands, tell the maintainer so he can point that session at it.
- Harness: `3rdparty/ce/harness/ce-gates.sh`, `ce-test.py`, documented in `3rdparty/ce/README.md`. Port-visible interfaces: `3rdparty/ce/PORTING.md`. Image build: `3rdparty/ce/build/build-handover-image renga-anyboot`, from a clean tree.

## How the work runs

- The coordinating session plans, answers the maintainer, records his decisions in the roadmap, writes partner notes, and runs **one helper agent at a time** for implementation batches. Each helper gets a complete, self-contained brief: the roadmap sections to read, the scope, the rules below, and a report format.
- **Local execution (2026-11-21):** builds, tests, gates, images and the Git workflow now run on the maintainer's PC as described in [docs/HYBRID-WORKFLOW.md](HYBRID-WORKFLOW.md) (scripts in `tools/renga/`, summaries with `renga-summary`; no watchdog, no restarts). The cloud-era procedure (server restarts, the watchdog, `/home/claude` paths, disk pruning, starting in a fresh cloud workspace) is kept verbatim in [docs/history/handover-batches.md](history/handover-batches.md#cloud-era-procedure-historical).
- The maintainer is on a phone: short, plain replies that lead with the answer, and no message on routine check-ins. Report image deliveries with name, sha256, the Publish step and a hardware test list.

## Standing rules (maintainer's)

- Commits: explicit paths only (`git commit -- <paths>`, `git add -- <new files>`), never `-A`/`-a`; very detailed messages ending with the two trailer lines `Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` and `Claude-Session: <session URL>`; push with `git push -q origin HEAD:ce/main`; never force-push.
- Upstream Haiku does not accept AI-assisted work, so everything stays in the fork. Upstream tickets are written by the maintainer in his own words.
- Add-only ABI. Every user-facing feature gets a GUI and an on/off setting with sensible defaults ("Advanced customization, easy to find"). Lean by design; responsiveness first. "Polish while in there". Every Renga program gets its own HVIF icon in the Renga style.
- Testing (maintainer, 2026-11-14): per piece, build and run only that piece's own suites as a partial run (`ce-test.py --only …`, about 5-10 minutes), then commit; kernel or boot-path changes also get one quick default-profile boot run; the full four-way sweep (default, `--smp 2`, `--firmware uefi`, `--profile renga-raw`) once per batch before an image. Known-flaky checks are retried once (`KNOWN_FLAKY` in `ce-gates.sh`, each with a reason). Every fix gets a regression test shown failing on the old code where practical. QEMU results are never presented as hardware results. Failed tests are never dropped silently.
- Docs are professional and never mention personal matters. Roadmap and partner-note entries are short (a line or two); commit messages carry the detail.
- Usage is limited: prefer fewer, larger helper briefs; keep check-ins short.
- Reuse before writing (maintainer, 2026-11-29, M-6): adapt existing open-source code (FreeBSD incl. Linuxulator, OpenBSD/NetBSD, illumos, musl, epoll-shim, libinotify-kqueue, Linux, Haiku ports) before writing any API, subsystem, driver or tool from scratch; state in the design note or PR what was reused (repository, commit, path) and why, or why nothing fit. Kernel and system libraries stay MIT-compatible: MIT/BSD/ISC preferred, CDDL file by file, GPL only in separate modules where already allowed, never in the MIT core or headers. Keep original headers, add a notice, list each import in `docs/THIRD-PARTY-IMPORTS.md`; if the licence is unclear, ask in `relay/questions.md` first.
- Work autonomously (M-7): a decision goes to the relay's `questions.md` with options, a recommendation and a default; the recommendation is the working answer, and the session moves on and comes back when the answer arrives.
- RenkuOS imports (M-9, 2026-12-13): nine rules in the roadmap's section 1.2 (compare first, never replace a Renga component wholesale, alternatives coexist behind a switch, no regressions, `cherry-pick -x` and `THIRD-PARTY-IMPORTS.md`, A-3 for protected paths, hardware list, the ledger `docs/design/renku-imports.md` rescanned first in every batch, nothing posted to Renku's or Haiku's trackers).
- Partners (M-10, 2026-12-13): partners check `PORTING.md`, the register and their note first; a missing Renga interface is a request, never a workaround (a temporary one only with the maintainer's agreement, naming the request); Renga does not re-implement what a partner owns. A port-visible interface change also changes `PORTING.md` and adds a dated entry to the affected partner notes, and keeps their request status tables current.
- Durable records (M-10): the relay is transport, not the record. Every A-n and M-n becomes a decisions-log row in the batch it arrives (standing ones also a section 1.2 rule and a line here); "continue from here" below is updated after every merged piece. Before designing anything, search `PORTING.md`, the register, `docs/design` and `THIRD-PARTY-IMPORTS.md` and say in the brief what was found.

## Working with the maintainer

- He decides direction; the session proposes options with a recommendation, then records his decision (with date) in the roadmap's decision log before acting. Details he leaves "at your discretion" are decided and stated in one line.
- When he brings ideas, review them honestly, expand where useful, say what not to take and why, then place them in the work order and confirm where.
- His test hardware: an AMD desktop with an RTX 5070 (Quasar), a MediaTek MT7922 Wi-Fi card (mt7921e via LinuxKPI), a mesh Wi-Fi network, USB audio, many gamepads (8BitDo Ultimate 2C, Switch Pro, Xbox, DualSense, generic), and a Windows install he boots from Renga's boot menu.
- Usage is limited until the plan ends in early December; time-boxed priorities are in the newest work order.
- Earlier conversations can be searched (past-chat search) if a detail is missing; the roadmap and partner notes take precedence.

## Where things stand

See the roadmap's newest work-order paragraph and the dated decision log. At the time of writing (2026-11-13, 20:10 ET): images `2026.11.13-gamepads` and `2026.11.13-devel-vulkan` are delivered (the maintainer publishes them). Open from that batch: publishing Renga's packages (needs the system packages' vendor set to "Techniix", queued) and GitHub Pages on RengaPorts' `packages` branch (the maintainer's step); FFmpeg with Vulkan is a RengaPorts recipe (`07b61ff`) that the maintainer builds with HaikuPorter on a Renga machine; vulkan_loader is not yet in the image. Next, per the newest work order: the pointer and packaging fix, then Renguin (F-27), then the GPU stage. No helper is running at hand-over; start one for the pointer fix, then one for Renguin.

## Agreed batch plan (2026-11-15)

Each batch: per-piece own suites, one four-way sweep, one ISO. GPU parts go last in a batch, and the ISO ships without them if they aren't ready.

1. Current batch, trimmed for usage: SDL3 gamepads, the pointer at 1000 Hz, Renguin fixes, R-7/R-8, the node crash, the FreeBSD Wi-Fi sync with the idr fix; short Chromium readiness checks.
2. Linux Chrome under Renguin; the GPU stage for Quasar.
3. Gamepad configurator polish; Chromium phase D; audio routing; GPU leftovers with a Screen → Displays panel (arrangement, per-display mode/scale/rotation, VRR/HDR where supported, colour profile, Wayland switch, workspaces, GPU info; built as a Control Panel page).
4. Multi-monitor in app_server (accelerant multi-head interface, QUASAR.md entry); boot loader A with automatic restore points before every update; DriveSetup "Write image" fix; KDL USB keyboard input; Renguin leftovers (Renguin Manager, /proc stat and readdir, netlink notifications); icon pass; test health; streaming last.
5. Control Panel F-28 with search; LinuxKPI completion with Bluetooth and a Devices & Drivers page; first-boot welcome; Linux apps native, and Windows apps native through WINE; HaikuDepot showing every source, including Alpine apk; hardware report tool. No game library.
6. Lumina, with:
   - customizable snap layouts: any rows × columns, a zone editor, spanning, modifier-drag to show the grid, per-display and per-workspace layouts, gaps, zone shortcuts, snap assist, saved arrangements, per-app rules;
   - visible workspaces: a Deskbar switcher with "+" and previews, an overview, per-workspace name, wallpaper and layout, saved sets, "Move to workspace" in the tab menu, a mention in the first-boot welcome.
7. README redo.

## Agreed batch plan, continued (maintainer, 2026-11-20)

7. Lumina (snap layouts, visible workspaces; S1-S8 first), the default display driver (native mode, changed-region copies), software OpenGL without the extra copy, the README redo, batch 5/6 carry-overs; last, current Mesa in RengaPorts and virtio-gpu 3D.
8. `F-57` WebKit pulled forward: WebPositive quick fixes and speed pass; a time-boxed HaikuWebKit cross-compile on the Linux host (fallback: RengaPorts recipe and patches the maintainer builds); WebKit's own HTML5 sound fix; MSE rebase after the Chromium phases unless the cross-compile goes well.
9. Finishing half-done work: multi-process Linux Chrome, the rest of audio routing, the rest of the gamepad configurator, the Wi-Fi data path if `wifi-stats` numbers arrive.
10. Installer wizard `F-23`, partition manager `F-24`, graphical themed boot menu `F-22`.

Later: bundled apps `F-44`, Secure Boot `F-53`, NVIDIA-hardware GPU features `F-47`/`F-35`.

## Batch order (maintainer, 2026-11-20, 15:29 ET; replaces items 9-10 above)

8. `F-57` WebKit (this batch), then batch 7 carry-overs as time allows.
9. Tracker and Deskbar: `F-60` review of both first, then `F-66` Tracker and `F-41` Deskbar, every feature switchable; start-button designs shown to the maintainer before implementing.
10. Renguin (`F-27`): multi-process Linux Chrome; Linux-programs integration (Open with, Renguin badge, AppImage, Flatpak); the rest of the Renguin Manager; syscall coverage per `COVERAGE.md`; vDSO and shared futexes; gamepad evdev and webcam V4L2 bridges; matching GTK/Qt themes; Linux home and xattr mapping; Wine/Proton under Renguin; the harness ladder.
11. The rest of audio routing, the rest of the gamepad configurator, the Wi-Fi data path once `lkpictl wifi-stats` numbers arrive.
12. Installer wizard `F-23`, partition manager `F-24`, graphical themed boot menu `F-22`, and Renga Depot (maintainer, 2026-11-21: HaikuDepot renamed and refaced, stock-compatible, one catalogue over every source with badges and a choose-source menu, richer app pages, Update all with scheduled updates and restore points, repository manager, developer side, pkgman multi-source search, every feature switchable; held off: curated front page, signed sources; roadmap decisions log).

Later: `F-44`, `F-53`, `F-47`/`F-35`.

13. (maintainer, 2026-11-26) Chrome, Linux apps and Steam groundwork under Renguin; no Wine: harness memory/resume/watchdog first, the Switcher for Linux programs, the Renguin memory bug and Linux Chromium, Flatpak with a GUI and multilib for Steam, start button option C (Renga button by default), the two timing/quality checks; then F-24 GUI, F-23, F-22, Renga Depot, F-66/F-41, F-44 (roadmap decisions log).

## Batches 2-10: continue from here (finished)

Moved verbatim to [docs/history/handover-batches.md](history/handover-batches.md); the newest two batches stay below.


## Batch 11: continue from here

Batch 11 (2026-11-21) is finished. Commits: Renga Depot decision (`f3b1ae0c`), build.txt rule (`ea40ff10`), harness health (`21f149ec`), audio routing (`35ce7b3b`), gamepad configurator (`6a76247d`), Renguin Open with / posix_spawn / dual-stack / HiDPI (`de1f4da4`), Welcome paragraphs sized from the font (`f67c662d`), usb_hid hidraw policy for the 8BitDo keyboard receiver (`982546cc`), Wayland resize/maximize/scale 1.0 (`238208d5`), Renguin normal user / hard links as copies / mincore / Chromium flags / Linux fault log (`fba02669`), Control Panel menu widths and audio pages read when shown (`1a1c7679`), the harness counting a Linux program's logged fault as handled (`e8c601bd`), roadmap and partner notes. Mapping a file beyond its end for Linux programs was tried and reverted (VMCache commitment panic).

- **Sweep** (`ce-gates.sh batch11 "" "--smp 2" "--firmware uefi" "--profile renga-raw"`, tree `e8c601bd`): default 1382, --smp 2 1382, --firmware uefi 1378 checks, all pass; renga-raw 1905 checks, 3 failed: `linux_apps.open_with`, `linux_apps.appimage` (open Renguin items), `sound_audio.default_output_back` (audio timing); selftest has its known clean-tree failure. Result directories 20261121-143211, -145449, -150652, -151935 (large captures and disk images removed).
- **Image:** `2026.11.21-batch11` on renga-builds (`fecda26`), `renga-2026.11.21-batch11-anyboot.iso`, Renga `e8c601bd` (hrev60381+427), sha256 `0d836c226dcb6eeb8d5d8c4f59fa1f314bf4dd2d0937d7e828d1531ecefad4bd`; publish with Actions → "Publish build" → `2026.11.21-batch11`.
- **Batch 12** gets the Renguin display-scale setting the maintainer asked for at the end of batch 11 (not started).

Open, queued by the coordinator in batch 11 and not done: the large-font UI audit of every Renga window with a harness mode (Control Panel sidebar width, resizable window, minimum size; only the Windows page menus done); Linux Chromium zygote and separate GPU process (flags work around it); the initial-size mismatch of Linux Chromium's window (needs a hardware retest with the scale fix); several inputs at once (no buffers reach the mixer); AppImage through the roster; Open with copy flaky; ptrace, sysfs/udev, V4L2, Debian/Arch roots, Renguin badge on window tab/list; Chrome 10 of 10; system bus socket in the Linux root.

## Batch 18: continue from here

**Local session, 2026-12-13.** Batch 18 (Renguin features, A-6, A-11): agent K (kernel and Renguin module: R13b-e, R14, R16, R19, R20) and agent U (userland: R12, R10, R11, R17, R15, R18). Decisions: roadmap 10.3 (2026-12-05 to 2026-12-13).

- **Merged:** #128-#143, #145: R13b PR 1-5 (#129-#131, #133, #136, #138), R12 and R12b Xwayland (#132, #134, #142), R14 multiarch Debian root (#139), AF_UNIX credential and fd fixes (#137, #140), R16 PR 1-2 (#141, #143), the XWM stall fix (#145).
- **Open:** #144 (R16 PR 3: native `futex()`, robust mutexes, kernel futex core; review fixes pushed 2026-12-13, waiting for the architect), #146 (R16 PR 4: Debian's i386 Wine in harness images, renga-raw 201/0).
- **Next, K:** this M-10 records PR; then the first RenkuOS scan (M-9: `docs/design/renku-imports.md`, no code, the last piece before the sweep); then R19, R20 (or batch 19 per A-6).
- **Next, U:** R10 (native PipeWire, A-11), R11, R17, R15, R18 (with the Wine install in the Renguin Manager, A-12).
- **Batch end:** the four-way sweep (`renga-gate batch18`), then the image.

## Batch 17: continue from here

**Local session, 2026-12-05.** Batch 17 (Renguin foundations, A-6) is done; QEMU Tested unless marked. Status lines: roadmap "Batch 17 status"; decisions: roadmap 10.3 (2026-11-29 to 2026-12-05).

- **Sweep** (gate `batch17`, tree key `49d4073e3d818279`, `ce/main` `4ff4f4dd32`, the merge of #127, 2026-12-05): selftest passed; default 1773/1773 (20261205-014740), `--smp 2` 1773/1773 (-020041), `--firmware uefi` 1770/1770 (-021302), renga-raw 2453/2453 (-022642); no known-flaky retries.
- **Image:** `2026.12.05-batch17`, Renga `4ff4f4dd32`, branch `build/2026.12.05-batch17` on renga-builds, published as a pre-release by the "Publish build" workflow.
- **Merged:** #71-#127 (#73 is the batch 16 hand-over): security model (#71), R13a (#72), M-3/M-4 packages (#74, #75, #78, #81, #87, #88, #90, #91, #93-#95, #97), FPU state (#77, #82), R1 (#76, #79, #84), Wayland decorations (#85), R2 (#86), R3 (#89, #92), R4 (#96, #98), R8/R9 (#99, #119), scratch window (#101, #102), R7 (#103, #106), R5 (#108, #116), R6 (#109-#113), private per-user `XDG_RUNTIME_DIR` (#121), fixes and harness (#100, #104, #105, #107, #114, #115, #117, #118, #120, #122, #124-#127).

Hardware tests to ask of the maintainer:
- Linux Chromium for a day of browsing, video, downloads, and `chrome://sandbox` showing both layers.
- A real Flathub app installed and run sandboxed from the Renguin Manager's Flatpak tab.
- R8: a USB pad in a Debian SDL2 game (start, hot-plug, removal); `/sys/class/input` and `bus/usb` entries; a USB audio `card<N>` and its "add" uevent.
- Not needed on hardware: gdb and strace (R7).

Open follow-ups (from `~/renga/notes/batch17-followups.md`):
- **Kernel and FPU:** a debugger's FPU write at a first-entry stop is lost (`CLEAR_FPU_STATE` ignores `frame->fpu`); the kernel runs under the program's MXCSR (no kernel SSE arithmetic may rely on masked exceptions); NMI and #MC have no IST stack; `#GP` as SIGBUS for Linux programs goes to R13b.
- **Renguin, seccomp and namespaces:** ELF core files for confined teams (base: FreeBSD `linux_elf.c`); libseccomp bpf-sim tests need bash in the root; no stress test races TSYNC against exec; `renguin_team::lock` held across `brk` and `_user_sigaction`; R2 leftovers (0-byte map write returns 0, not EPERM; memfd created named then unlinked; `/proc` directory placeholder in `/boot/system/cache/tmp`; user-namespace limit shared by all host-uid-0 teams); R3 lows (sibling namespaces not summed in limits, ramfs rename overshoot of one entry, root/cwd matched by vnode only, NO_XDEV deviation row, flags after a remount to rw, pre-unshare descriptors); R4 (thread exit walks every namespace, 8 KB tables per namespace, pidfd_getfd dumpable check, thread-ID wrap reuse, unreachable lazy numbering); R5 (abstract names with a namespace tag not refused on connect, user-dirs lines over 1024 bytes, key names for "other" marks); #108 EROFS vs EPERM on a locked remount; #119 kernel-credential view should follow the namespace map (kcred case under a normal-user map); Linux roots installed by users lack `/run/udev/control`; R8 minors (unlocked `sUSBInitialScan`, `register_driver` retry, more than 64 USB devices, queue and teardown tests); per-syscall pointer-position table and the scratch window placement (#102); `/proc` per-team budget floor; #110 and #111 suggestions (Seccomp lines and `chrome.sandbox_sigsys`; the `Seccomp: -1` case is done in #126).
- **Native F-69 carried to batch 19 (A-8; batch 18 is R10-R20):** shared `/proc`, `statfs`/`getmntent`, `openat2`, the `prctl` subset.
- **Wayland and session:** `WaylandEnv::Wait()` releases the looper during `wl_client_destroy` (possible use-after-free); libwayland double free when a client goes away (runs 20261204-124810, -141715); #121 follow-ups (refuse a group- or world-writable runtime dir, warn on grants of its ancestors, check parents by descriptor, say why the session bus refused).
- **Packages (M-3, M-4):** OpenCE strict marker date 2027-01-15 needs a partner note; buildvm-ports should quarantine unmarked packages with a RengaPorts name; M-4 PR 2 `counts_for_rule3` for foreign updates; no harness test for KeepPendingPackagesInactive and the Replace-anyway check; the build VM gets the batch 17 image, then the HaikuPorter refusal check.
- **Harness:** the runner's bash crash in `dispose_word` (#115's supervisor and #117's registers wait for the next one); `/tmp` temp-dir leak in `ce-test.py`; guest syslog for boot-service failures and for programs that print FAIL but exit 0; "Renga PR checks" CI has not run since about #93; stale wayland-protocols files (`linux-dmabuf-v1`, `tablet-v2`, `xdg-toplevel-icon-v1`).
- **Watch in the sweep (not on `KNOWN_FLAKY`):** audio intermittents (host load from the build VM; run the sweep with the VM idle), `libc-mountns` beneath (reopen #104 if it recurs), `media_drift.estimate`; `media_usb.unplug_fallback` may come off `KNOWN_FLAKY`.

Batch 18 plan (R10-R20, A-8; draft in `~/renga/notes/batch18-plan.md`, open choices in relay Q-11 with the recommendations as working answers):
- Sizes (sessions): R10 L, R11 M, R12 M, R13b-e XL, R14 M, R15 L (mostly hardware), R16 L, R17 L, R18 M, R19 L, R20 M; about 36-55 in all.
- Dependencies: R13 → R14 → R16 (Wine); R12 → R16 window test, R17 for X11 programs, R15; R10, R12, R14 → R15; R17 → R18 (last); R19 → R20.
- Two implementation agents on separate files:
  - K (kernel and Renguin module, protected): R13b-e → R14 → R16 (`futex_waitv`, `modify_ldt`, native `futex()` and robust mutexes) → R19 → R20.
  - U (servers, ports, apps): R12 → R10 → R11 → R17 → R15 → R18.
- Shared files: R11's kernel side in a new `v4l2.cpp` with one hook line K reviews; one block per item in `renguin_test.cpp`; U owns the Renguin Manager, K the security model and `COVERAGE.md`.
- R13 also brings `#GP` as SIGSEGV (`SI_KERNEL`) with libc-ia32's expectations, and `personality()` reporting `PER_LINUX`.
- Highest security review: R13 (entry, seccomp arch for i386, LDT); then the R17 FileChooser portal, the R10/R11 capture prompts and R12's X11 isolation.
- Fallback: if the batch runs long, R16's Proton part, R19 and R20 move to batch 19 (completion plan).

Upstream-report candidates (the maintainer writes them in his own words):
- multi_audio clock leap when an output stops or restarts (#70).
- AMD CSTAR kernel crash, and the sigreturn kernel-CS hole (#72).
- Native sigreturn crashes from a bad RIP or a bad FPU area (#72).
- x87 control word in signal frames (#77).
- FPU control words reset at signal delivery, at sigreturn, and on every system call on AVX-512 CPUs (#82).
- EntryCache torn read: `open()`/`stat()` of a name being renamed in can fail with `B_ERROR` on SMP (#104).
- A debugger's FPU write at a first-entry stop is lost (not fixed in Renga yet).

## Batch 16: continue from here

**Local session, 2026-11-29.** Batch 16 is done (order: maintainer A-4). QEMU Tested unless marked.

- **Image:** `2026.11.29-batch16` on renga-builds, Renga `0bddb0e7`.
- **Sweep** (tree `0bddb0e7`): default 1517, `--smp 2` 1517, `--firmware uefi` 1514 (no `--stall` override, the #55 nudge handles OVMF's silence), renga-raw 2175 checks, all pass. Installer wizard under UEFI: 30/30. On the earlier tree `c0c89a9d` renga-raw failed `media_usb.unplug_unlisted` twice; it was a real bug, fixed by #70 (below), not a flaky check.
- **Merged this batch:** #55-#70:
  - #55 harness: firmware-phase stall detection and the UEFI Shift nudge
  - #56, #62, #65 decisions log rows (A-4, A-5, M-2, A-6)
  - #57 pinned packages mirrored on RengaPorts (`tools/renga/mirror-pins`)
  - #58 runtime_loader/TLS hardening (terminated images, signal deferral, retired vectors, heap realloc growth)
  - #59 `SO_PASSCRED` and `SCM_CREDENTIALS`; #60 `/proc/<pid>/task` link count; #61 `capget`/`capset`
  - #63 Linux Chromium usable (`--no-sandbox`, `--disable-gpu` only without a render node)
  - #64 `docs/design/renguin-completion.md` (R1-R20, GPU decision)
  - #66 Wi-Fi band preference; #67 RX aggregation setup in the work; #68 card CCMP with a re-keying software fallback; #69 `lkpictl wifi-stats` counters
  - #70 multi_audio: a stopped or restarted output's clock goes on from where it was (F-61; the leap stalled the system about 1 % of the uptime at each unplug; regression test `media_usb.unplug_clock_steady`; upstream code)

Hardware tests asked of the maintainer (relay `status.md`, 2026-11-29 13:36 UTC): Linux Chromium items 1-7 (window, browsing, YouTube, download, window buttons, restart, crash reports); Wi-Fi items 8-11 (card encryption and band preference on, `lkpictl wifi-stats`, ping idle and loaded, speed test, repeat with each off); a normal day of use. Upstream reports offered: the multi_audio clock leap, the AMD `CSTAR` kernel crash and the sigreturn kernel-CS hole (#70, #72).

Batch 17 (Renguin foundations, A-6) has started: security model note (#71, revised after review) and R13a (#72, in review).

New follow-ups:
- `media_usb.unplug_fallback` may come off `KNOWN_FLAKY` after a few clean sweeps with #70.
- multi_audio first start still steps back from (-50, 0, 1) to 0 (upstream behaviour); the same stop-time `PublishTime(0, 0, 1)` is in opensound and esound_sink.
- Firmware nudge: UEFI only; a selftest for "no gap, no nudge".
- Mirror: `~` in asset names.
- Renguin: other processes' cmdline cut at 64 characters; Chromium's CSD buttons; ptrace for crashpad (R7); EFAULT log noise; capget for other pids; `SO_PASSCRED` test gaps (root skips the EPERM case, no gid case, longer `cmsg_len` accepted).
- Wi-Fi: band preference state is shared and unlocked; a failure after association (handshake) is not backed off; `wifi-stats` output change undocumented and its reset scopes mixed; no CCMP rekey test; TX bufferbloat is the likely cause of the 264 ms loaded ping.
- Harness: `image.repository_priority` flake; tone-detector candidate cap; the lomem watchdog comment; MixerInput's "ten times" comment should say 27x.

## Batch 15: continue from here

**Local session, 2026-11-28.** Batch 15 is done. QEMU Tested unless marked.

- **Image:** `2026.11.28-batch15` on renga-builds, Renga `01fb9f8f`.
- **Sweep:** default 1480, `--smp 2` 1480, `--firmware uefi` 1477 and renga-raw 2137 checks, all pass. The UEFI leg ran with `--stall 600` after a first run was lost to OVMF's 92 s of silence. The installer wizard under UEFI: 30/30.
- **Merged this batch:** #50-#53:
  - #50 efi loader: `FlushBlocks()` with `EFIAPI` (virtio-blk boot-state crash under OVMF)
  - #51 runtime_loader: run each image's term functions once, also at exit
  - #52 runtime_loader, kernel: dynamic TLS after `dlclose()`, and a lock for it
  - #53 Mesa option A: libglvnd 1.7.0-100 and Mesa 26.3.0-101 in the image
- **RengaPorts:** PR #2 merged; libsdl3 3.4.16-106 published on 2026-11-28 together with the image. `ce/main` builds without the `HAIKU_RENGA_PACKAGE_FILE_libsdl3` override.

Hardware tests asked of the maintainer (relay `status.md`, 2026-11-28, 19:50 UTC):
- GLInfo and GLTeapot
- OpenCE and one other SDL game: start, play, quit
- UEFI boot from NVMe
- the batch 14 list below

New follow-ups:
- Harness: start the stall timer only after the boot loader's welcome line, so firmware silence (OVMF up to 241 s on this host) is not a stall.
- runtime_loader (#51 review): `terminate_program()` runs term functions without `sLock` (the same race is upstream), and `sTerminatingProgram` is never reset after `fork()`.
- TLS (#52 review): a signal handler during the slow path can see a half-updated vector (the lock is not async-signal-safe); OOM in `_ResizeVector` leaves entry 0 unset; `concurrent_dlopen` barely exercises the lock.
- `tools/renga/suite-map`: the runtime_loader line is out of alphabetical order.
- RengaPorts libsdl3 patchset entry: regenerate it with `git format-patch`, with a "Renga:" subject.
- Mirror the pinned HaikuPorts current files (#53).
- #50 review (minor): no selftest unit for the OVMF exception-banner regex.

## Batch 14/15: continue from here

**Local session, 2026-11-28.** Batch 14 is done. QEMU Tested unless marked.

- **Image:** `2026.11.28-batch14` on renga-builds, Renga `cc8f520b`.
- **Sweep:** default 1459, `--smp 2` 1459, `--firmware uefi` 1456 and renga-raw 2101 checks, all pass. The installer wizard under UEFI ran separately with `--stall 600`: 30/30.
- **Merged this batch:** #36-#47:
  - #36 Flatpak step 1: Renguin `chroot()`, bwrap shim, Manager switch
  - #37 media load checks: mixer sink drift warm-up; media_drift and media_mixing wait for their data
  - #38 Renguin: Debian glibc root and a 64-bit SDL2 game (Steam groundwork)
  - #39 build VM: native HaikuPorter builds in a Renga VM (`renga-buildvm`)
  - #40 Flatpak step 1, part 2: a host-built OSTree test app installed and run by the guest's flatpak
  - #41 `renga-buildvm` follow-ups: trust-host cleanup, bfs_shell first, default VM dir
  - #42 installer: the wizard shell (F-23, first piece)
  - #43 FFmpeg plug-in: video `start_time` in microseconds for every container
  - #44 FFmpeg plug-in and ChunkCache: PR #43 review follow-ups
  - #45 harness: tone offsets searched at a quarter bin, not a fixed 0.2 % grid
  - #46 ESP: declared once, copied without host attributes, loader checked (`harness.esp_loader`)
  - #47 kernel: low page reserve keeps memory below 16 MiB under memory pressure (F-61)
- **RengaPorts:** haikuwebkit 1.10.0-102 is published.
- **Rule:** a package built in the build VM requires the build VM image's haiku version (`haiku>=`; -102 requires `hrev60381_519`) and its system libraries (gcc_syslibs 15's `lib:libstdc++>=6.0.34` and others). Publish it only together with, or after, a released image that has them (libsdl3 3.4.16-106 goes out with the option A image).
- **libsdl3 override (no longer needed):** from the Mesa option A merge (#53) until libsdl3 3.4.16-106 was published (2026-11-28, with the batch 15 image), `ce/main` built Renga images only with `HAIKU_RENGA_PACKAGE_FILE_libsdl3` (UserBuildConfig) naming the build VM's file, checked against the pin (SHA-256 `140fc0be…`). `ce/main` now builds without it; remove it from UserBuildConfig.

Batch 15 is next. Decided:
- gcc_syslibs 15, LLVM 21 and the Vulkan loader from current HaikuPorts
- a RengaPorts repository rule
- libglvnd_devel for BuildFeatures `mesa`
- the image ships libglvnd 1.7.0-100 and Mesa 26.3.0-101
- a full sweep before that image
- also: the invalid opcode of the EFI boot loader on a virtio disk under UEFI (protected boot code)

Hardware tests asked of the maintainer (relay `status.md`, 2026-11-28):
- WebPositive video and seeking, and quitting during playback
- the installer wizard on a spare disk under UEFI
- per-app volume clicks
- freezes under heavy disk copying

Open follow-ups:
- OVMF on this host can stay silent for over 90 s: firmware time, covered by `--firmware-stall` (infra/firmware-stall); `--stall 600` is no longer needed.
- The sweep does not cover the UEFI wizard install.
- libbe `Delegate::Uninitialize` crash.
- Spare-disk space leak.
- DataIOAdapter: the plain-`BDataIO` limit.
- haikuwebkit: tear down media players on quit; the probe-read deadline.
- Renguin: `O_EXCL` on `/boot` should give `EEXIST`; AF_UNIX `bind` is not guarded.
- `image.repository_priority` flake.
- Two trust-host concurrency edges in `renga-buildvm`.
- Wi-Fi MT7922 (needs hardware).
- The 8BitDo syslog (waiting on the maintainer).
- The build output keeps stale host-emulated attributes (`generated.x86_64/attributes/<inode>`, `HAIKU_HOST_USE_XATTR=0`), so other files copied with attributes can inherit wrong ones; PR #46 fixed only the ESP.
- Tone detector: above 5 kHz, 1 % exceeds the 50 Hz candidate spacing, so neighbouring search ranges overlap (a 5020 Hz tone 30 ppm flat reads as 4970); cap each candidate's upper end about a bin below the next candidate.
- `vm_semantics.lomem_under_pressure`: the watchdog comment wrongly says `_exit` frees the memory (a thread in "waiting for pages" cannot be killed).
- The MixerInput comment says "ten times"; the measured figure is 27x.

## Batch 14: continue from here

**Cloud session, 2026-11-27 (stopped so that the maintainer's local PC session can take over).** QEMU Tested unless marked.

Merged into `ce/main`:
- #21 AppImage and Open with: `B_ARGV_ONLY` dropped the document, and the root `/tmp` was not shared
- #22 madvise KDL: shadow zero pages are committed. The private `VMCache` vtable changed; Quasar only calls `vm_*` functions, so it needs no rebuild.
- #24 packagefs: a failed activation now rolls back its ancestors. This was a use-after-free, and upstream has the same bug.
- #25 Quasar partner note

Open PRs:
- #23 Wayland `FrameResized` null guard, with test `wayland.toplevel_gone_resize`
- #26 KDL work:
  - every USB keyboard and every keyboard report
  - xHCI cancel without the hang
  - an unattended restart after `kdl_unattended_restart` seconds (default 60), with a System logs switch
  - usb_hid logging per interface and two stuck-transfer fixes
  - tests: `kdl_keyboard.multi_report`/`keyboards`, `crashlog.kdl_usb_keyboard`/`unattended_restart`/`unattended_switch`
  - results: default 47/0 (20261127-133612); renga-raw: only `pointer.usb.pos.top_left` fails (see below)

RengaPorts `main`, pushed:
- `46b04c8` mesa 26.3.0-101
- `dbbf830` libglvnd 1.7.0-100 (`_NP` patch)

The maintainer published both (packages `4cfa3022`). Hardware Tested, extracted: GLInfo shows llvmpipe on LLVM 21.1.8 with OpenGL 4.6, and GLTeapot runs with no ICD and with lavapipe only.

Branches, not merged:
- `wip/flatpak-step1`: superseded by `batch/14-flatpak-step1` (PR #36); the maintainer may delete it.
- `batch/13-chrome-window`: the network service in-process for Linux Chromium. Pushed, not tested.
- `batch/13-installer-destination`: F-23 Destination layouts on the engine. Pushed, not compiled.
- `wip/appimage-diagnostics`: stale diagnostics from before #21. Nothing to merge; the maintainer may delete it.

Open finding: `pointer.usb.pos.top_left` fails on clean `ce/main` (`8921f7ee`, 20261127-141111: "device 0,0 -> pointer 340,300"). It passed in the morning (20261127-110708). Bisect between those runs; #21-#25 are the candidates.

Remaining queue, in order:
1. Done: #23 and #26 were merged on 2026-11-27 after architect review.
2. Check the 8BitDo replug syslog against #26's per-interface lines (the maintainer was asked for it).
3. Wi-Fi (MT7922, mt7921e):
   - prefer 5 and 6 GHz, choosing by band and RSSI, with VHT/HE registration
   - AMPDU-RX reorder release and queue-depth counters
   - hardware CCMP
   - fix the counters (signal 0 dBm, rate "legacy 1000", 0 packets)
   - per-frame cost
4. haikuwebkit 1.10.0-102 (recipe only; the maintainer rebuilds):
   - The data source blocks for ranges not yet downloaded.
   - Video frames are presented by PTS against the audio clock.
   - `media_html5_test` gets a slow progressive H.264+AAC clip.
   - 101 is published: audio is fine on hardware, video choppy and too fast.
   - Found on the way: the FFmpeg plug-in gave video `start_time` in the stream's time base. Fixed in `fix/ffmpeg-video-start-time` (PR, test `media_codec.*_video_times`), QEMU Tested.
5. Mesa (option C), verified in QEMU on the batch 14 image:
   - Run the one transaction: `pkgman install` of libglvnd, mesa, mesa_devel, mesa_eglvnd and mesa_lavapipe from RengaPorts, with mesa_swpipe removed in the same transaction.
   - Then the two BGLView checks: no ICD, and lavapipe only.
   - Done (2026-11-27, `batch/14-mesa-optc`): `ce-test.py --profile renga-raw --mesa-upgrade --only mesa_upgrade` passes, QEMU Tested; the solver also takes gcc_syslibs 15.3.0, llvm21_libs and vulkan_loader from HaikuPorts.
6. `batch/13-chrome-window`, then `batch/13-installer-destination`.
7. Flatpak step 1: PR #36 (`batch/14-flatpak-step1`), QEMU Tested (`renguin.libc-chroot`, `renguin.flatpak.*`, `renguin_manager.flatpak_switch`). Merged as 846680a7eb.
   - Part 2 (`batch/14-flatpak-ostree`): the guest's own flatpak installs and runs a host-built OSTree test app. This needed shim and Renguin path fixes (statx mount ID, `*at()` from a descriptor of `/`, no top-level `/boot` in the root). QEMU Tested (`renguin.flatpak.ostree_*`, `bwrap_nested`, `libc-fs`). Next: xdg-dbus-proxy under the shim, then Flathub.
8. Steam 64-bit groundwork.
   - Done (2026-11-27, `batch/14-steam-groundwork`): a Debian 13 root (glibc 2.41, SDL2; Mesa llvmpipe in renga-* images) beside Alpine's, used through `chroot()`; an SDL2 game runs headless and in a Wayland window. QEMU Tested (`renguin.debian.*`, `wayland.linux_sdl_window`; default 151/0, renga-raw 156/0). Harness minimum images are now 512 MiB (253 MiB free; `renguin.boot_free` fails below 128, 94 MiB at the old 300). Next: XWayland, the Steam runtime, i386 (own brief).
9. The two load-dependent media checks (`media_drift.estimate`, `media_mixing.duck_switch_off`).
   - Done (2026-11-27, `fix/media-load-checks`): `estimate` reproduced and fixed under KVM plus host load (not yet run under TCG): "16 samples, 1 restarts", the card's start-up burst restarting the drift window; a 2 s warm-up in MixerTap, and the check now waits for the full window. `duck_switch_off` not reproduced in 22 runs; its report now gives purity, recorded length and ducking state, and `record()` waits for the audio it asked for. Neither is on `KNOWN_FLAKY`. QEMU Tested.
10. Mesa cross-build on the Linux host, time-boxed to about 2 h (decisions log).
11. F-23, F-22, Renga Depot, F-66/F-41, F-44.
   - F-23 wizard shell (2026-11-27, `batch/14-installer-wizard`, PR waiting for architect review; it changes `ce-test.py`/`selftest.py`): pages Welcome, Destination (erase, alongside, existing volume, DriveSetup), Summary (change list, before/after bar), Progress, Finish; the wizard is the default, Options > Use the classic Installer window switches. QEMU Tested: `installer_ui.wizard_*`, `installer_wizard.*` (erase install by the wizard, then that disk booted with UEFI), `large_font.installer_wizard_*`. Review fixes (PR #42): plan re-checked at Install, erase refused on BIOS, no Stop or Quit while the disk is prepared. Next: Hardware check, Boot, Account and network, Software pages; an erase layout for BIOS.
12. End of batch: four-way sweep, image `<date>-batch14`, status PR.

Batch 15: option A for Mesa (decisions log, 2026-11-27):
- gcc_syslibs 15, llvm21 libs and the Vulkan loader from current HaikuPorts
- a RengaPorts repository rule for `x86_64/current`
- BuildFeatures `mesa` via libglvnd_devel
- the image ships libglvnd 1.7.0-100 and mesa 26.3.0-101
- a full sweep before that image

Maintainer decisions today (2026-11-27), all in the decisions log:
- Flatpak step 1 (09:37)
- Steam order (09:37)
- the batch 14 order
- Mesa option C now and option A in batch 15
- the Mesa cross-build time-box

Host lessons:
- Use a private temp directory (`/home/claude/b13-tmp` this session).
- `origin` fetches `+refs/heads/*`. `git fetch origin` before branching from `origin/ce/main`, and branch each piece from it.
- Run long jobs in the background with a time limit. Read only the `renga-summary` output, and open logs only for a named failing check.
- Run one QEMU at a time (7 GB host). Do not edit sources a running `renga-test` is still building; it rebuilds the image first.
- Free only your own result directories, with `"${d:?}"` in `rm`.
- Old-code runs: copy the new files aside, put `HEAD`'s versions in, run, and restore. Check `git status` afterwards.
- Merge procedure:
  - Push the branch and open the PR through `gh api .../pulls`.
  - Protected paths need the design and the exact line `Architect-Approved: yes` in the PR; `renga-guard` runs as the pre-push hook.
  - The architect reviews and merges with a merge commit.
- Never force-push. Add a descriptive commit instead of rewriting a pushed WIP branch.

## Batch 13: continue from here

**Cloud session, 2026-11-27.** Merged into `ce/main` (PRs #10-#19), each QEMU Tested in its PR:
- the harness memory fix and restart-safe runs (#10)
- the Switcher (#12), the start button (#13), Renguin `madvise` (#14), timing (#15), F-24 GUI part 1 (#16)
- the Flatpak/Steam design (#11)
- mid-line serial markers (#17-#19)

Sweep, image and status: see the roadmap's batch 13 line. Image `2026.11.27-batch13` (`d14e9689`, sha256 `b50d244b68dd1f450e318f0ea3fdc6174c271bc83edc0a443282183b7abb28b1`) on renga-builds: publish it from Actions.

Pushed, not tested yet (test first in batch 14):
- `batch/13-chrome-window`: network service in-process for Linux Chromium; `chrome.window_multi` logs the network service
- `batch/13-installer-destination`: F-23 Destination layouts on the engine, `Installer --plan-disk`

Local, being finished (this session or next): `batch/13-flatpak` (in the worktree `/home/claude/b13-wt`), containing:
- Renguin `chroot()` (per-team root, kept on fork and exec), test `libc-chroot`
- Renga's `bwrap` shim written by `linux` (switch `flatpak`, off by default)
- the Manager switch, and `renguin_test` `flatpak.*`

Batch 14 list (maintainer, 2026-11-27 11:06 ET, first item moved up):
1. linux_apps.appimage and linux_apps.open_with (failing since batch 11): find the cause, fix, regression tests, a note with a real AppImage to try on hardware; branch `batch/14-appimage` has extra diagnostics.
2. Test the two pushed branches.
3. Flatpak step 1 (above), then a host-built OSTree test app.
4. Steam 64-bit groundwork (decisions log 2026-11-27).
5. Look into `media_drift.estimate` and `media_mixing.duck_switch_off` under load (failed in the batch 13 renga-raw sweep leg, passed alone in 20261127-104811; not on `KNOWN_FLAKY`).
6. Linux Chromium window: page script not run in 90 s (20261127-080322).
7. F-23 wizard pages, then F-22.

## Batch 12: continue from here

**Cloud session, 2026-11-27: sweep and image.** `ce/main` 96243930 (PRs #5-#8 merged). Four-way sweep (QEMU, no KVM): default PASS 1403/1403 (20261126-191132); `--smp 2` failed once on `pointer_rate.latency.8000hz` (19.2 ms, one frame 16.7 ms; not on the flaky list), retry PASS 1403/1403 (20261126-205138); `--firmware uefi` PASS 1399/1399 (20261126-193720); `selftest.py` only its known "sound settings: clean recordings pass". renga-raw never completed on this host: twice cut by the 3600 s renga-* timeout during crashlog's reboots (through `renga-gate`), then three direct runs with `--timeout 6000` each ended with ce-test.py SIGKILLed (exit 137) right after crashlog's third boot (`CE-SUITE crashlog DONE failures=0`), before any summary; first one probably a server restart, the next two at the same point, so look into it on the maintainer's PC. Seen in the last run's serial log: 1887 PASS, 8 FAIL: `linux_apps.open_with`, `linux_apps.appimage`, `large_font.deskbar_preferences` (known), `sound_settings.output_device_menu`, `output_device_back`, `test_sound`, `media_usb.unplug_fallback` (known-flaky families), `media_resample.sinc_15khz` (THD+N -49.1 dB, want below -50; not on the flaky list). Image `2026.11.27-batch12` pushed to renga-builds (publish it from Actions). Next: rerun renga-raw on the maintainer's PC; F-24 GUI (DriveSetup on the engine), F-23 wizard on the engine, F-22 after the design note's review (`docs/design/graphical-boot-menu.md`); the Switcher listing Linux programs; the rest of Renga Depot.

**Cloud session, 2026-11-26 (hybrid workflow).** Item 6 done on `batch/12-deskbar-clients` (PR to `ce/main`): the compositor lists its clients (`headers/private/shared/wayland_clients.h`, `src/servers/wayland/RengaClients.cpp`), Deskbar gives each program an entry and filters window menus by client token, Renguin switch `deskbar_entries`; QEMU Tested (`wayland.clients_list`, `clients_deskbar`, `clients_switch`). Open from it: the Switcher does not list Linux programs yet. Next in this session: `wip/batch12-depot-renguinscale` (Renguin Manager scale, Renga Depot first part), then `F-23`, `F-24`, `F-22`, the sweep and the image.

**Local session, 2026-11-21 (first under the hybrid workflow; branch `fix/linux-chromium`, PR to `ce/main`).** Done, QEMU Tested: hardware items 1-5 below (`02a7d936`, `02f9edc2`, `20d215eb`, `23dcea60`, `e12407f5`), plus a kernel fork panic with `B_FULL_LOCK` areas (`b2f10df0`; upstream bug 67), Renguin termios2 for glibc 2.42+ (`941c56df`), the clang 21 IFUNC test (`2930cf51`), harness KDL cache dump and priority parser (`0f05fb8f`). Decisions recorded: the architect merges (section 3a) and writes the briefs for batch 12's protected paths. Next, in order: (6) per-client Deskbar entries for Linux programs (design: the compositor answers a "list clients" message with each client's name, icon signature and its windows' client tokens, `window_info.client_token`, from `_get_object_token_()`; Deskbar shows one entry per client and filters window menus by those tokens; a Renguin switch); then the Renguin Manager scale controls and Renga Depot from `wip/batch12-depot-renguinscale`, `F-23`, `F-24`, `F-22`, the sweep and the image.

Found in this session, open: windowed Linux Chromium crashed once in QEMU (run 20261121-203345) with SIGSEGV in libxkbcommon 1.13.1 at offset 0xfea1: a parser's buffer pointer, reloaded from its state, was NULL after 67 bytes (exit 191); and the same class in libbrotlidec 1.2.1 at offset 0x60ab (reads 0xa; headless `--single-process`, runs -205401, -220812, and on the old kernel -221500): possibly the `--single-process` segfault seen on hardware; suspect a Renguin memory bug (a mapping or copy-on-write page that reads as missing). Next Renguin investigation. On this WSL host QEMU's PS/2 keyboard is found only at its first key, which is lost (tests that press keys send a harmless key first). `selftest.py` fails "sound settings: clean recordings pass" on HEAD too (pre-existing).

Paused by the maintainer on 2026-11-21 (evening). Committed: Quasar note and R-16 record (`74c31ad5`), large-font audit suite with window fixes (`1f5a9d57`), compositor side of the Renguin display scale (`de6e7d71`). No sweep and no image yet.

Uncommitted in the working tree (`/home/claude/haiku`), file by file:

Preserved on 2026-11-21 on branch `wip/batch12-depot-renguinscale` (`c45a3b04`, unfinished and untested); `ce/main` does not contain it. Continue there or cherry-pick from it onto a `batch/12-…` branch.

- **Renguin Manager display scale and large-font fit** (builds; partly tested):
  - `src/apps/renguinmanager/RenguinView.cpp`, `RenguinView.h`: Settings tab "Display scale for Linux programs" menu (100% off to 300%), Programs tab per-program "Display scale" (saved with Apply, keyed by the Exec line's program name), writes `~/config/settings/Renga/renguin_display_scale` and sends 'RgSc' to the compositor; `SetDisplayScale()`, `SetProgramDisplayScale()`, `DisplayScale()`, `ProgramOfExec()`. Notes changed to `BPrivate::WrappingNote`.
  - `src/apps/renguinmanager/RenguinManager.cpp`: window wrapped with `fit_to_screen()`/`size_window_to_screen()`; new `--display-scale [<S> [<program>]]` command line.
  - `src/apps/renguinmanager/Jamfile`: `UsePrivateHeaders shared`.
  - `3rdparty/ce/tests/renguinmanager/renguin_manager_test.cpp`: new `renguin_manager.display_scale` check.
  - State: the window menus exist (test sees them). Remaining: (1) `--display-scale` fails: the CLI's BApplication uses the signature `application/x-vnd.Renga-RenguinManager-cli`, which does not match the resource signature, so the program stops ("Signature in rsrc doesn't match constructor arg"); `--status` has the same pattern, so check how it avoids that (or use the app signature without launching a window); (2) the large-font audit still flags `programNote`, `processNote` (WrappingNote placed in a vertical group directly: its explicit min 892x30 is set before the width is known; the measured height (60) is not applied while the tab is hidden) — give WrappingNote a min width from the font only and re-measure in `AllAttached`/on show, or keep those two as BStringView with truncation; (3) rerun `ui_large_font_test`, `renguin_manager_test`, `control_panel_ui_test`.
- **Renga Depot, first part** (builds not checked, untested):
  - `src/apps/haikudepot/HaikuDepotConstants.h` (`RENGA_DEPOT_NAME`), `ui/App.cpp`, `ui/MainWindow.cpp`, `ui/ShuttingDownWindow.cpp`, `ui/UserUsageConditionsWindow.cpp`: shown name "Renga Depot" (file name, signature, settings and server protocol unchanged); `MainWindow.cpp` also "Update all…" (Terminal with `pkgman full-sync`; the package daemon keeps the previous state as a restore point).
  - `ui/PackageListView.cpp`: the Repository column is "Source" with labels Haiku / HaikuPorts / RengaPorts.
  - `build/jam/packages/Haiku`: Deskbar link for HaikuDepot named "Renga Depot".
  - Remaining: build (`jam -q HaikuDepot`), a test (window title, Update all item, Source column), then the rest of Renga Depot per the decisions log (one catalogue with apk/Flatpak, choose-source menu, richer pages, scheduled updates, repository manager with priorities, developer side, pkgman multi-source search, switches, HVIF icon).

Open, not started in batch 12: Linux Chrome leftovers (SIGBUS when a mapped shared-memory file grows: the batch 11 beyond-end mapping panicked in VMCache commitment and was reverted; zygote and GPU process error 1002), installer wizard `F-23`, partition manager `F-24`, graphical boot menu `F-22`, batch 11 carry-overs. The compositor's scale does not yet convert cursor surfaces, pointer-constraint regions or text-input rectangles.

Known test state (QEMU Tested, partial runs): `large_font` passes for Control Panel pages except `control_panel_renguin` (Renguin fix uncommitted) and one `control_panel_time` run without a report (not reproduced); `renguin_manager` window too big until the uncommitted fix lands. `linux_apps.appimage` fails as in batch 11. This session's result directories: 20261121-163726 onward (raw captures removed).

Hardware results on the batch 11 image (maintainer, 2026-11-21 evening), first in the next session's queue:
- Confirmed working: `apk add chromium` ends "OK" (hard links as copies); the Linux shell runs as `user`; Linux Chromium content fills its window and follows resize (`238208d5`).
- Open, Linux windows and Chromium (items 1-5 done on 2026-11-21, see the top of this section; 6 next):
  1. Plain `chromium` as the normal user dies in the sandbox (`sandbox/linux/services/credentials.cc:131 Check failed: Function not implemented`): the batch 11 flags (`/etc/chromium/renguin.conf`) are not read by Alpine's launcher. Write them where the launcher reads them; add a test that starts plain `chromium`.
  2. Without `--single-process`, Chromium exits silently with no window (zygote and GPU process, error 1002).
  3. As the normal user, Chromium reaches the session bus but its calls time out ("Did not receive a reply"); `/run/dbus/system_bus_socket` is missing.
  4. Linux windows lack Renga's title bar and borders: add xdg-decoration (server-side) to the compositor (F-27 "First-class Linux windows").
  5. Linux programs installed with apk do not appear in Deskbar > Applications until login or a Renguin Manager refresh: refresh automatically after apk changes.
  6. Running Linux programs do not appear in the Deskbar task list (all windows belong to the compositor's team): give each Linux client its own Deskbar entry and icon.

Next steps: finish the Renguin Manager items above, commit; build and test Renga Depot's first part; then the four-way sweep and the image `build/<date>-batch12` (build.txt starts with `iso: renga-<name>-anyboot.iso`).

**2026-11-26 (cloud session):** the Renguin Manager items and Renga Depot's first part above are done on `batch/12-renguinscale-depot` (QEMU Tested; `renguin_manager.*`, `large_font.*`, `renga_depot.*`); the WIP branch is superseded. The stale branch `batch/12-depot-renguinscale` (same content, one commit with a wrong message) could not be deleted from the cloud host: delete it. Remaining Renga Depot work: one catalogue with apk/Flatpak, choose-source menu, richer pages, scheduled updates, repository manager with priorities, developer side, pkgman multi-source search, switches, HVIF icon.
