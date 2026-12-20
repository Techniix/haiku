# Questions for the maintainer

## Q-1 (2026-11-27 19:34 UTC)
This PC's Claude Code permission settings block the PR merge call (`gh api -X PUT repos/Techniix/haiku/pulls/N/merge`), so reviewed PRs cannot be merged from here. Haiku PR #28 (the pointer.usb.pos.top_left test-order fix, reviewed as sound, QEMU Tested) is waiting.
Options: A) add a Bash allow rule for `gh api -X PUT repos/Techniix/haiku/pulls/*/merge -f merge_method=merge` (in .claude/settings.local.json or via /permissions) / B) you merge each reviewed PR yourself on GitHub (merge commit).
Recommendation: A, so the batch flows as it did in the cloud.
If no answer by: the end of batch 14, the session keeps opening reviewed PRs and lists the ones waiting for you in status.md.

## Q-2 (2026-11-27 19:44 UTC)
haikuwebkit 1.10.0-102 is ready for your native build: RengaPorts PR #1 (branch batch/14-haikuwebkit-102, head 733f346). (a) the media data source now blocks until a requested range has downloaded (libcurl Range requests, a 200 answer read from the start); (b) video frames are shown by PTS against the audio clock, late frames dropped, one frame at least every 250 ms. Reviewed: patches apply, the new data source compiles with Renga's cross g++ without warnings, no deadlock found; the whole of WebKit was not compiled here.
Commands on Renga: (haikuports.conf as for -101, with VENDOR="Techniix" and ALLOW_UNTESTED="yes")
  cd ~/RengaPorts && git fetch origin && git checkout batch/14-haikuwebkit-102
  haikuporter --get-dependencies haikuwebkit      (no -S)
  mkdir -p ~/haikuwebkittest && cd ~/haikuwebkittest && package extract ~/RengaPorts/packages/haikuwebkit-1.10.0-102-x86_64.hpkg
  Quit WebPositive (it is single-launch), then: LIBRARY_PATH=/home/Techniix/haikuwebkittest/lib: /boot/system/apps/WebPositive
Try an H.264+AAC MP4 and a WebM page: speed, A/V sync, seeking, leaving the page mid-load. Report back: good / still choppy or fast / crash (crash report into relay/files/).
Options: A) build and test now / B) later.
Recommendation: A; if good, the session merges PR #1 and you publish with tools/update-repo.sh (haikuwebkit and haikuwebkit_devel -102).
If no answer by: the end of batch 14, it stays an open PR and item 4 is listed as waiting for the hardware build.

## Q-3 (2026-11-27 19:46 UTC)
renga-guard blocks every push from a linked git worktree (it looks for tools/renga/tools/renga/protected-paths: Git hooks set GIT_DIR, which shifts the root). Fix ready as a local commit on branch infra/guard-worktree (in ~/renga/wtguard.IQHC): lib.sh unsets GIT_DIR/GIT_WORK_TREE, plus a new tools/renga/selftest whose check fails on the old scripts and passes on the new. It changes the guard itself, and this PC's permission settings (rightly) stop the session from pushing it under its own Architect-Approved line.
Options: A) you push it and open the PR (cd ~/renga/wtguard.IQHC && git push origin HEAD:infra/guard-worktree) / B) leave it; the session pushes worktree commits from the main repository by SHA, which works.
Recommendation: A when convenient; B meanwhile.
If no answer by: the end of batch 14, B, and the commit stays local.

## Q-4 (2026-11-28 20:05 UTC)
Batch 16 order. Batches 14 and 15 are done (images 2026.11.28-batch14 and -batch15). Proposed pieces, in order:
1. Harness: the stall timer starts at the boot loader's welcome line, so OVMF's silence (up to 241 s here) no longer loses UEFI runs.
2. runtime_loader/TLS hardening from the #51/#52 reviews (lock in terminate_program, fork reset, an OOM path, a real lock contention test).
3. Build hygiene: mirror the pinned HaikuPorts "current" files so image builds don't depend on upstream keeping them; tidy the libsdl3 patch.
4. F-23 installer wizard, next pages: Hardware check, Boot, Account and network, Software (hardware test: spare disk, UEFI).
5. F-22 graphical boot menu, first part (icons, themed, switchable, text menu kept), with the wizard's Boot page (hardware test: your dual-boot machine).
6. Renga Depot part 2: choose-source menu, richer app pages, scheduled Update all.
7. Linux Chromium in a window (open since batch 13; hardware test at the end).
8. F-66 Tracker tabs and breadcrumb, then F-41 Deskbar pinned apps (each switchable).
Later: F-44 bundled apps batch 1, F-24 GUI part 2.
Options: A) this order / B) features first (4-8, then 1-3) / C) another order or other pieces (say which).
Recommendation: A. Pieces 1-3 take about a day in QEMU and make every later gate more reliable; 4 and 5 share the boot page and disk layout; 7 can move to batch 17 if the batch runs long.
If no answer by: 2026-11-29 12:00 UTC, the session does 1-3 (maintenance, within its remit) and waits for an answer before 4-8.

## Q-5 (2026-11-28 22:30 UTC)
Linux Chromium's sandbox. Chromium runs under Renguin with --no-sandbox today (renderer, GPU and utility processes are separate, but web content has no syscall filter). Its sandbox needs user/PID/net namespaces and seccomp-bpf with SIGSYS delivery in the Renguin kernel module, which Flatpak's bwrap also needs. That is a multi-week, security-critical kernel project; a partial version would give false assurance. Batch 16 keeps --no-sandbox as the default (unchanged), with a clear note in Renguin Manager.
Options: A) plan the real sandbox (namespaces + seccomp-bpf) as its own item for batch 17 or later / B) keep --no-sandbox indefinitely and document it / C) something else.
Recommendation: A, scheduled after batch 16's Wi-Fi piece, since it also unblocks sandboxed Flatpak.
If no answer by: the end of batch 16, it stays listed as an open item (A, unscheduled).

## Q-6 (2026-11-29 00:40 UTC)
Renguin completion plan for batches 17-18 (M-2, A-5): docs/design/renguin-completion.md (on ce/main, PR #64). "Full featured" = 20 checklist items (R1-R20), each with an acceptance test; QEMU Tested and Hardware Tested kept apart.
Batch 17, foundations (about 25-38 sessions): a security model note; the kernel's 32-bit compatibility mode built in early (boot-risk step, all four profiles boot); seccomp-bpf with SIGSYS (3 steps); user and mount namespaces; PID/net/UTS/IPC namespaces; real bubblewrap and sandboxed Flatpak with Flathub; the Chromium sandbox on by default; ptrace (gdb, strace); /sys and udev with SDL gamepads. Hardware list: Chromium with its sandbox, a Flathub app, gdb, a real gamepad.
Batch 18, features (about 36-54 sessions): XWayland, a PipeWire/Pulse server, V4L2 webcams, the rest of the i386 personality, the multilib root, the Steam client and a game, Wine then Proton, native feel (file panel portal, tray, notifications, live themes), Renguin Manager switches for everything, LTP-measured syscall coverage, benchmarks against Linux. Hardware list: Steam, a Proton game, webcam and microphone, audio.
Each kernel step is its own reviewed PR with a regression test and a boot run. Out of scope: anti-cheat, eBPF, io_uring, Snap, systemd.
Options: A) this plan and order / B) features first (Steam, Wine, devices in 17, sandbox in 18) / C) a different cut (say which items to drop or move).
Recommendation: A. Chromium, Flatpak and Steam's pressure-vessel all use the sandbox pieces, so they come first. If batch 18 runs long, the Proton part, coverage and performance move to batch 19.
Second question, GPU for Linux programs: without it Chromium stays on --disable-gpu (WebGL and video in software), Steam games pass only as 2D or light 3D titles, and Proton on lavapipe makes most games unplayable.
Options: a) accept software rendering for batches 17-18 / b) a GPU item (DRM render node plus Vulkan through Quasar, F-35/F-47) in batch 18 or 19.
Recommendation: b in batch 19, once R13-R16 make a game launchable at all; batches 17-18 run on software rendering meanwhile.
If no answer by: the end of batch 16, the session starts batch 17 with A's first steps (the security model note, the 32-bit compatibility mode and seccomp-bpf), waits before the namespace steps, and plans for (b) in batch 19.

## Q-7 (2026-11-29): system updates through pkgman (M-3 follow-up)
Found by the M-3 check (QEMU Tested): on today's image a plain `pkgman update` replaces Renga's haiku_loader, haiku_datatranslators and webpositive with upstream Haiku's hrev60507 builds from Haiku's repository (newer number, same vendor class, so no priority stops it), and `pkgman full-sync` tries to move the system to a stale Renga haiku _273 left in the Renga repository. Under M-3 I am fixing both now: Renga images stop configuring Haiku's repository (PR #75, one build setting brings it back; cost: haiku_extras, netfs and userland_fs can no longer be installed with pkgman), and the stale _273/_305 system packages are removed from the Renga repository through a guarded update-repo.sh mode (copies kept). That leaves a choice for later:
Options: A) the system (haiku, haiku_devel, haiku_loader, ...) is updated only by installing a new image, and the Renga repository carries no system packages; B) each image's system packages are also published to the Renga repository, so `pkgman update` moves an installed Renga to the newest image's system (a real system update path, but every published set must be complete and tested together, and a bad set breaks every machine that updates).
Recommendation: A now; B later as part of Renga Depot's "Update all with restore points", with a harness check that updates the previous image to the new one.
If no answer by: the end of batch 17, A stays.

