# Answers from the maintainer

## M-1 (2026-11-27 19:58 UTC, from the cloud session: the maintainer's HaikuPorter setup)
On his Renga machine the trees are ~/ports/haikuports (HaikuPorter's TREE_PATH) and ~/ports/RengaPorts. HaikuPorter reads only the haikuports tree, so a RengaPorts recipe is copied over it before building, and a stale work directory must be deleted or the new patches are skipped. Home is /boot/home (not /home/<user>). Built packages land in ~/ports/haikuports/packages. Write native-build instructions in this form:
  cd ~/ports/RengaPorts && git fetch -q origin && git checkout <branch>
  cp -r <category>/<port>/. ../haikuports/<category>/<port>/
  cd ../haikuports && rm -rf <category>/<port>/work-<version>
  haikuporter -j12 --get-dependencies <port>-<version>
Test by extracting into ~/<name>test (package extract -C) and LIBRARY_PATH; publish with tools/update-repo.sh from ~/ports/RengaPorts (switch back to main first).

## A-1 (2026-11-27 20:03 UTC)
Done: the maintainer added the allow rule for the PR merge call. Merge reviewed PRs as planned.

## A-2 (2026-11-27 20:03 UTC)
Not on his PC for now. Build it yourself: with KVM, boot a Renga VM (QEMU, KVM, several cores and enough RAM, a disk image large enough for WebKit, user-mode networking) and run HaikuPorter natively inside it (VENDOR="Techniix", ALLOW_UNTESTED="yes", no -S), first for haikuwebkit 1.10.0-102, then as the standard way for every package that must be built on Renga (Mesa included; the Mesa cross-build time-box is no longer needed). Test what can be tested in QEMU, publish with tools/update-repo.sh when it passes, and ask him only for the hardware test (a short list via status.md). Write the VM build procedure into docs/claude/build-and-release.md.

## A-3 (2026-11-27 20:03 UTC)
He wants the local session to run as autonomously as the cloud session did: you are the architect. Push the guard worktree fix yourself as a PR with the exact Architect-Approved line, after your fresh review subagent passes it, and merge it; the same holds for any protected path (tools/renga, harness core, kernel, build/jam ...): design in the PR, regression test shown failing on the old code, independent review subagent, then merge. Ask him only for direction, for decisions that are hard to undo, or for hardware tests. If a local permission setting still blocks a command you need, ask once in questions.md with the exact allow rule to add.

## A-4 (2026-11-28 20:05 UTC)
Order A, with two changes: Renguin comes first after the maintenance pieces, and Wi-Fi goes in. Batch 16:
1-3 as proposed (UEFI stall timer, runtime_loader/TLS hardening, build hygiene).
4. Linux Chromium usable in a window (your item 7, moved up): multi-process Chrome in a normal window, browsing, video, downloads, no crashes; plus whatever else makes Renguin apps feel reliable day to day (AppImage, Flatpak apps, the Debian root). He wants Renguin working better; ask him for a hardware Chrome test on the batch 15 image if it helps, via status.md.
5. Wi-Fi (MT7922, from the batch 14 hand-over): prefer 5/6 GHz for a same-SSID mesh, the AMPDU-RX reorder/latency stalls (22.7/29.8 Mbit/s, 264 ms loaded ping on his machine), hardware CCMP, and fixed counters; do what QEMU and code review allow, then a hardware test list (lkpictl wifi-stats + a speed test).
6. onward: your items 4, 5, 6, 8 (installer pages, boot menu, Renga Depot part 2, Tracker/Deskbar).

## A-5 (2026-11-28 23:18 UTC)
A: the real Chromium sandbox (namespaces + seccomp-bpf with SIGSYS in the Renguin module), which also unblocks sandboxed Flatpak.

## M-2 (2026-11-28 23:18 UTC)
The maintainer wants a full-featured, polished Renguin. Plan: finish batch 16 as ordered, then make batch 17 (and 18 if needed) Renguin-only. Before batch 17 starts, write a short Renguin completion plan in docs/design/ (what "full featured" means as a checklist with an acceptance test per item, the order, and a rough size), and post its summary as a Q in questions.md for his OK. It should cover at least: the sandbox (namespaces, seccomp-bpf) and sandboxed Flatpak; Chromium fully working with its sandbox; i386/multilib and the Steam client launching a game; Wine/Proton under Renguin; ptrace (debuggers), sysfs/udev enumeration, evdev gamepads, V4L2 webcams, PipeWire/Pulse audio; Linux apps that feel native (GTK/Qt themes, file dialogs, Open with, icons, Deskbar/Switcher, HiDPI); Renguin Manager polish (a GUI and switch for every feature); syscall coverage per COVERAGE.md; and performance (startup time, futex/epoll costs). Kernel work in reviewed, separately tested steps, each with regression tests; QEMU Tested vs Hardware Tested kept apart; hardware test lists through status.md between steps.

## A-6 (2026-11-29 00:20 UTC)
Q1: A (the plan and order in docs/design/renguin-completion.md: batch 17 foundations, batch 18 features; Proton, coverage and performance may move to batch 19 if 18 runs long). Q2: b in batch 19 (GPU for Linux programs: DRM render node plus Vulkan through Quasar, F-35/F-47), with batches 17-18 on software rendering meanwhile. Proceed with all steps including the namespace steps; no further approval needed for them.

## M-3 (2026-11-29 14:20 UTC)
The maintainer noticed that using HaikuPorter on his machine seemed to replace some of Renga's work (details to follow if he has them). Make sure nothing is lost or mixed up when HaikuPorter is involved, on his machine and in the build VM:
1. Audit now: compare RengaPorts (recipes on main, packages on the packages branch) with what the batch 16 image ships and with HaikuPorts' current versions. List any Renga package (revision 100+, or a Renga patch) that was replaced by a stock HaikuPorts build or a lower revision anywhere (published repo, image, build VM), and restore it. Check the image's package list for stock packages that should be Renga builds.
2. Guard tools/update-repo.sh (RengaPorts): refuse to publish a package whose version/revision is lower than or equal to the one already published unless --force, refuse packages whose recipe is not in RengaPorts main, and refuse a vendor other than Techniix; print what it replaces.
3. Build VM: RengaPorts recipes must always win over HaikuPorts ones (overlay order checked by a script, not by hand); a build that resolves a Renga-patched port to the stock recipe fails loudly. Stale work directories are cleared before each build.
4. On a Renga system, HaikuPorter's --get-dependencies and pkgman must never replace Renga's own system packages (haiku, haiku_devel, Renga-revision packages) with HaikuPorts ones: check the repository priorities shipped in the image (RengaPorts above HaikuPorts), and add a harness check that `pkgman install` of a HaikuPorts package with a same-named Renga package installed keeps the Renga one.
5. Write the safe procedure into docs/claude/build-and-release.md, report what the audit found in status.md, and regression tests where practical.

## A-7 (2026-11-29 17:00 UTC)
A: the system is updated only by installing a new image, and the Renga repository carries no system packages; B later with Renga Depot's "Update all with restore points" plus a harness check that updates the previous image to the new one.

## M-4 (2026-11-29 17:00 UTC)
Make an accidental swap impossible, not just unlikely: the package tools must know a Renga package from a Haiku/HaikuPorts one and guard the boundary. Design it (note in docs/design/), then implement and test:
- Identity: a Renga package is recognised by something it carries, not by its version number (vendor Techniix and/or the existing `renga >= 1` requirement, or a dedicated provides such as `renga_package`); system packages built by the Renga image are marked the same way.
- Guard in the solver/commit path (libpackage/libsolv glue and package_daemon), so it covers pkgman, HaikuDepot/Renga Depot and HaikuPorter's --get-dependencies alike: a transaction that would replace or remove a Renga package with a non-Renga one is refused by default with a clear message naming each package and both sources; an explicit override (pkgman flag such as --allow-non-renga, a confirmation dialog in Renga Depot) lets an expert proceed, and a restore point is created first.
- Visibility: pkgman's transaction list and Renga Depot mark each package's origin (Renga / Haiku / HaikuPorts / other), and Renga Depot shows a warning badge on foreign replacements.
- A switch in the GUI (on by default) per the standing rule.
- Harness checks: a HaikuPorts package with a higher version than an installed Renga package is not taken by `pkgman update`; the override works and makes a restore point; HaikuPorter --get-dependencies cannot replace a Renga package.
Kernel-free, but libpackage/package_daemon are system components: design note, review subagent, regression tests failing on the old code.

## M-5 (2026-11-29 18:35 UTC)
Add a roadmap item (new F-section, decisions-log row dated today): native Linux/BSD-style system APIs for Renga programs, to make future ports easier, extending what 3rdparty/ce/PORTING.md already lists (epoll, inotify, signalfd, memfd, eventfd, timerfd ...). Approach:
- Evidence first: survey HaikuPorts recipes and patches (and the ports Renga cares about: Chromium, OBS, WebKit, Mesa, SDL, ffmpeg, Wine) for the APIs most often patched out or emulated on Haiku; rank by how many ports they would unpatch. Candidates to check, not a commitment: pidfd_open/pidfd_send_signal, getrandom, statx, copy_file_range/splice/sendfile, accept4/pipe2/dup3 gaps, sendmmsg/recvmmsg, fallocate/posix_fadvise, sched_setaffinity and CPU sets, mremap, process_vm_readv, renameat2/openat2, a /proc-like view, robust process-shared mutexes, futex-style waits.
- Share implementation with Renguin where the kernel work overlaps (pidfd, namespaces, seccomp, /proc) so it is built once; schedule those pieces alongside batches 17-18 and the rest as its own batch after 18 (before or after the GPU item, your call, say which in the plan).
- Rules: add-only ABI, Renga headers with feature macros so stock-Haiku builds are unaffected, each API documented in PORTING.md with a test, and the upstream-unacceptable parts kept clearly Renga-only.
Post the ranked list and the proposed schedule as a Q for his OK before implementing the non-overlapping part.

## M-6 (2026-11-29 18:45 UTC)
Standing rule (record it in the decisions log and CLAUDE.md's rules section via the usual PR): don't write system features from scratch when existing open-source code can be adapted. For every new API or subsystem (M-5's native APIs, Renguin's namespaces/seccomp/ptrace/procfs, drivers, tools), first look for an implementation to build on: FreeBSD (kernel and its Linuxulator), OpenBSD/NetBSD, illumos, musl, libraries such as epoll-shim or libinotify-kqueue, Linux, existing Haiku ports. State in the design note or PR what was reused, from where (repository, commit, path) and why, or why nothing suitable existed.
Licences: keep the kernel and system libraries under licences compatible with Haiku's MIT code. Prefer MIT/BSD/ISC sources; CDDL only file-by-file; GPL code (most of the Linux kernel) only where it is already allowed today (separate modules such as LinuxKPI drivers under their own licences), never copied into the MIT kernel core or headers. Keep the original copyright headers, add a third-party notice, and list each import in a licences file. When the licence situation is unclear, ask in questions.md before importing.

## A-8 (2026-11-29 19:45 UTC)
A: the Renguin-overlapping native APIs in batches 17-18 as planned, then the native-API batch as batch 19 (before the GPU item, which becomes batch 20), followed by the pass removing now-unneeded patches.

## A-9 (2026-11-29 19:45 UTC)
All four recommendations: (1) B, replace server-decoration.xml with the MIT xdg-decoration protocol (keep the LGPL file with a notice only until that lands); (2) A, accept mt76's BSD-3-Clause-Clear in its separate driver module and correct the labels; (3) A, replace sys/rtprio.h with a small MIT header of our own; (4) A, keep the XInput device table with a note of its source.

## A-10 (2026-11-29 23:50 UTC)
B: keep GTK 3's Renga tab. Describe KDE's server-decoration protocol in Renga's own MIT XML (only the interface, request, event and enum names and numbers needed for wire compatibility; no KDE text), implement it again in the compositor alongside xdg-decoration, and add a regression test in which a GTK 3-style client requests server decoration and gets Renga's tab. List it in docs/THIRD-PARTY-IMPORTS.md (or the licence notes) as an independent description of an interface. Then merge PR #85 with its early-close fix.

## M-7 (2026-12-04 02:20 UTC)
Continue autonomously and do not stop to wait for me; I will review progress thoroughly in a few days. Keep going through batch 17, then 18 and on in the planned order. When a question comes up, post it in questions.md with options, a recommendation and a default, then carry on at once with the recommendation as the working answer; do not wait on the reply. For a decision that cannot be undone, keep it out of ce/main (branch or parked PR), take the reversible path, and move on to the next piece rather than idling. Hardware-only checks are listed for me and do not block QEMU-tested work. Keep status.md current, with a line at least every few hours.

## M-8 (2026-12-04 02:25 UTC)
The 5-hour usage limit must not stop the work either. If nothing like this is in place yet, set up a keep-alive outside Claude itself: a small script (for example ~/renga/keepalive.sh, not committed to the tree) running in its own detached tmux window (`tmux new-window -d -t renga -n keepalive 'bash ~/renga/keepalive.sh'`). Every few minutes it reads the Claude pane (`tmux capture-pane -p -t renga:0`). When it sees the usage-limit message, it parses the reset time, sleeps until a couple of minutes after it, then sends `continue` (`tmux send-keys -t renga:0 'continue' Enter`). It must never send keys while Claude is working or waiting on a permission prompt, and it logs what it did to ~/renga/keepalive.log. Test it once against a captured sample of the limit message, then post a status line saying it is running and what it matches. The weekly limit still needs me: `/login` to the Console account, then `continue`.

## A-11 (2026-12-05 09:02 UTC)
All three recommendations: (1) A, one native PipeWire per user with a Haiku Media Kit plugin; (2) A, native XWayland built in RengaPorts, started by the compositor on demand; (3) A, no offline copy of the Steam bootstrap in the harness; R15 checked on hardware plus a QEMU check that the bootstrap starts.

## A-12 (2026-12-13 20:25 UTC)
Q-12: A. Wine stays optional: not in the renga-* images, one-click install from the Renguin Manager with its size shown, tested through the harness's extra-package path.

## M-9 (2026-12-13 20:25 UTC): importing from the RenkuOS fork (standing rule)
RenkuOS (github.com/RenkuOS/Source, branch main; another AI-assisted Haiku fork since 2026-09, about 1,000 merged PRs) has drivers, fixes and hardening Renga lacks. Use it as a source under M-6, with these rules. The goal is a more usable, stable and complete Renga: nothing Renga already does better may be replaced, and nothing may regress or be lost.

Rules (add to section 1.2 of the roadmap and to the hand-over as a standing rule, and to the decisions log with today's date):
1. Compare before taking. For every candidate, first write down what Renga (ce/main) and current upstream Haiku already have for the same thing: features, fixes, tests, settings. Take Renku's change only where it adds something Renga lacks or fixes a bug Renga still has. Where Renga's code is already better, take only the specific missing fix, ported into Renga's code, or skip it. Record the comparison and the decision for every candidate, including skips and their reasons.
2. Never replace a Renga component wholesale. Components Renga has improved (for example LinuxKPI Wi-Fi, Renguin, the Wayland compositor and app_server changes, the package guard, KDL keyboard and unattended restart, packagefs rollback, the AF_UNIX and VFS fixes, the harness) keep their behaviour; Renku code is merged into them, not swapped for them.
3. Alternatives coexist. Where Renku offers a second way to do something Renga already does (first case: OpenBSD mwx(4) MediaTek Wi-Fi beside Renga's LinuxKPI mt7921/mt7922 driver), add it as an option, not a replacement: the better-tested path stays the default, the alternative gets an on/off setting in a GUI (add-only, "advanced customization, easy to find"), and only one driver binds a device at a time.
4. No regressions. Each import piece: the suites for the changed paths plus the full four-way sweep at the batch end, the ABI check (no removed symbols), largefont for UI paths, and a regression test for each fix, shown failing on the old code where practical. Any existing check that fails blocks the merge; failed tests are never dropped silently.
5. Provenance and licences. Cherry-pick with `git cherry-pick -x` (original author kept), or port by hand with the Renku commit named in the message. List every import in docs/THIRD-PARTY-IMPORTS.md (Renku commit, licence, what it adds, the Renga comparison). Licences per M-6 (MIT/BSD/ISC fine; CDDL file by file; GPL only in separate modules). If a Renku commit is itself an upstream Haiku commit, take it from upstream instead.
6. Protected paths (kernel, boot, runtime_loader, app_server, drivers, headers) follow A-3: design, independent review, `Architect-Approved: yes`.
7. Hardware. New or changed drivers go on the maintainer's hardware list; results stay "QEMU Tested" until a real machine confirms them.
8. Keep a ledger: docs/design/renku-imports.md, one row per candidate (Renku commit or PR, area, Renga equivalent, decision: taken / merged into ours / skipped and why, Renga PR, tests), plus the last Renku commit scanned. Rescan Renku from that commit at the start of every batch.
9. No posting to Renku's or Haiku's trackers; upstream reports stay the maintainer's own (as for Haiku).

Placement in the batches (the architect may refine the order within these limits and record it):
- Batch 18: finish as planned. Add one last piece before the sweep: the first Renku scan and comparison, written into docs/design/renku-imports.md (no code), with a ranked list.
- Batch 19: Renku import pieces run beside the native-API pack, low risk first:
  (a) bug fixes in shared code: kernel (thread_suspend prepare/block race, send_signal_to_thread unsuspend, unlock_memory_etc wiring race, slab depot wait on free, malloc pool scaling), NVMe (reset on command timeout, APST quirk, I/O queue failure), ACPI EC queue, file-system hardening (btrfs, xfs, ntfs, fat, FAT UTF-8 names), network buffer bounds;
  (b) USB and audio: xHCI (controller removal, hub recovery, ESIT payload, isochronous), usb_disk, usb_audio, HDA, multi_audio and media_server device handling;
  (c) app_server and input_server hardening (bounds and owner checks on client data), merged into Renga's app_server;
  (d) new capability: Bluetooth HID with stored bonds, UVC webcams, amd_acp and other drivers Renga lacks, and mwx(4) as the optional second MediaTek Wi-Fi driver (rule 3).
- Batch 20 (GPU): before designing the Quasar/GPU item, study Renku's vendor-neutral GPU interface in radeon_hd (RADV and Zink on it) and VK_RENKU_surface, and the third-party renku-gpu project (NVK), licences first; take the design or code only where it fits rules 1-3.
- Every later batch: the Renku rescan is its first piece.