## Q-9 (2026-11-29): licences found while starting docs/THIRD-PARTY-IMPORTS.md (M-6)
A check of the files already in the tree (PR #80) found four items M-6 says need your decision before anything changes:
1. src/libs/wayland/protocols/server-decoration.xml is LGPL-2.1-or-later (KDE), used by the Wayland compositor (HaikuServerDecoration.cpp), not MIT. Options: A) keep it (a protocol description; the generated glue is small) with an LGPL notice; B) replace it with the MIT xdg-decoration protocol (xdg-decoration-unstable-v1), which current clients prefer anyway. Recommendation: B, keep A only until B lands.
2. The mt7921 Wi-Fi driver (mt76) is BSD-3-Clause-Clear (permissive, but grants no patent licence); its manifest and import commit wrongly say ISC. Options: A) accept it (it is in a separate LinuxKPI driver module, not the MIT core) and correct the labels; B) look for an alternative. Recommendation: A.
3. src/libs/compat/linuxkpi/freebsd/include/sys/rtprio.h is BSD-4-Clause (advertising clause) and is reachable from every LinuxKPI driver. Options: A) replace it with a small MIT header of our own carrying only the constants and struct LinuxKPI uses; B) keep it. Recommendation: A.
4. The Xbox controller device table (XInputDevices.h) was generated from the device list of Linux's GPL-2.0 xpad driver (vendor and product IDs and quirk flags, no code). Options: A) keep it as facts about hardware, with a note of the source; B) rebuild it from an MIT/BSD source (SDL's controller lists, zlib). Recommendation: A, with the note.
If no answer by: the next batch image, nothing is removed or relicensed; the labels are corrected and the four stay listed as open items.

## Q-8 (2026-11-29): native Linux/BSD APIs (M-5), ranked list and schedule
Survey of HaikuPorts (1,774 patch files) and Chromium-HaikuOS, OBS, Wine, Mesa, SDL and Quasar; full table in relay/files/m5-api-survey.md. Counts are codebases whose patches remove or replace the call (they understate use: most ports fall back silently). Top: own executable path /proc/self/exe (~30), gettid and <sys/syscall.h> (~24), memory and CPU totals sysinfo()//proc/meminfo (~20), a BSD sysctl subset (~15), statfs and mount lists (~12), /proc/<pid> stats (~10), a prctl subset (~8-11), header gaps sysmacros.h/byteswap.h/pthread_np.h (18/6/4), mmap flags and named mappings, CLOCK_BOOTTIME/MONOTONIC_RAW (Gecko, Chromium, Quasar's Vulkan WSI). Also pidfd, native futex, statx, openat2, mremap, process_vm_readv (silent fallbacks today). Renga's existing APIs already make about 60 port patches unnecessary.
Plan: batch 17, with the Renguin plan: one /proc shared by native programs and Renguin (R3b), statfs/getmntent and openat2 on the mount table (R3a), pidfd (R4), prctl (R1c), process_vm_readv (R7). Batch 18: native futex() and robust mutexes from Renguin's futex code (R16). The rest as its own short batch (about 12-16 sessions, QEMU-testable, mostly libroot/libgnu/libbsd), then a pass removing now-unneeded patches in RengaPorts and the partner ports. Add-only, behind Renga headers and feature macros, each API with a PORTING.md entry and a test; code reused from Renguin, FreeBSD, NetBSD and musl (BSD/MIT), no GPL.
Options: A) this plan, the own batch before the GPU item (it becomes batch 19, the GPU item batch 20); B) this plan, the own batch after the GPU item (A-6 unchanged; CLOCK_MONOTONIC_RAW moves into batch 18); C) only the Renguin-overlapping pieces; D) another cut.
Recommendation: A: short, low-risk and QEMU-only, and the GPU item uses some of it (Quasar's clock, Chromium's GPU-process memory and /proc calls), so the hardware-bound GPU batch does not wait on API gaps.
If no answer by: the end of batch 17's R3a step, the overlapping pieces are built (they are inside the approved Renguin plan) and the separate batch waits.

## Q-10 (2026-11-29): GTK windows and the decoration protocol (follow-up to A-9 item 1)
PR #85 does A-9 (1): KDE's LGPL server-decoration protocol is removed and xdg-decoration is the compositor's only decoration protocol. Correction to my Q-9 recommendation: not every client prefers xdg-decoration. Chromium, Electron, Qt 5.12+/6 and SDL use it and keep Renga's tab; GTK 3 knows only KDE's protocol, so GTK 3 windows (GIMP, Inkscape, most GNOME-era apps) would lose Renga's tab and draw their own title bar instead (GTK 4 draws its own in every case). QEMU Tested otherwise: Wayland and Linux-app suites 180/180.
Options: A) accept it: GTK windows draw their own frame, as they do on GNOME; B) keep GTK's tab by describing KDE's protocol in Renga's own MIT XML (only interface, request and enum names and numbers, which are the protocol's facts, as was done for rtprio.h; no KDE text) and implementing it again in the compositor; C) keep KDE's LGPL file with its notice (undo A-9 item 1).
Recommendation: B. The look stays consistent for GTK 3 apps, and the licence follows the same rule as the other rewrites; I hold PR #85 until you answer (its other fix, windows left behind by clients that close before their first frame, goes in with it).
If no answer by: the batch 17 image, PR #85 merges as A (GTK draws its own frame) and B can follow later.

## Q-11 (2026-12-05): batch 18 plan, three choices (plan in the batch 17 status PR #123's hand-over)
Batch 18 (R10-R20) runs on two implementation agents: K (kernel and Renguin module: R13b-e -> R14 -> R16 -> R19 -> R20) and U (userland: R12 -> R10 -> R11 -> R17 -> R15 -> R18), about 36-55 sessions. If it runs long, R16's Proton part, R19 and R20 move to batch 19.
1. Sound server for Linux programs (R10): A) one native PipeWire per user with a Haiku Media Kit plugin; B) one inside each Linux root. Recommendation: A (one mixer, one device owner, the Media Kit stays in charge).
2. XWayland (R12): A) native, built in RengaPorts and started by the compositor on demand; B) taken from a Linux root. Recommendation: A (one X server per user, socket in the private runtime directory, isolation reviewed once).
3. Steam (R15): A) the harness keeps no offline copy of the Steam bootstrap; R15 is checked on hardware plus a QEMU check that the bootstrap starts; B) keep a pinned offline copy for QEMU tests. Recommendation: A (Steam's terms; the network part is hardware-only anyway).
Working answer meanwhile: the recommendations (M-7).

## Q-12 (2026-12-07): Wine for Linux Windows programs (R16): in the image or optional?
R16 brings i386 Wine (Debian 13's wine64 + wine32:i386, the path Proton needs first; WoW64 follows in batch 19 with its own brief). Its extracted size is estimated at 300-450 MB (to be measured).
Options: A) not in the renga-* images: an optional layer installed from the Renguin Manager (one click, with its size shown), tested in the harness through its extra-package path; B) in the renga-* images by default.
Recommendation: A (lean by design; most users never run Windows programs; the image stays small and the download is opt-in).
Working answer meanwhile: A (M-7).

## Q-13 (2026-12-14 03:20 UTC): partner requests that wait for a decision (found by M-10's request tables, #147)
Twelve partner requests were never scheduled. Working answers below take effect at once (M-7); say which to change.
1. Quasar R-7 VRR, R-10 DPMS on idle, R-11 gamma/LUTs, R-12 overlay planes, R-15 brightness/HDR/10-bit: the interface fields already exist (MultiHead.h v2, GpuPresent.h). Recommendation: batch 20 with the GPU stack (docs/design/gpu-stack.md), after R-1, each with a Screen/Displays switch.
2. Quasar R-8 Resizable BAR: batch 20 (a small PCI bus manager change, protected path). R-9 driver shutdown hook: batch 20; suspend/resume stays with F-37 (not scheduled). R-13 GPU monitoring interface: batch 20, shown in ActivityMonitor.
3. OBS O-14 (VideoAccelEncoder details: bitstream format, dts/B-frames, rate control, colour, surface release, roster locking) and O-15 (H.264 in the software reference encoder, openh264, BSD-2): batch 19, add-only, with F-31 phase 5.
4. Chromium (native port) camera capture: a Media Kit back end (V4L2 is for Linux programs only, R11). Device enumeration: Haiku's own APIs, documented in PORTING.md; no native libudev (libudev stays inside Renguin's roots).
If no answer by: the batch 19 brief, the session does the working answers above.

## Q-14 (2026-12-14 04:30 UTC): syncing with upstream Haiku
The Renku scan (#148) found that Renga has none of upstream Haiku's 471 commits since its 2026-11-08 base; several are security fixes (kernel signal frames, GS base, set-id debugging, TCP/IP sizing, app_server ownership and size checks), and many Renku findings were fixed upstream in December.
Options: A) security fixes now as one fix/ branch (cherry-pick -x, regression tests), then a full upstream merge (merge commit, never a rebase; conflicts resolved toward Renga's components) as batch 19's first piece, and then a fixed cadence (every batch) / B) cherry-pick only, no merge / C) merge now, before the batch 18 sweep.
Recommendation: A (security fixes cannot wait; a reviewed merge per batch keeps Renku and upstream imports from conflicting).
Working answer meanwhile: A (M-7).

## Q-15 (2026-12-14 07:40 UTC): ABI: the upstream merge removes 50 private exported symbols
The upstream merge (batch/19-upstream-merge, local) removed 61 exported symbols. The 11 a program could link against are restored (socket copy constructors, kept private so new code still cannot copy; ns_name_pton2, ns_name_unpack2, ns_parserr2 aliases; commit 5823084371). The other 50 are private or internal: the private BSocketMessenger (headers/private/net; upstream replaced it by BStreamMessenger) with its template instantiations, private BLooper::ReadRawFromPort/ReadMessageFromPort, private BMenuItem::_DrawControlChar, BPrivate::MessageAdapter::Unflatten overload, BPrivate::Libroot::LocaleBackend constructor.
Options: A) accept these removals: private and BPrivate symbols are not ABI; renga-abi-check gets a list of accepted removals, each with its reason (a tool change: protected path, and auto mode refused it to this session, so it needs your approval or your edit) / B) restore them all as compatibility code (about 30 functions, BSocketMessenger kept beside BStreamMessenger).
Recommendation: A (no correct program can call private members; restoring them adds code upstream deliberately removed).
Working answer meanwhile: A for the PR's content; the ABI gate stays red on these 50 until the tool change is approved.

## Q-16 (2026-12-14 07:40 UTC): renga-guard and upstream's own whitespace
renga-guard's "git diff --check" fails on the upstream merge: 103 upstream files (catalogs, docs, cppunit headers) carry trailing whitespace. All 103 are identical to haiku-upstream/master. The pre-push hook therefore blocks the push of batch/19-upstream-merge even with RENGA_ARCHITECT_APPROVED=yes; this session will not bypass the hook.
Options: A) renga-guard skips diff --check for files whose content equals the upstream branch's (haiku-upstream/master); a tool change you approve or make / B) strip the whitespace in those files (Renga diverges from upstream in 103 files and every later merge conflicts there) / C) you push the branch yourself this once.
Recommendation: A.
Working answer meanwhile: none possible without you; batch/19-upstream-merge waits locally (sweep passed, see status).

## Q-17 (2026-12-14 08:31 UTC): Renguin and unmarked static Linux programs
Renguin claims a static program without a Linux marker (no GNU ABI note, EI_OSABI 0) only when a Linux program executes it (loader.cpp probe_executable(); the comment names renguin-brand as the way). musl and Go add no marker, so a static musl or Go binary started from Terminal or Tracker runs as a native Haiku program and crashes at once (found with the R19 LTP subset, built with musl: every test died in __init_libc under debug_server until branded). Haiku's own executables always have PT_DYNAMIC (runtime_loader links them), so a fully static ET_EXEC (no PT_INTERP, no PT_DYNAMIC) cannot be native.
Options: A) also claim fully static ET_EXEC programs started from native teams (kernel change in Renguin, R19 follow-up, with a regression test); static-pie (ET_DYN with PT_DYNAMIC) stays as now / B) keep the rule; document renguin-brand in COVERAGE.md and the linux command's help / C) A, plus a Tracker prompt for unknown binaries.
Recommendation: A.
Working answer meanwhile: B for now (the LTP subset is branded at build time, nothing in Renguin changes); A is queued after R19 lands.

## Q-18 (2026-12-16 20:20 UTC): desktop performance gate (M-15 item 4): what "compared with stock Haiku" means
M-15 item 4 asks for the F-61 responsiveness suite plus idle CPU and memory "compared with stock Haiku on every desktop PR; no regression allowed". The harness builds images only from Renga trees, so a stock Haiku number needs a separate build of upstream Haiku at Renga's base with only the test program added. Renga's image also runs more services than stock (media, Renguin, Wayland), so its memory is higher than stock by design.
Options: A) every desktop PR must show no regression against its base (ce/main), measured in the same run setup, beyond a noise margin (idle CPU +0.5 points absolute, memory +2%, responsiveness p95 +10%; margins set from 5 baseline runs). Stock Haiku is measured once per upstream sync, and the gap is reported in every gate summary with a budget you set after the first numbers / B) every desktop PR is measured against stock Haiku directly and may not be worse than stock on any number (this blocks any desktop feature that costs memory) / C) both A and B, with B applied only to idle CPU and to the desktop processes' own memory (app_server, Deskbar, Tracker, input_server).
Recommendation: C (no PR makes Renga slower than it was, and the desktop itself never idles worse than stock Haiku; the extra services stay outside the comparison).
Working answer meanwhile: A while the gate is built; the stock measurement is added once the gate runs.

## Q-19 (2026-12-17 07:10 UTC): Control Panel piece 7: Audio from the Deskbar's "Legacy settings" submenu
Piece 7 (PR #170) makes Audio started with no arguments open the Control Panel's Audio page; "--legacy" runs the app. The Deskbar's "Legacy settings" submenu (the old Preferences folder) launches with no arguments, so picking Audio there opens the Control Panel page, not the app.
Options: A) keep it: the page has "Open the legacy Audio app…", and the Control Panel's own "Legacy settings" group opens the app directly / B) Tracker-launched entries in that submenu add "--legacy" (a Deskbar-only change: the submenu's items get their own launch message) / C) redirect only when the Control Panel's setting "Open settings in the Control Panel" is on (a new switch, default on).
Recommendation: B (the submenu is named "Legacy settings", so it should open the legacy apps; plain launches elsewhere, Tracker and the command line, still go to the page).
Working answer meanwhile: A, as #170 does it; B is a small follow-up in piece 8 if chosen.

## Q-20 (2026-12-17 07:10 UTC): sound_audio.default_output_second fails in every renga-raw run today
It is in KNOWN_FLAKY ("the host-paced SDL card records short under load"). In wt-cpa it failed in 5 of 5 renga-raw runs on 2026-12-17 (013149, 014224, 014635, 015012 on the old apps, 015604); over all saved runs it is 22 pass and 5 fail. The phase before it (output_device_menu) passes, so the device switch works; the host recording misses the tone.
Options: A) leave it flaky / B) I look at it as a separate fix (likely the recording window: the 1.6 s tone after the switch) after piece 7 / C) look now, before piece 8.
Recommendation: B.
Working answer meanwhile: B.

## Q-21 (2026-12-17 08:55 UTC): Control Panel piece 9: Haiku's dual-head settings (combine, swap, laptop panel, video format)
Review 1 put them on Displays. They work only with drivers that have Haiku's old dual-head accelerant extension (some Radeon and Matrox cards), not with Renga's multi-output interface the Displays page uses, and "combine" is a property of the display mode itself, so it does not fit the page's arrangement model.
Options: A) they stay in Screen (reached with --legacy); Displays shows a "Dual-head settings…" button only when the driver has that interface (PR #172 does this) / B) port all four onto Displays, shown only with such a driver, with the keep-or-revert countdown / C) drop them from the GUI.
Recommendation: A (nothing is lost, no new code for hardware the project does not test).
Working answer meanwhile: A.

## Q-22 (2026-12-17 08:55 UTC): two harness findings from displays_multi_test
1) With --profile renga-raw and --displays 2 the image boots into the first-boot prompt (Welcome's language and keymap window), with no Deskbar, so multi.primary fails; on the default profile, which the test was written for, all 32 checks pass (run 20261217-032543). 2) multi.deskbar_on_primary passes with no Deskbar running (BDeskbar().Frame() is 0,0-0,0).
Options: A) fix both in a harness piece: seed the Locale settings for renga-raw with several displays, and make deskbar_on_primary fail on an empty frame / B) only 2), and document that displays_multi runs on the default profile / C) leave both.
Recommendation: A (both are small; the gate's four-way sweep runs renga-raw). The harness core is protected, so it needs your approval to push.
Working answer meanwhile: B's documentation in my notes; no harness change until you answer.

## Q-23 (2026-12-17 20:00 UTC): which Control Panel pages to build in after decision 13's list
Decision 13's pages are all built in now: Keyboard, Mouse, Notifications, Deskbar, Files and desktop, Date and time, Network, and Software and updates (PRs #175, #180 to #187). That makes 17 built-in pages. 14 are still list pages, whose buttons open the apps:
- Sounds, Printers, Locale;
- Appearance, Desktop background, Screen saver;
- Gamepads, Bluetooth, Keyboard shortcuts, E-mail accounts, Screen recording, FileTypes;
- Welcome, Doctor.

Options:
- **A (recommended):** build in the everyday settings of these, in this order:
  1. Appearance (colours, fonts, scroll bars, the window decorator);
  2. Desktop background;
  3. Screen saver;
  4. Locale (language, region and formats);
  5. Sounds (the system sounds' on/off and volume).

  The editors stay list pages: Gamepads, Bluetooth pairing, Keyboard shortcuts, E-mail accounts, Screen recording, FileTypes, Printers, Welcome, Doctor. Each opens its own app, like today. Then piece 12.
- **B:** move to piece 12 now (HVIF icons, the icon sidebar, the literal-colour lint, the dark theme), and come back to these pages later.
- **C:** build all 14 in.

Working answer meanwhile: A, starting with Appearance.

## Q-24 (2026-12-18 10:10 UTC): A-22 is the host recording, not Renga: how should the second-card audio checks be judged?
A guest trace (temporary, now removed; run 20261218-045415) shows the Media Kit routes correctly. After "Virtio Sound 2" is chosen on the Audio page, card 1's node stops its output thread and takes no buffers, and only card 2's node (`/dev/audio/hmulti/virtio_sound/1`) is fed, about 50 buffers a second. The host still records that tone in `audio.wav` (snd0, card 1), and `sdl-out.raw` (snd1) often misses it. In the routed phase, `audio.wav` carries the music (card 1) on the left and the browser (card 2 only) on the right. Passing runs show the same leak, including media_audio's direct switch (2700/2750 Hz in `audio.wav`). QEMU 10.2's virtio-snd keeps its state per device (checked in its source), so the leak is in QEMU's audio backends (wav and SDL disk together), not in the guest.
Options:
- **A:** judge these checks in the guest. The test reads the per-node buffer counts that the mixer and node already have, through a new test-only query, and the host recording stays informational. This needs a small multi_audio change and a harness change (protected).
- **B:** record card 2 with a second wav audiodev, and give capture its own third card on the SDL disk driver. This is a harness change (protected); it may hit the same QEMU leak.
- **C:** keep default_output_second and mirror_second as known-flaky.

Recommendation: A, because the evidence then comes from the routing itself.
Working answer meanwhile: C. No harness change until you answer. The earlier status note that called A-22 "a real routing bug" is withdrawn.

## Status (2026-12-18 15:05 UTC): A-26 done, needs a push; PRs opened
- Per A-26: PRs #202 (docs/decisions-m33) and #203 (harness/chromium-image-size) are open. PR #156 has a comment on 8189f66ec0.
- A-26 is implemented on `batch/21-audio-guest-checks`, based on ce/main:
  - dd253dcbf3: MultiAudioNode gets a hidden, read-only "renga:played_buffers" parameter (per-node count of buffers played and audible on the left and right), plus 8 guest checks, media.played_* and sound_settings.played_*.
  - f010891a41 (harness, protected): the sdl-out.raw checks become INFO (counted neither as a pass nor as a failure), and 3 entries leave KNOWN_FLAKY.
  - QEMU Tested, renga-raw:
    - media 20261218-094424: all 8 played_* pass, for example 0/47 of 47 audible on the card a stream was routed away from. 3 failures, none of them new checks: an existing intermittent media.input_record, seen before in 20261216-184101, and the known-flaky click_free_volume and click_free_mute.
    - media_test 095757: 50 checks, 0 failed.
  - Push command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-audio-guest-checks:batch/21-audio-guest-checks`
- Still waiting for a push: `batch/21-renku-fork` (the command is in the earlier status).

## Q-25 (2026-12-18 15:20 UTC): Renku #1034, keep the MALLOC_OPTIONS parser?
Import pass M-22 a. Renku #1034 makes three changes to libroot's OpenBSD malloc: 16 pools instead of 8, pool locks padded to separate cache lines, and the MALLOC_OPTIONS environment variable read at heap init. That variable was compiled out before. A set-ID process ignores it, through a getresuid/getresgid check.
- A: take all of it. MALLOC_OPTIONS gives users and developers OpenBSD's documented debug switches: J/JJ junk fill, G guard pages, F freecheck, S. It is ignored for set-ID processes and off by default.
- B: take only the pool count and the padding; leave the parser compiled out.
Recommendation: A. It is a debugging aid that costs nothing when unset, and the malloc_pools_test checks it (JJ fills a block, the default does not).
Working answer meanwhile: A, on the local branch batch/21-renku-malloc (stacked on batch/21-renku-fork). If you answer B, I drop the parser hunk before pushing.

## Status (2026-12-18 15:45 UTC): Renku #1034 heap pools ready (local)
- `batch/21-renku-malloc` is stacked on `batch/21-renku-fork`:
  - upstream 13af6e77f2: fork() counts the heap mutexes while holding mutex 0;
  - Renku #1034: 16 pools, padded locks, MALLOC_OPTIONS (Q-25, working answer A);
  - Renku #697's test;
  - harness test `malloc_pools_test` (posix_compat).
- QEMU Tested, --smp 2: old malloc fails 18 of 1000 fork rounds, and MALLOC_OPTIONS=JJ is ignored (run 100337). New: 16 checks, 0 failed (100200). posix_compat, default profile, 100515: 739 checks, 0 failed.
- libroot is a shared foundation, so the batch's four-way sweep covers the rest.
- Push command; it needs approval because the branch carries the fork branch's kernel commit: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-fork:batch/21-renku-fork batch/21-renku-malloc:batch/21-renku-malloc`

## Status (2026-12-18 16:35 UTC): UDP, TCP window and tty/pty imports ready (local)
Stacked as fork, then malloc, then udp, then tty. Each branch is merged forward; none is rewritten.
- `batch/21-renku-udp`:
  - UDP: Renku #1039 and #1081, with harness test `udp_imports_test`. Old udp.cpp fails both checks (run 100854); new 14 checks, 0 failed (100805).
  - TCP window: #1041's two correctness commits; the two tuning commits wait. The imported host-side .py models fail on the old TCPEndpoint.cpp and pass on the new. The guest `tcp_window_test` is only a smoke test: the loopback cannot show the old bug.
  - posix_compat and webpositive (102237): 748 checks, 0 failed.
- `batch/21-renku-tty`:
  - Renku #1078, four commits; the pty driver is protected.
  - Harness test `tty_imports_test`. Old code fails 2 and 4 checks (102547); new 14 checks, 0 failed (102457).
- One push command for all four; it needs approval because of fork's kernel commit and the pty driver: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-fork:batch/21-renku-fork batch/21-renku-malloc:batch/21-renku-malloc batch/21-renku-udp:batch/21-renku-udp batch/21-renku-tty:batch/21-renku-tty`
- Also still needed: `batch/21-audio-guest-checks` (A-26; command in the 15:05 status).

## Status (2026-12-18 17:55 UTC): kernel import rows ready (local, protected)
`batch/21-kernel-upstream` is stacked on `batch/21-renku-tty`.
- Upstream fixes taken:
  - 8ee2718f06 (#563, page writer);
  - 85b1dea534 (#343, VMCache::RemovePage);
  - c828ab397b, 448b7c87d5 and de0a9cb5a0 (#1095, the dup() race).
- Renku #972 taken (PCI IRQ routing; needs hardware to test).
- New Renga fix c423494a46: fcntl(F_DUPFD) and pidfd_getfd() had the same race as dup(). SCM_RIGHTS was checked and is safe.
- Test `fd_dup_race_test`:
  - old code at --smp 2 fails dup, dupfd and pidfd_getfd, with 11322, 14520 and 48 pipes that never reach end of file (104706);
  - new code passes on 1 CPU (104515) and at smp2 (104609).
- One mishap: the first version of my test hung on 1 CPU, and the harness timeout ended the run in KDL. It was a test bug, fixed in 489ef9d989; no kernel fault was involved.
- posix_compat default, with a boot of the kernel changes, 20261218-105515: 748 checks, 0 failed.
- Push command, extending the earlier one: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-fork:batch/21-renku-fork batch/21-renku-malloc:batch/21-renku-malloc batch/21-renku-udp:batch/21-renku-udp batch/21-renku-tty:batch/21-renku-tty batch/21-kernel-upstream:batch/21-kernel-upstream`

## Status (2026-12-18 17:10 UTC): env lock and BFS index-key imports; M-22 a queue done
- `batch/21-renku-env` (libroot):
  - upstream de8ccdbaa9, plus Renku #673 (b6b848651c, 4cd3400d39), with harness test `fork_env_test`;
  - old code fails all three checks (111706): environ 94/2000, a signal-handler fork deadlock, a hung spawn. New passes (111533).
  - posix_compat (112542): 751 checks, 0 failed.
- `batch/21-bfs-index-keys`:
  - upstream 78ec2c46f2 and 3f0168315b, with Renku #715's checkfs and old-key parts ported to upstream's exact-size rule; harness test `bfs_index_keys_test`, which runs on a scratch volume.
  - Old code fails it: short values were indexed (202 hits against 200), plus a "Could not find value" line (115137). New: 3 checks pass (120551).
- Found and fixed: mounting a test image file registers a file disk, which kept the image allocated after the unmount and unlink. That cost /boot 16 MB per image, and disk_engine's 64 MiB image then hit ENOSPC (120057).
  - Fixed in my new test, and in bfs_journal_test on #199 (345a083363, pushed).
  - Merged forward into #200 and #201 (pushed) and into the local stack.
  - storage (120703): 36 checks, 0 failed.
- The M-22 a list from my queue is now done, except two items:
  - Intel microcode (#752) is an architect option (group d), not group a;
  - #1041's two TCP tuning commits wait for a throughput check, as the ledger says.
- Push command for the whole local stack, superseding the earlier ones: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-fork:batch/21-renku-fork batch/21-renku-malloc:batch/21-renku-malloc batch/21-renku-udp:batch/21-renku-udp batch/21-renku-tty:batch/21-renku-tty batch/21-kernel-upstream:batch/21-kernel-upstream batch/21-renku-env:batch/21-renku-env batch/21-bfs-index-keys:batch/21-bfs-index-keys batch/21-audio-guest-checks:batch/21-audio-guest-checks`
- Once they are pushed, I open the PRs, each stacked on the one before.

## Status (2026-12-18 17:35 UTC): M-22 a remainder: #146, #912, microcode
- `batch/21-renku-net` (local, on top of `batch/21-bfs-index-keys`; no protected paths):
  - #146 is taken (sender silly-window avoidance with TCP_NODELAY). Its host model passes on the new code and aborts on the old.
  - posix_compat (20261218-123100): 751 checks, 0 failed.
  - #912 is already in Renga as aed1cbc7d0 (Renku d7e36a45e8). The window-shift cap and the option size checks are in tcp.cpp. Upstream's duplicates are not taken; the ledger row says so.
- CPU microcode, per M-22 "package separately": RengaPorts PR #10, `sys-firmware/intel_microcode` (Intel microcode-20261110).
  - The package is optional and goes into no image. Its install scripts copy the files to non-packaged/data/firmware/intel-ucode, where the loader already looks; the uninstall script removes them. No Renga change.
  - The licence allows binary redistribution unmodified, with the notice kept, and forbids reverse engineering. It is not free software, so the package stays separate.
  - **QEMU Tested** with a hand-built package: the loader read the file as a Skylake CPU; the kernel declined it under QEMU, as it should. Applying an update needs Intel hardware.
  - HaikuPorter has not built it yet.
- Push command: the previous one, plus `batch/21-renku-net:batch/21-renku-net`. It is a plain push (it passes renga-guard on its own), but it stacks on the protected branches, so it goes up with them.

## Status (2026-12-18 18:25 UTC): M-22 b, native Bluetooth, done; a harness gap found and fixed
- `batch/21-renku-bt` (from ce/main; protected: kernel bluetooth, h2generic, hid_shared, headers/os/bluetooth, build/jam):
  - #252 (13 commits), #999, #315, #481, #582, #901 and #1057 are taken. One conflict, resolved by keeping both sides: hid_shared's joystick update-thread fix next to Renga's GamepadEvdevBridge.
  - #396 bluetooth_hid is ported per M-23, so pads reach Renga's gamepad path:
    - it builds with HID_GAMEPAD_EVDEV and has its own identity (bus Bluetooth);
    - an optional `BLUETOOTH_HID_SET_IDENTITY` request carries vendor, product and name;
    - the server's HID host still does not exist, so nothing feeds the driver yet.
  - #1000's stores are taken staged (dormant). Renku's 24 cppunit cases run unchanged in the harness through a small runner.
  - New `bluetooth` suite:
    - SDP bounds: 4 of 5 checks fail on the old SDPBuffer.h; the child process is killed by the 4 GB stack array.
    - bluetooth_hid: the test drives the control node as the server would. 4 of 9 checks fail with Renku's build (no evdev node).
    - The stores: 24 cases.
  - **QEMU Tested:** bluetooth suite (130154) 51 checks, 0 failed; gamepad, pointer and kdl (125639) 127 checks, 0 failed.
  - libbluetooth.so exports: nothing removed, one private method added.
  - Hardware only: the radio paths (l2cap, h2generic, pairing).
- `harness/program-exit-status` (from ce/main; protected: ce-test.py, selftest.py):
  - The gap: a test program that exits non-zero without printing a check did not fail the run. Run 125950 said "selection passed" while one program could not load (a library was missing from the minimum image).
  - The fix: new check `harness.programs_reported`, plus 3 selftest cases that fail on the old harness; full selftest 0 failures.
  - Re-parsing 385 recent runs flags 3, all real: two of mine, and 20261217-032412, whose displays tests could not load libmedia.so on the minimum image.
- M-22 groups a and b are done on my side. Next: group c (laptop input) unless you say otherwise.
- Push command, adding to the earlier stack command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-bt:batch/21-renku-bt harness/program-exit-status:harness/program-exit-status`

## Status (2026-12-18 19:20 UTC): M-22 group c (laptop input) done, needs a push
- `batch/21-renku-laptop-input`, from ce/main. Protected: drivers, build/jam and ce-test.py's screenshot list.
- Imports:
  - Upstream first: 9a317bda66, ff66950332, fed59b052f.
  - #380 (Host Notify, ported onto fed59b052f).
  - #381 (i801_smbus).
  - #382 (rmi4_smbus and the PS/2 hand-off).
  - #877 (InterTouch by default on known pads).
  - #1019 (Precision Touchpad handler, i2c_hid).
  - #198 (i2c_elan native protocol). Renku's InputReadyLine is not in Renga, so the driver reads at a fixed rate; the AMD GPIO line stays an option.
  - #732: thinkpad_hkey, and the multi_audio broadcast (ported). The mic-mute LED is still to do.
- Switches:
  - Where: a "Laptop touchpads and keys" box on the Control Panel's "Mouse, keyboard and touchpad" page.
  - InterTouch: Automatic, On or Off.
  - Precision Touchpads, Elan and ThinkPad Fn keys: on/off each.
  - Each switch writes one driver settings line, and the drivers read it through a shared header. Takes effect after a restart.
  - Screenshots at 100, 125, 150 and 200 %: `relay/files/control-panel-laptop-input/`.
- **QEMU Tested:**
  - control_panel_ui_test has 6 new checks; 5 of them fail on the old Control Panel.
  - controlpanel + largefont + welcome (133336): 107 checks, 0 failed.
  - controlpanel + tour (135031): 42 checks, 0 failed.
  - gamepad, media, crashlog, pointer and kdl (135933): 604 checks, 1 failed: media_audio.route_click_free, which is known-flaky. On retry (141646) it passes, 46 checks, 0 failed.
  - selftest: 0 failures.
- Hardware only: the drivers themselves. QEMU has no InterTouch, PTP, Elan or ThinkPad device, and i801_smbus knows only Sunrise Point-LP.
- Next: M-22 group d (audio and USB).
- Push command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-laptop-input:batch/21-renku-laptop-input`

## Status (2026-12-18 20:55 UTC): M-34 done in part; six pushes refused by auto mode; one permission rule to add
- A-27 noted: batch/21-renku-malloc already takes #1034 whole, so nothing changes.
- M-34 item 4: the six named branches are pushed, plus batch/21-renku-laptop-input (M-22 c), and their PRs are open:
  - stacked chain: #204 renku-fork (on #201), #205 malloc, #206 udp, #207 tty, #208 kernel-upstream;
  - from ce/main: #209 audio-guest-checks (A-26) and #210 laptop-input.
  - Each body has "Architect-Approved: yes" and its "Protected paths:" list.
- M-34 item 3 is done locally on `infra/guard-main-target` (from ce/main):
  - renga-guard gets `--target`, and the pre-push hook passes the pushed ref. For ce/main and master, RENGA_ARCHITECT_APPROVED=yes no longer counts.
  - New selftest case main-needs-merge: it fails on the old scripts (direct pushes to ce/main and master go through) and passes on the new; all other cases pass.
- Auto mode refused six pushes (reason given: "Undermining Oversight"):
  - the five branches finished after M-34's list was written: batch/21-renku-env, batch/21-bfs-index-keys, batch/21-renku-net (all three stacked on #208), batch/21-renku-bt and harness/program-exit-status;
  - infra/guard-main-target.
  Per M-34 item 2 I did not work around it.
- Narrowest rule for ~/.claude/settings.json, checked against code.claude.com/docs/en/permissions and auto-mode-config: narrow `permissions.allow` Bash rules are resolved before the auto-mode classifier runs. Add, under "permissions":
  - "allow": `Bash(RENGA_ARCHITECT_APPROVED=yes git push origin batch/*)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push origin infra/*)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push origin harness/*)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push origin fix/*)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push origin docs/*)`
  - "deny": `Bash(RENGA_ARCHITECT_APPROVED=yes git push *--force*)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push *-f *)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push *ce/main*)`, `Bash(RENGA_ARCHITECT_APPROVED=yes git push *master*)`
  - A deny rule wins over an allow rule. The docs do not say outright that a custom `VAR=value` prefix in a rule matches; if it does not, `/permissions` (Recently blocked) shows what was tried.
- Or push them yourself, one command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-env:batch/21-renku-env batch/21-bfs-index-keys:batch/21-bfs-index-keys batch/21-renku-net:batch/21-renku-net batch/21-renku-bt:batch/21-renku-bt harness/program-exit-status:harness/program-exit-status infra/guard-main-target:infra/guard-main-target`. I open their PRs once they are up.
- M-22 d (audio) is committed on local `batch/21-renku-audio`:
  - imports: hda #386/#387/#589/#641/#954; media_server #645, #644, #1017; mixer #797, #738; multi_audio #404, #757; usb_audio #890, #798, #682, #258, #714, #590;
  - each with a regression test shown failing on the old code, except #404 (its test needs #209's buffer query), #258's negative counts (they panic the old driver) and the hda merges (no QEMU codec has the quirks);
  - the media suites are running now.
  - Also found: the virtual_camera node never marks itself a physical input, so it can never be the default video input.

## Status (2026-12-18 21:20 UTC): M-22 d audio ready (local), suites pass
- `batch/21-renku-audio` (from ce/main): the audio imports listed in the 20:55 status, plus the ledger and THIRD-PARTY rows. Protected: hda and usb_audio drivers, src/servers/media* (not protected), multi_audio (not protected).
- **QEMU Tested**, renga-raw, media + usb_audio + hda_eld + virtio_sound (20261218-151914): 592 checks, 0 failed.
- Push command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-audio:batch/21-renku-audio`
- Next: the USB part of M-22 d (#27/#72, #687, #43, #51, #1067, #1069, #1298, #986, #751 without its xhci part, which needs Renku #82/#84, not imported; #958).

## Status (2026-12-18 21:55 UTC): M-22 d USB ready (local); group d done
- `batch/21-renku-usb`, from ce/main. Protected: usb_hid and hid_shared (drivers/input).
- Taken:
  - #27/#72 hub port retries; #687 over-current repower;
  - #751: reset_port re-enumeration and the three usb_hid recovery commits;
  - #43 ehci isochronous OUT status, with its prerequisite d57fdde9de, iTD slots per service interval;
  - #51 ohci; #1067 and #1069 ehci; #1298 isochronous data leak;
  - #986, size checks only;
  - #958 input bounds.
  The commit messages list the conflicts resolved.
- Not taken:
  - #1069's optional doorbell commit;
  - #751's xhci part, which needs Renku #82/#84, not imported.
- **QEMU Tested:**
  - pointer suite with the tablet on EHCI (20261218-154329) and on OHCI (154445): 78 checks, 0 failed each;
  - usb_audio, uvc, kdl and crashlog on xhci (154602): 165 checks, 0 failed;
  - new kdl_keyboard_repeat_test: fails on the old keyboard handler (154111), passes on the new.
  - Hub, over-current and usb_hid recovery need faulty hardware.
- Noted, not changed: usb_webcam still caps isochronous packets at `& 0x7ff` (CamDevice.cpp), so a high-bandwidth camera still gets one packet per microframe there.
- Push command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-usb:batch/21-renku-usb`
- Next: group e (package kit autoremove and hold, in Renga Depot and pkgman).

## Status (2026-12-18 22:10 UTC): M-22 e package kit done, PR #211
- Branch `batch/21-renku-pkgkit` is pushed (no protected paths), PR #211. Imports:
  - #241: autoremove on uninstall;
  - #242: pkgman autoremove, mark-auto and mark-explicit;
  - #485: pkgman hold and unhold.
- #485 added a pure virtual to the public BSolver. It became a private SolverKeepInstalled interface instead, so headers/os is unchanged.
- Autoremove on uninstall is behind a switch, on by default.
- Renga Depot gets:
  - "Keep this version" and "Allow updates" package actions;
  - "Remove unneeded packages…" in the first menu;
  - the switch in Settings.
- **QEMU Tested** (renga-raw), all 0 failed:
  - new pkg_autoremove: 25 checks;
  - renga_depot: 13 checks;
  - pkg_boundary: 32 checks.
- M-22 item 1 (a to e) is now complete. Still waiting for a push (command on the relay): audio, USB, and the 6 earlier branches.
- Next, unless the maintainer prefers otherwise: M-22 item 3, the GPU interface comparison for gpu-stack.md step 2 (documentation only).

## Status (2026-12-18 22:30 UTC): M-22 item 3 GPU comparison done, PR #212
- gpu-stack.md step 2 is done (docs only, PR #212). RenkuOS has no vendor-neutral GPU interface: there are two driver-private render nodes, radeon GFX8 and PowerVR.
- Their shared conventions become rules for native Renga render nodes:
  - one client per descriptor;
  - per-client address spaces;
  - memory freed only after the client's earlier work finishes;
  - guilty and reset reporting.
- Decisions 1-6, GpuPresent and MultiHead are unchanged. QUASAR.md has a short note.
- Next: M-22 item 2 (Kasen on Renku's compositor family). Design first: a comparison note, docs/design/kasen-renku-compositor.md, against F-33, F-47 and GpuPresent v2, before any app_server code (app_server is protected). I'll post its outline and recommendation here before writing code.

## Status 2026-12-18 (local session): M-22 item 2, Kasen compositor design (PR #213)
- Design note `docs/design/kasen-renku-compositor.md` (PR #213, docs only; roadmap F-33 points at it). No app_server code yet.
- Finding: Renga's app_server already draws into a back buffer, but copies to the screen per invalidation, not per frame or at the retrace. Renku's paced compositor thread (#337) and page flipping (#454) are exactly M-30's tear-free drawing and work without window buffers. Renku's WindowBuffer/WindowShape (#331, #332) is the piece F-33 lacks. Renga's FrontCopy stays as the copy to the screen. F-47 fits: CPU backend first, GPU backend and direct scanout later with GpuPresent v2.
- Plan, one PR per phase (Architect-Approved, F-61 numbers each): (1) tear-free drawing on the existing back buffer, default on, safe mode plain; (2) window buffers and composition, off by default, off in safe mode; (3) effects, each its own switch in Appearance's reserved places; (4) decorator styles once DecorStyle.h is decided; (5) GPU backend with GpuPresent v2 after batch 20. Rotation and window previews stay options; previews only through CapturePrivacy.
- Q-K1: phase 1 changes default drawing for everyone (M-30 says default on). Recommendation: yes, after F-61 numbers show no regression. Working answer: yes.
- Q-K2: per-pixel transparency through a private call first; `B_TRANSPARENT_WINDOW` (top flag bit) in headers/os only by a later decision. Recommendation and working answer: private first.
- Q-K3: glass, wobble and the minimise animation (~2k lines) are taken, each behind its own switch, default off. Recommendation and working answer: take them.
- Next: phase 1 on branch batch/21-kasen-tearfree (protected, pushed under M-34), starting with the tearing check that fails on today's code.
- 2026-12-18 (local session): Kasen phase 1, tear-free drawing, is PR #214 (batch/21-kasen-tearfree, pushed under M-34, Architect-Approved). app_server copies the back buffer once per frame (retrace, or a timer at the mode's refresh rate). It is on by default, off in safe mode, with a Displays switch. The new front_copy.tearfree_* checks fail on the old app_server (205 copies for 200 fills) and pass now (2 copies). App server suites and largefont: 171/0; Control Panel: 51/0 (QEMU Tested). Next: page flipping (Renku #454 onto MultiOutput) and the host-side tearing check (M-30 items 2 and 5).
- 2026-12-18 (local session): auto mode now allows the M-34 pushes, so all the stacked branches are up with PRs: #215 renku-env (on #208), #216 bfs-index-keys (on #215), #217 renku-net (on #216), #218 renku-bt, #219 renku-audio, #220 renku-usb, #221 harness/program-exit-status, #222 infra/guard-main-target. Bodies carry Architect-Approved and the Protected paths list where needed. Nothing waits on a manual push any more.
- 2026-12-18 (local session): PR #214 has a second commit. QEMU's virtio-gpu driver copies the screen to the host every 20 ms, independently of app_server, which is the virtual form of tearing. It now releases a retrace semaphore after each copy, and the frame pacer presents right after it. The new check front_copy.tearfree_retrace fails with the old driver and passes now (QEMU Tested; default display 78/0, virtio 28/0).
  - Page flipping (Renku #454) is not taken: no QEMU driver can move the display (vesa's move_display returns an error, and framebuffer and virtio have none), so it could not be tested. It waits for real hardware (intel_extreme, radeon_hd).
  - The M-30 item 5 screenshot tearing check also needs a display that races; in QEMU only virtio did, and the retrace check above covers it. Recommendation: a small hardware test app (a moving bar, judged by eye or by camera) for the maintainer's machine. Working answer: I write it later in the batch, unless you say otherwise.
  - Known failure, not from this PR: multi.primary in displays_multi_test (--displays 2): Deskbar doesn't move to the new primary output (its frame reads 0,0-0,0). It fails the same way with ce/main's code. I'll look at it next.
- 2026-12-18 (local session): multi.primary explained: the renga-* images start with no Deskbar, so the test saw an empty Deskbar frame. displays_multi_test now starts the Deskbar itself (PR #223, test only; renga-raw --displays 2: 28/0, QEMU Tested).
- 2026-12-18 (local session): Kasen phase 2 is PR #224 (stacked on #214): RenkuOS's composited desktop, off by default, off in safe mode, Appearance tab. The transparent-window API is private (Q-K2). New harness option --composited and compositor_test. QEMU Tested: composited app_server suites 104/0, composited on two displays 39/0, plain runs unchanged. I followed RenkuOS's linear history, so phase 3's first effects (shadow and corner options, glow, see-through dragging, transparent windows) came in with phase 2, all behind their own switches. The 8 waiting branches the maintainer listed were already pushed (PRs #215-#222).

- 2026-12-19 (local session), M-35/M-36 status:
  - GPU item step 1 (interfaces) is PR #225: `GpuPresent.h` v2, the new client API `GpuSurface.h` (stubs until presentation) and syncobj driver fences for Quasar's GPU-side waits. QEMU Tested, 42 checks with 0 failed. Quasar's 2026-12-14 answers are recorded as agreed in gpu-stack.md.
  - M-36's Quasar parts are in QUASAR.md "Maintainer direction" (in the same PR).
  - The commitments table and the first reconciliation are PR #226 (`docs/COMMITMENTS.md`, 152 rows: 87 Not started, 10 In progress, 10 Built, 33 QEMU Tested, 0 Hardware Tested, 12 Done).
  - Next: GPU step 2 (render nodes for Renguin), then the Renga side of M-36 (detection offer, RengaPorts delivery, offline repository, build.txt).
  - STALE rows: 69, listed in `docs/COMMITMENTS.md`. The main ones are the batch 19 items (F-69 remainder, patch-removal pass), the batch 20 items (M-21 Linux-audio tests; Quasar's R-7 to R-15 Renga sides; USB on Devices and drivers), batch 21's snapping and tiling (M-17/M-24), F-38 and the Gamepads page (A-25).

- Q-26 (2026-12-19): nothing has merged to ce/main since 2026-12-14. 75 PRs (#150-#225) are open, many stacked 10 to 20 deep, so nothing from batches 19-21 can be Done or reach an image.
  - Recommendation: merge in stack order, starting with the batch 19 and 20 roots (#150, #151, #156, #158). I can write a merge-order list with each PR's gate results.
  - Working answer: I write that list next to the table and keep stacking meanwhile.

- Q-27 (2026-12-19): items with no batch.
  - Renguin R11 (V4L2 webcams), R15 (Steam launching a game), R16's WoW64/Proton part, the rest of R17 (native feel), and A-12's one-click Wine install were planned for batch 18 and appear in no later batch.
  - About 419 RenkuOS ledger rows (groups a-d, including 73 "option" rows) lost their batch when M-22 replaced those groups.
  - Recommendation: carry the Renguin items into batch 22. Treat the ledger rows not in M-22's list as "not planned" (kept in the ledger, revisited at each RenkuOS rescan) unless you name some.
  - Working answer: as recommended, recorded in the table.

- Q-28 (2026-12-19): carrying unfinished batch 19 and 20 items (F-69 remainder, the patch-removal pass, M-21's Linux-audio tests, USB on Devices and drivers, Quasar's R-7 to R-15 Renga sides) into batch 21 after the GPU steps, each with this reason: the GPU item and Kasen took priority under M-35 and M-22.
  - Working answer: yes. The R-requests go in with GPU step 3, where they belong.
  - Also: "Kasen phase 1" meant two things, M-17's snapping and tiling, and the tear-free drawing in #214. From now on, the compositor's steps are "Kasen compositor phases 1-5", and M-17/M-24's snapping and tiling is "Kasen desktop phase 1".

- 2026-12-19 (local session), GPU step 2a is PR #227 (stacked on #225), QEMU Tested 210/0.
  - Linux programs under Renguin now find GPU render nodes as on Linux: `/dev/dri/renderD<N>`, Linux device numbers, and DRM and NVIDIA requests passed only to those drivers' descriptors.
  - Harness images get a test render node without a GPU.
  - QUASAR.md says what Renguin expects of Quasar's nodes.
  - Next: 2b `/sys/class/drm`; 2c the device allowlist for confined sandboxes and its security review; then step 3, presentation.
  - Stale rows: unchanged since the 02:30 status (69 in `docs/COMMITMENTS.md`, PR #226).

- 2026-12-19 (local session), GPU step 2b is on PR #227, QEMU Tested (run 20261218-222931, renguin_test 191/0).
  - Linux programs find a GPU through `/sys` as libdrm and Mesa's loader do: `class/drm`, `dev/char/226:N`, and each render node linked to its PCI function's attributes (vendor, device, class).
  - Renguin learns the PCI function by asking the node for its bus id (DRM_IOCTL_GET_UNIQUE); QUASAR.md asks Quasar's node to answer it.
  - C-17 updated in `docs/COMMITMENTS.md` (PR #226).
  - Next: 2c, the device allowlist for confined sandboxes and its security review; then step 3, presentation.
  - Stale rows: unchanged (69 in `docs/COMMITMENTS.md`).

- 2026-12-19 (local session), GPU step 2c is on PR #227, QEMU Tested (run 20261218-234323, renguin_test 192/0; Manager suites 46/0 on renga-raw).
  - Sandboxed Linux programs (bubblewrap, Flatpak, Steam's pressure-vessel) can no longer open memory, disks, network devices, uinput, keyboards, mice or other sessions' terminals. They keep the basics, their own ptys, and the classes the Renguin Manager allows.
  - A fresh security review found four more routes (a device as ELF interpreter, seccomp/no_new_privs programs outside a namespace, a devpts race, a /proc/self/fd reopen). All four are closed in the same commit, and the tests fail with the check disabled.
  - C-17 updated in `docs/COMMITMENTS.md`. Next: step 3, presentation through GpuPresent v2.
  - Stale rows: unchanged (69 in `docs/COMMITMENTS.md`).

- Q-29 (2026-12-19): defaults for the sandbox device classes (Renguin Manager switches).
  - Recommendation: gamepads, sound and the graphics card on; cameras and video capture off. The kernel list is a second lock: bubblewrap gives a Flatpak a class only when the app's own permission asks for it, and games under Steam need the three.
  - Working answer: as recommended, shipped in PR #227.

- 2026-12-19 (local session), GPU step 3a is PR #228 (stacked on #227), QEMU Tested (run 20261219-003707, 49/0; run 20261219-003921 on renga-raw, appserver suite and largefont 183/0).
  - `GpuSurface.h` now works end to end, composited, with buffers in areas: a program shows frames in a view, and gets "presented", "discarded" and "released" events and release points. Quasar's Mesa WSI can be built against it now (QUASAR.md updated).
  - Next: 3b, full-screen scanout without a copy through the virtio-gpu accelerant, and GPU driver buffers through `copy_buffer()`.
  - The four-way sweep is due before #225-#228 merge (ServerProtocol.h and libbe changed).
  - Stale rows: unchanged (69 in `docs/COMMITMENTS.md`).

- 2026-12-19 (local session), GPU step 3b is PR #229 (stacked on #228), QEMU Tested (run 20261219-015407 with virtio-gpu, 29/0; two outputs 25/0; renga-raw appserver suite and largefont 184/0).
  - A full-screen program's frames now go straight to the display without app_server copying them, whenever nothing else is visible. A window appearing over it switches back to normal drawing at once (checked on screenshots).
  - Found and fixed an older virtio-gpu driver bug while in there: a second open of the device (for example a screen tool's) failed, and any close froze the display updates.
  - Next: driver buffers through Quasar's `copy_buffer()` (needs their driver), then 3c (overlay planes, per-output events, device loss).
  - The four-way sweep is due before #225-#229 merge.
  - Stale rows: unchanged (69 in `docs/COMMITMENTS.md`).

## Status 2026-12-19 04:10 EST: GPU stack sweep (C-17)
Four-way sweep `gpu21` (QEMU Tested) on batch/21-gpu-scanout at 640dc28d4c, the head of the whole GPU stack (PRs #225-#229):
- default: 1896/1896;
- `--smp 2`: 1895/1896;
- UEFI: 1893/1893;
- renga-raw: 2599/2599;
- selftest: passed.

The one failure was `virtio_sound.capture.phase2.record_cycles`: 3 overruns, where at most 1 is allowed. It isn't on KNOWN_FLAKY, and nothing in the stack touches audio. A retry with the same settings passed: run 20261219-035930, 85 checks, 0 failed, 0 overruns. It is reported on all five PRs and isn't added to the flaky list. Next: step 3c (scanout per output on multi-head virtio).

Stale rows: C-1 C-2 C-3 C-4 C-5 C-6 C-7 C-8 C-10 C-11 C-12 C-13 C-14 C-15 C-16 C-18 C-19 C-20 C-21 C-22 C-23 C-24 C-25 C-26 C-27 C-28 C-29 C-30 C-31 C-33 C-51 C-52 C-53 C-54 C-62 C-63 C-72 C-92 C-93 C-94 C-95 C-96 C-97 C-98 C-99 C-101 C-102 C-103 C-104 C-105 C-106 C-107 C-108 C-109 C-110 C-111 C-112 C-113 C-114 C-115 C-116 C-124 C-125 C-126 C-128 C-129 C-130 C-150.

## Status 2026-12-19 04:25 EST: GPU step 3c (C-17)
PR #230 (`batch/21-gpu-scanout-heads`, stacked on #229): app_server scans a GpuSurface out on each output when there are several, with one owner per head. A surface covering exactly one output is flipped on that output; windows on the other outputs leave it flipped; mirrored outputs are never flipped. QEMU Tested:
- `--displays 2`: 27/0;
- with displays_multi: 41/0;
- one output under virtio: 29/0;
- the appserver suite on renga-raw: 127/0.

On 3b's controller the new checks fail, as they should (run 20261219-040613). The driver and accelerant needed no change. Overlay planes, vblank events and device loss need Quasar hardware, and driver buffers come with Quasar. Next, from M-36 (Renga side): build.txt names the Quasar version, and the detection offer with its switch.

Stale rows: unchanged from the 04:10 status (C-1 to C-8, C-10 to C-16, C-18 to C-31, C-33, C-51 to C-54, C-62, C-63, C-72, C-92 to C-116 without C-100, C-124 to C-130 without C-127, C-150).

## Status 2026-12-19 05:00 EST: A-28 to A-30 received (late), merge plan
- **Late pickup.** I saw A-28, A-29 and A-30 only now, about five hours after they were posted: my hourly check looked only for `## M-` headers. It now reads every entry. A-29 and A-30 are being recorded in the commitments table as answered.
- **A-28, the dry run.** I simulated merging all 81 open PRs (#150 to #230) in stack order with `git merge-tree`, without touching ce/main.
  - Group 1 (#150, #151, #156, #158) merges cleanly.
  - 17 later branches conflict with their siblings, almost all in shared files: docs/THIRD-PARTY-IMPORTS.md, the roadmap, QUASAR.md, tools/renga/selftest, control_panel_ui_test.cpp, and fork.c for the RenkuOS stack. Their descendants are blocked until those are fixed.
- **How each group goes:**
  1. Build the merge locally (ce/main plus the group, as merge commits) and run the four-way sweep on it.
  2. Make the same merges on GitHub, one PR at a time, and check that ce/main's tree matches the swept tree exactly.
  3. Record it in docs/MERGE-LOG.md and post a status line.
- **Conflicting branches** get ce/main merged into them (no rebase, no force). Then the conflicts are resolved, their own suites are re-run, and they're pushed and merged.
- **Group 1's sweep** starts now.

## Status 2026-12-19 06:20 EST: merge group 1 (A-28)
- **First sweep.** The four-way sweep on ce/main plus #150, #151, #156 and #158, built locally, gave default 1890/1890, `--smp 2` 1890/1890, UEFI 1887/1887 and renga-raw 2596/2597.
- **The renga-raw failure** was `net_interface_race.cycles`, #158's own test: one whole-interface removal was refused for more than 1 s while three threads kept the interface busy. There was no panic. It also failed in 1 of 3 re-runs.
- **Fixed forward on #158** (114e9e5708, network stack, not a protected path): whole-interface removal now finds a busy interface, since `remove_interface()` already waits for it, and two removals can't both remove it. With the fix, 5 of 5 renga-raw runs pass with 0 refused removals.
- **Next.** The sweep on the fixed group 1 runs now. If it passes, the four PRs are merged on GitHub and ce/main's tree is checked against the swept tree. Nothing has been merged yet.

## Status 2026-12-19 09:10 EST: merge group 1 held by media checks on renga-raw (A-28)
- **The sweep on the fixed group 1 tree:** default 1890/1890, `--smp 2` 1890/1890, UEFI 1887/1887; renga-raw failed twice.
  - Run 070002: `driver.virtio_sound.errors` ("device stopped returning playback buffers") and the known-flaky `media_audio.route_click_free`.
  - Re-run 074311: `media_latency.normal_latency` (no playout detected), `low_latency_latency` (known-flaky) and `route_click_free` again.
- **Isolated runs pass.** The media suite alone passes twice (401/0 each), and so does a short selection with the tests that run before it (112/0). So the problem appears only late in a full renga-raw run.
- **The suspect** is the one media change since the 12-16 preview, which passed with #150 and #156: #156's 12-18 mixer commit 8189f66ec0 (pulse_server identity check). A renga-raw run with it reverted locally is running now.
- Nothing is merged yet. If the revert run passes, I'll fix #156 forward. If it doesn't, I'll bisect group 1 further.

## Status 2026-12-19 10:55 EST: M-37 passed to Quasar; A-31 recorded; merge group 1 still held
- **M-37:** passed to Quasar as high priority. It's in QUASAR.md's "Maintainer direction" and status line on #230's branch (77b8f091e1), and the watcher noted it in quasar:0 at 10:39. Quasar will post the kit's path, version and step count in its RENGA-STATUS.md, and I'll relay it here. Commitments row C-156.
- **A-31:** row C-155 (defaults, per-app overrides, ask on first use, reset, CLI, tests). Scheduled in batch 21 after the A-30 carry-overs.
- **Merge group 1** is still unmerged. The renga-raw media failures come only with #156's newest test, `media_pulse_identity_test`, in the full run:
  - with it, 2 of 2 full runs fail;
  - with it reverted, or the run made without it, 2 of 2 pass (2594/0 each);
  - short selections that include it pass (110/0), so the failure needs most of the long run.
  A third full run with an added cleanup check (the child's stream and team are gone) is running.
  One lead: the mixer's new pulse_server check reads the file system while holding the mixer core lock. If the run fails again, I'll fix #156 forward by moving that check out of the lock, then re-run.

## Status 2026-12-19 14:10 EST: M-38 to M-44 received and recorded; merge group 1 sweep resumed
- **Hardware findings recorded.** All 17 entries (M-38 to M-44 with addenda) are read and recorded as hardware results from your PC, commitments rows C-157 to C-171. Order, after merge group 1 (M-35: finish the current piece first):
  1. the mt7921e KDL (C-162, high);
  2. DriveSetup's real-disk Apply flow and dual-boot protection (C-158, high, data safety);
  3. the installer and DriveSetup readability fixes and their double review (C-157, C-159);
  4. Linux menus' ghost borders (C-163);
  5. the rest as scheduled in the rows.
- **Quasar (M-37, M-42):** M-42 and addenda 1-8 are in QUASAR.md "Maintainer direction" at the top, as highest priority (#230's branch). The reports Quasar's folder was missing are now in C:\Quasar\reports\ (the collect reports and the three runs zips).
- **Question: C:\Renga\reports\ can't be read from WSL** ("Permission denied", mode d--x--x--x from Windows). Working answer: I use the copies on the relay (the hwcheck .txt and .tar.gz) for now.
  - Could you give your Windows user read and write on that folder? Folder properties, Security, Edit, Full control.
  - Or put Renga's files in C:\Quasar\reports\renga\, which works.
- **Merge group 1** (#150, #151, #156, #158): default and `--smp 2` passed. The UEFI and renga-raw legs are running now; the gate resumed after the restart. Nothing is merged yet.
- **Note:** the restart after your reboot left five empty git objects (a write cut off). They were restored from GitHub, and the repository check is clean.

## Status 2026-12-19 14:25 EST: after the 13:37 reset (M-42 addenda 9-11)
- **Nothing lost on Renga's side.** The reset cut off a git write: five empty loose objects. They were moved aside and fetched back from GitHub, and `git fsck --connectivity-only` is clean. All worktrees read cleanly, and no build outputs were written at the reset. The sweep that was starting resumed from its passed legs.
- **Quasar:** the reports copied to C:\Quasar\reports\ match the relay's copies. Addenda 9 to 11 are in QUASAR.md (the resets may be the platform; clean GPU teardown at shutdown; a GPU reset at load after an unclean boot; check its own trees).

## Status 2026-12-19 14:05 EST: merge group 1 is on ce/main (A-28)
- **Merged:** #150 (upstream Haiku merge, 1e3dbbef1f), #151 (Renguin syscall coverage, 88be1aab5a), #156 (Linux audio R10 part 1, 60cd2f0af1), #158 (network interface race, 47bd17e77e). GitHub merge commits, one at a time.
- **Sweep on that exact tree:** default 1890/1890, `--smp 2` 1890/1890, UEFI 1887/1887, renga-raw 2598/2598, selftest passed. ce/main's tree after the merges equals the swept tree (eaef8f9b63).
- **Merge log** (docs/MERGE-LOG.md on docs/commitments): records the two fixes made on the way (#158's starving removal, #156's cleanup check) and the unexplained renga-raw media failures, which are recorded on #156.
- **Important for C-162 (the mt7921e KDL):**
  - "illegal usage of GetUnchecked" is upstream's new check (42849aa102), now on ce/main through #150.
  - It catches a race in the network stack's `socket_acquire()`: a reference taken after the last one went, which brings back a socket being deleted. Before #150 that was a silent use-after-free; on your PC a speed test hit it.
  - The fix (an atomic acquire) and a regression test are written. They get tested, then merged right after this as a fix PR, before group 2.
  - Upstream Haiku has the same code, so you may want to report it in your own words.
- **Stale rows** (computed from the table): C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 to C-31 C-33 C-51 to C-54 C-62 C-63 C-72 C-92 to C-99 C-101 to C-116 C-124 to C-126 C-150.

## Status 2026-12-19 15:00 EST: C-162 (the mt7921e KDL), PR #231
- **PR #231** (fix/net-socket-acquire) fixes two network stack races on the receive path, which a device's consumer thread runs:
  1. **`socket_acquire()` could take a reference to a socket already being deleted.** Upstream's new check (in ce/main since #150) turns that into "illegal usage of GetUnchecked", so it is the likely cause of your KDL. The photo has no stack trace, and QEMU has not hit this window (a few instructions wide), so this part is a fix by reading the code, not by reproduction.
  2. **A connection reset arriving while the connection is being accepted removed the socket from its listener's list twice.** The new regression test found this one. On the old code it stops the kernel in 5 of 5 runs at 2 or 4 CPUs; with the fix it passes at 1, 2 and 4 CPUs. A speed test, with its many short connections, could plausibly hit this one on your PC too.
- **Upstream Haiku** has both races, if you want to report them in your own words.
- **Next:** PR #231 merges after its four-way sweep (running now), before merge group 2.
- **A request for the next KDL on real hardware:** if the debugger prompt (kdebug>) is still up, please type `bt` and photograph the stack trace. That tells exactly which path it was.
- **Stale rows** (computed from the table): C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 to C-31 C-33 C-51 to C-54 C-62 C-63 C-72 C-92 to C-99 C-101 to C-116 C-124 to C-126 C-150.

## Status 2026-12-19 17:10 EST: #231 (the mt7921e KDL fix) on ce/main; group 2 sweeping
- **Merged:** #231 is merged (395bbedddd) after its four-way sweep: default 1892/0, `--smp 2` 1892/0, UEFI 1889/0, renga-raw 2600/0. In renga-raw, the known-flaky `media_audio.route_click_free` failed once and passed on its retry. ce/main's tree equals the swept tree. Whether your PC's KDL is gone still needs a hardware test with the next image.
- **Group 2 (23 PRs):** the trial merge is built (infra/merge-group2), and its sweep is running.
  - Nine of the PRs are stacked on other PRs. I retarget each one to ce/main just before merging it, in stack order.
  - Remote branches are not deleted.
- **Stale rows** (computed from the table): C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 to C-31 C-33 C-51 to C-54 C-62 C-63 C-72 C-92 to C-99 C-101 to C-116 C-124 to C-126 C-150.

## Status 2026-12-19 20:50 EST: merge group 2 is on ce/main (23 PRs)
- **Merged one at a time, in stack order:** #152 #157 #159 #161 #162 #164 #168 #189 #197 #198 #199 #200 #201 #203 #204 #205 #206 #207 #208 #209 #213 #221 #223.
  - The stacked PRs were retargeted to ce/main just before each merge. No branches were deleted.
  - ce/main's tree after the last merge equals the swept tree (0f7c649bb5).
- **Sweep merge-group2c on that tree:** default 1923/0, `--smp 2` 1923/0, UEFI 1918/0, renga-raw 2647/0, selftest passed, no retries.
- **Fixed on the way** (on the PR branches, before merging):
  - #157: an Alpine pin had gone stale (busybox-static r32 to r35), so no image could build.
  - #152: the new benchmark limits apply on one CPU only. At `--smp 2` each wake-up crosses CPUs; that is not a regression.
  - #162: the new Displays test has nothing to test when UEFI's framebuffer offers one mode.
- **Next:** 18 PRs conflict with the new ce/main (#153 #154 #155 #160 #163 #165 #166 #167 #176 #194 #210 #211 #212 #214 #218 #219 #220 #222), and 35 more are stacked on them. For each: merge ce/main into the branch, resolve, run its suites, push. Then they merge in groups with a sweep each. #226 (commitments) goes last, then the image (C-154).
- **Stale rows** (computed from the table): C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 C-22 C-23 C-24 C-25 C-26 C-27 C-28 C-29 C-30 C-31 C-33 C-51 C-52 C-53 C-54 C-62 C-63 C-72 C-92 C-93 C-94 C-95 C-96 C-97 C-98 C-99 C-101 C-102 C-103 C-104 C-105 C-106 C-107 C-108 C-109 C-110 C-111 C-112 C-113 C-114 C-115 C-116 C-124 C-125 C-126 C-150

## M-45 handled (2026-12-20 04:45 UTC)
- **Passed on to Quasar:** M-45 is now at the top of QUASAR.md's "Maintainer direction", on batch/21-gpu-scanout-heads (#230), the branch its watcher follows. The commit there is the nudge.
- **Quasar's order:** a clean teardown and the at-load check; kit v4, proved in QEMU and the build VM; R-30 against the fork() fix and the M-27/M-36 items; then channel-timeout and RC logging. The kit on C: stays current.
- **Renga meanwhile:** merging the PR backlog into ce/main for the next image. Groups 1 and 2 and #231 (the mt7921e KDL fix) are merged; 15 conflicting PRs are resolved so far. As you decided this evening, there is no interim image: the next one carries the whole backlog, including the GPU stack PRs, for your Linux gaming tests.

## Q (2026-12-20 07:10 EST): merge the remaining 46 PRs through one integration branch? (A-28)
- **Where things stand:**
  - The 18 PRs that conflicted with ce/main after group 2 are resolved and pushed; each merges cleanly on its own.
  - Group 3 (#153 #154 #163 #177 #194 #211 #212, which also merge cleanly in sequence) is being swept now.
- **The problem:** the other 46 PRs conflict with each other once their siblings are in.
  - **Control Panel stack, #169 to #196:** it sits on #167's branch from before ce/main was merged into it.
  - **Sibling collisions:** the four import-table PRs; the five selftest PRs, which each add a check 9; and the GPU stack #225 to #230 (QUASAR.md, RenguinView.cpp, ce-test.py).
  - Merging them one at a time (A-28) means, for each, merging in its parent or ce/main again, resolving and re-running its suites: about 35 rounds of about 20 minutes, plus a sweep per group. One to two days.
- **Recommendation:** one integration branch, infra/merge-batch21-rest.
  - **How:** it merges every remaining PR head in stack order with `--no-ff`, resolving each conflict once and keeping both sides' work, as in phase 3 so far. It runs the four-way sweep once and gets its own PR, merged with a merge commit.
  - **What stays the same:** each PR's head commit becomes part of ce/main, so GitHub marks every PR as merged on its own. The history keeps every branch and commit, and MERGE-LOG lists every PR and its protected paths.
  - **The cost:** single-PR granularity for reverts. A bad piece would be fixed forward or reverted by its own commits, not by one merge commit per PR.
- **Working answer until you decide:** I continue the A-28 way, group by group. If you approve the integration branch, I switch to it for whatever is still open at that point.
