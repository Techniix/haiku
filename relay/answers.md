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

## M-10 (2026-12-13 21:10 UTC): partner sessions build on Renga's work; durable records
The maintainer will restart the partner sessions (Quasar first, then OBS and Chromium). They must not miss anything Renga already has, must not re-implement it, and must not work around a missing kernel or system feature that Renga can provide. Every rule and decision must be written where the next session (or this one after a context compression) will read it. Checked from the cloud on 2026-12-13: Mesa 26.3.0-102, mesa_eglvnd, mesa_lavapipe and libglvnd 1.7.0-101 are pinned in the renga-* images (d1ebd2e0), but docs/partners/QUASAR.md was last updated 2026-11-27 and still says Mesa 26.3 is "not built yet"; Quasar's own branch `renga` has been idle since 2026-11-20; OBS.md was last updated 2026-11-21; A-11, A-12 and M-9 (Renku) are not yet in the roadmap; the roadmap header still says "Last updated: 2026-11-14".

Do, as one docs PR as soon as the current piece allows (before the batch 18 sweep):
1. Catch-up entries in every partner note (QUASAR.md, OBS.md, CHROMIUM.md): one dated "Catch-up since your last round" entry that lists every Renga change since that partner's last answered round that it can use or that replaces one of its workarounds, each with commit, image, PORTING.md section and what the partner should drop or change. For Quasar at least: Mesa 26.3.0-102 and libglvnd in the images (drop its own Zink, libglvnd and libEGL_mesa; NVK goes in as an add-on package beside Renga's Mesa, never as a replacement, because the M-4 package guard refuses replacing a Renga package); native futex() and robust mutexes (its R-3; status of #144); syncobj module, linux-dmabuf v4 and drm_syncobj in the compositor; MultiHead.h v2 and what app_server now uses; the Wayland compositor, Xwayland, and how Linux programs (Chromium, Steam/Proton, Flatpak) will reach the GPU (the batch 20 GPU item, /dev/dri through Renguin); crash reports and kdl_unattended_restart; the VMCache vtable note; Renku's GPU interface study planned for batch 20 (M-9). Set each note's Status line honestly.
2. A request status table in each partner note: every open request (Quasar R-1..R-20, OBS O-n, Chromium R-n) with its Renga status (landed with commit and image / scheduled in batch N / needs the maintainer's decision / declined with reason). Keep it current in every PR that changes one.
3. A standing coordination rule, added to docs/claude/partners.md, the roadmap's section 1.2, the hand-over and CLAUDE.md: (a) a partner session first checks Renga's PORTING.md, the feature register and its partner note before building anything; (b) a missing or wrong Renga interface (kernel, app_server, accelerant, libroot, Media Kit, Renguin, packaging) is never worked around: the partner files a request (marked BLOCKER when it blocks), may attach a patch, and Renga's architect designs and lands it, or answers within the current batch with a date; (c) a temporary workaround is allowed only when the maintainer agrees, and it names the request number and is removed when Renga lands the fix; (d) the same applies in reverse: Renga does not re-implement what a partner owns (Quasar owns the NVIDIA kernel driver, NVK and its WSI; Renga owns the vendor-neutral interfaces, app_server, the compositor, Mesa packaging and Renguin).
4. Joint design for the batch 20 GPU item: before code, write docs/design/gpu-stack.md with Quasar's side named, covering the accelerant/GpuPresent path, the Vulkan surface (Quasar's RengaWsi vs Renku's VK_RENKU_surface, see M-9), /dev/dri render nodes for Renguin programs, syncobj, multi-head, video (Vulkan Video, the Media Kit back end), and which pieces are Quasar's and which Renga's. Post it to Quasar's note as a request for review.
5. A PR gate in renga-guard (warning first, then failure once it works): a PR that changes a port-visible interface (headers/os, the paths PORTING.md lists, accelerant or app_server protocol, package names or pins) must also change PORTING.md and add a dated entry to the affected partner notes.
6. Durable records (memory across compressions and sessions): every relay A-n/M-n becomes a dated decisions-log row in the roadmap and, if standing, a rule in section 1.2 and the hand-over, in the same batch it arrives (now: A-11, A-12, M-9, M-10). Keep the roadmap header current. Keep the hand-over's "continue from here" current after every merged piece, not only per batch, so a compressed or new session resumes from it. Add to CLAUDE.md's "Where to find what": the partner notes and request tables, docs/design/renku-imports.md (M-9), docs/design/gpu-stack.md, and "relay rules are mirrored in the roadmap section 1.2; the relay is transport, not the record". Add a CLAUDE.md line: before designing anything, search PORTING.md, the register, docs/design and THIRD-PARTY-IMPORTS.md for an existing implementation, and say in the brief what was found.
7. Then tell the maintainer on the relay that the partner notes are READY, so he can start the partner sessions with the new prompts from the cloud session.

## A-13 to A-17 (2026-12-14 09:35 UTC): the maintainer accepts every recommendation
- A-13 (Q-13): the working answers stand: Quasar R-7, R-8, R-9 (shutdown hook), R-10, R-11, R-12, R-13 and R-15 in batch 20 with the GPU stack; OBS O-14 and O-15 in batch 19; Chromium camera through a Media Kit back end, device enumeration through Haiku's own APIs.
- A-14 (Q-14): A. The security fixes first (#149), then the full upstream merge as batch 19's first piece (merge commit, conflicts resolved toward Renga's components), then an upstream merge every batch.
- A-15 (Q-15): A. Accept the 50 private and BPrivate symbol removals. The maintainer approves the renga-abi-check change: a list of accepted removals, each with its reason, reviewed like any protected-path change. This relay entry is his approval for that tool change.
- A-16 (Q-16): A. The maintainer approves the renga-guard change: `git diff --check` skips files whose content is identical to the upstream branch's (haiku-upstream/master); every other file is checked as before. This relay entry is his approval for that tool change.
- A-17 (Q-17): A. Renguin also claims fully static ET_EXEC programs (no PT_INTERP, no PT_DYNAMIC) started from native teams, after R19, with a regression test; B (documentation) meanwhile.
Batch 18's PRs passed the sweep: merge them in the stated order (#144, #147, #148, #146, #149) as soon as their reviews allow, #147 first if it is ready, so the partner sessions can start, and then make the batch 18 image.

## M-11 (2026-12-14 23:40 UTC): partner notes after merges; R-3; the fd.h linkage bug
Checked from the cloud against Quasar's docs/RENGA-REQUESTS.md (branch renga, 6466f85, 2026-12-14) and ce/main e50608758.
1. R-3 is stale in QUASAR.md: its table still says "In review ... PR #144 ... Not landed", but #144 merged (08402b1570) and is in image 2026.12.14-batch18. Quasar copied that status and keeps its futex fallback. Update QUASAR.md (Latest and the table: R-3 landed, commit, image, PORTING.md section), and check every partner table (QUASAR, OBS, CHROMIUM) for any other row whose PR has since merged.
2. Close the gap that let this happen: the M-10 rule updates partner notes in the PR that changes an interface, but a status that says "in review, PR #n" goes stale when #n merges. Either write the landed status into the partner note on the PR's own branch before it merges (preferred), or make merging a PR that a partner table names also update that row. Add a renga-guard (or merge-time) check that flags a partner table row naming an open PR that is now merged. Note the rule in docs/claude/partners.md.
3. Quasar's note "Upstream header bug: user_fd_kernel_ioctl()": headers/private/kernel/fs/fd.h declares it extern "C" with ulong, src/system/kernel/fs/fd.cpp defines it in C++ with uint32 op, so the header's symbol does not exist; Quasar declares the C++ form itself (BaseDevice.cpp, KmsDevice.cpp). Fix it in Renga (protected path, A-3) only together with Quasar: post the proposed fix and the exact symbol in QUASAR.md as a coordinated change, so Quasar changes its two declarations in the same image step (or keep a compatible alias for one image). Check whether upstream already fixed it after the batch 19 merge; if not, list it as an upstream report candidate for the maintainer.
4. Quasar holds its answers to the six gpu-stack.md decisions until the maintainer agrees its plan; nothing to do on Renga's side but keep the review request open.

## M-12 (2026-12-15 00:55 UTC): driver choice made visible before mwx lands; take more from FreeBSD
1. Driver choice first. Before mwx(4) (Renku's OpenBSD MediaTek driver, batch 19 per M-9) or any second driver for an already-supported device enters an image, build the driver-choice layer, so the maintainer always knows and chooses which driver runs a device:
   a. One driver binds a device, decided by policy, never by load order or devfs priority (the known "non-packaged mt7921e overrides the packaged one" behaviour becomes a policy too). Defaults: the better-tested driver (today LinuxKPI mt7921e for MT7921/MT7922); a newly added alternative is installed but inactive.
   b. Every driver is labelled with its kind and source: Native (Renga/Haiku), LinuxKPI (Linux driver, version), or Ported (e.g. OpenBSD mwx via RenkuOS), with its version.
   c. GUI (Control Panel, Devices & Drivers page, F-28; LinuxKPI Manager links to it): per device, every available driver with its label and test status, the active one marked; "Use this driver" with test-and-revert (falls back if the device does not come up), remembered per device; the boot menu's safe mode gains "Native drivers only" and "Default drivers".
   d. Always visible which driver is active: one syslog line at attach ("<device>: driver <name> (<kind>, <version>)"); a command line tool listing devices with active and available drivers (extend lkpictl or a new `drivers` command); Network preferences and `ifconfig` show the driver name; Renga Doctor reports it.
   e. Harness tests: both drivers installed, exactly one binds; switching and test-and-revert work; the policy survives reboot.
   f. Every image's build.txt and hardware test list name the default driver per device class and how to check and switch it, so a hardware test always says which driver was active.
2. Take more from FreeBSD (M-6). Renga's LinuxKPI core, its 802.11 layer and mt76 are FreeBSD's code, verbatim from one snapshot (b556d9c9ce94 via LinuxKPI_HaikuOS). FreeBSD has since moved on: all its LinuxKPI wireless drivers updated to Linux v7.0, mt76 updated, suspend/resume for LinuxKPI wireless, 11n/11ac rate work. Plan, after the shared-module redesign or within it:
   a. Track FreeBSD's sys/compat/linuxkpi and its 802.11 layer like upstream Haiku (a scan and merge each batch, conflicts toward Renga's fixes, recorded in THIRD-PARTY-IMPORTS.md);
   b. Import the next Wi-Fi drivers as FreeBSD carries them (iwlwifi, rtw88, rtw89 from sys/contrib/dev), rather than adapting from Linux directly;
   c. Base the DRM bridge (Intel/AMD graphics, F-26/F-47) on FreeBSD's drm-kmod, and compare it with Renku's radeon_hd GPU interface (M-9) before designing;
   d. Record what FreeBSD does differently from Renga's shims and why, in the F-26 entry.
   Schedule both items in the batches (driver choice before the mwx import in batch 19; FreeBSD tracking with the LinuxKPI redesign) and post the plan on the relay.

## M-13 (2026-12-15 01:00 UTC): driver choice, design requirements (extends M-12)
The maintainer wants driver choice to be intuitive and easy, also versatile, and never "tangled" into a troubleshooting nightmare. Write docs/design/driver-choice.md first, have it independently reviewed, then post a Q on the relay with a short summary and mock-ups of the GUI; build after the maintainer agrees. Requirements:
1. One source of truth. A single policy store (human-readable, versioned format) decides which driver binds each device; the device manager consults it before probing. Nothing else decides binding: not load order, devfs priority, or a non-packaged copy (that becomes an explicit, visible policy entry). Two drivers never attach to one device.
2. Stable device identity: PCI/USB vendor, device and subsystem IDs, plus the bus location only when two identical devices need different drivers. Hot-plugged USB devices follow the same rules.
3. Three states per device, no more: Default (the system's recommendation from the driver database), Chosen (by the user), Disabled. "Reset to default" per device and for everything. The tools always say why a driver is active: "default", "chosen by you on <date>", or "fallback after <driver> failed".
4. Switching is transactional: unbind, bind, verify (the device comes up within a time limit: interface up, link or scan works, or the class's own check), otherwise revert automatically and say why. No reboot when avoidable; if one is needed, say so before switching.
5. Self-healing, never dangling: if a chosen driver is removed or broken by an update, its entry falls back to Default with a notification; a driver that crashes the system twice is disabled for that device at the next boot (F-51), with "try again". Safe mode: "Native drivers only" and "Default drivers" in the boot menu. Firmware belongs to its driver's package.
6. Simple by default, versatile underneath. The Devices & Drivers page shows each device with its active driver and a status light; "Change driver..." opens the choice (each option labelled Native / LinuxKPI / Ported, with version, test status and a one-line note); an Advanced area holds per-driver settings, logs and the change history. Everything in the GUI is also a documented command (scriptable, with help).
7. One history: every change, with time, reason and result, kept in one log. Renga Doctor includes the policy, the history and the active drivers.
8. Uniform for every device class (Wi-Fi, Ethernet, Bluetooth, graphics: Quasar vs the generic framebuffer, audio, storage), not a Wi-Fi special case. Driver packages declare their kind, version and IDs in one documented way (a section in PORTING.md for driver authors).
9. Tests: a QEMU device with two candidate drivers (e.g. a test pair on the edu device or an emulated NIC); install, remove and update of each driver; switch and revert; a failing driver; reboot persistence; two identical devices; hot-plug; safe-mode options; reset. Hardware list: switch MT7922 between mt7921e and mwx and back.
10. Docs: a user page (how to see and change drivers, how to recover), and the image's build.txt naming default drivers.

## M-14 (2026-12-15 01:05 UTC): no approval step for driver choice; progress never waits
Amends M-13: do not wait for the maintainer's approval. Write docs/design/driver-choice.md, have it independently reviewed, then build it straight away. Post a short summary with screenshots of the GUI on the relay as a status line (not a question); the maintainer asks for changes in the cloud session if he wants any. Standing rule (with M-7): design steps never pause for his approval. Only decisions that cannot be undone, hardware tests and allow-rule changes still go to him, and even those carry a working answer so other work continues.

## M-15 (2026-12-15 20:20 UTC): driver-page fixes; retire the Lumina name; desktop from efficient DEs; Control Panel audit and Legacy settings
Maintainer instructions, standing under M-14 (design, independent review, build; no approval step). Screenshots and status on the relay afterwards.

1. Driver choice fixes before #155 merges (or as a follow-up PR straight after):
   a. Devices and drivers page shows real device names (vendor and model from the PCI/USB ID database, e.g. "MediaTek MT7922 Wi-Fi"), with the class ("Storage controller") as a secondary detail; same names in lkpictl, Renga Doctor and the boot-menu items.
   b. The "Why" column must be readable: no cut-off text. Wrap or widen it, show the full reason on hover and in the device's sheet, and add a details line under the list for the selected device.
   c. Check both at 100%, 150% and 200% scale.

2. Retire "Lumina" as a product name inside Renga (F-25 and everything that mentions it: roadmap, docs, settings labels, code identifiers where cheap to rename, F-41/F-65 references). Keep the philosophy: the default is Haiku (classic look stays the default), native first, profiles are data, everything reversible with an emergency path, every feature switchable. Credit the Lumina Desktop project (lumina-desktop/lumina) and Techniix/Lumina_HaikuOS as design inspiration in THIRD-PARTY-IMPORTS.md / credits; Lumina_HaikuOS's own portable core keeps its provenance. Leave the Lumina_HaikuOS repository as it is.

3. New name: the maintainer picks from a shortlist. Working name until then: "Hokku" (see item 7). Use a single constant/define and one docs term so the rename is a one-line change once he chooses.

4. Take from efficient desktop environments, under M-6 and M-9 rules (compare first, never replace what Renga already does better, no regressions, provenance with THIRD-PARTY-IMPORTS.md):
   - Licence: app_server, Deskbar and Control Panel are MIT; import code only from MIT/BSD/ISC/zlib-compatible sources (e.g. wlroots and Sway (MIT), Hyprland (BSD-3), dwm (MIT), bspwm (BSD-2)). GPL/LGPL/MPL projects (KWin, Xfwm, Openbox, Mutter, COSMIC, niri, river, picom, labwc) are design references only: study behaviour and algorithms, write Renga's own code, copy nothing.
   - Look for: tiling trees and dwindle/master layouts, snap-zone geometry, damage tracking and frame pacing, spring/bezier animation curves, window rules, overview/exposé layout, multi-monitor and HiDPI handling, low-idle-CPU panels (event-driven, no polling).
   - Record what was compared and taken in a ledger docs/design/desktop-imports.md, like renku-imports.md.
   - Performance gate: F-61 responsiveness suite plus idle CPU and memory compared with stock Haiku on every desktop PR; no regression allowed.

5. Control Panel audit, part of this desktop phase, triple reviewed (three independent reviews, each with a different focus: (1) where every setting lives and whether anything is missing or duplicated; (2) usability and wording for a new user; (3) looks and scaling/accessibility):
   a. Inventory every preference app, preflet, settings file and hidden setting in the image (Haiku's and Renga's), and every Control Panel page.
   b. Decide, by audit and review (the maintainer leaves this to us), which settings move into the Control Panel and where. One place per setting; search finds all of them.
   c. Legacy settings: the old preference apps move to a "Legacy settings" area (a collapsed group at the end of the Control Panel, and /boot/system/preferences stays for compatibility) so there is no confusion where settings live. Keep the apps installed and working for Haiku compatibility (scripts, docs, other programs that launch them by signature); where a page fully replaces one, the app opens the matching Control Panel page by default with a "Open legacy app" choice. Nothing is deleted. Deskbar's Preferences menu points to the Control Panel.
   d. Feature completeness: every Renga feature with a setting has its page (per the GUI rule); list gaps and fill them.
   e. Look and scaling: the Control Panel must look good and scale on any hardware and monitor: layout-managed (no fixed pixel sizes), font-size and HiDPI aware (test at 100/125/150/200% and small fonts/large fonts), window sizes that fit 1024x600 up to 4K, sidebar collapses on narrow windows, dark and light themes, keyboard navigation, consistent icons (Renga HVIF style). Screenshots at each scale on the relay.
   f. Deliver: docs/design/control-panel-audit.md (inventory, decisions, review findings and answers), then build in pieces with tests.

6. Order: item 1 first (small); items 2-5 form the desktop phase, scheduled by the architect alongside batch 20/21 without pausing other lanes.

7. Name shortlist for the maintainer (from renga, the linked-verse form haiku came from): Hokku (the opening verse; the desktop is the first thing you see), Tsukeai (the linking of verses; fits snapping, tiling and stacked windows), Kasen (the 36-verse renga form; the whole arrangement), Waki (the second verse, answering the first), Kigo (the season word; themes and profiles). Recommendation: Hokku. His pick will come as A-18.

## A-18 (2026-12-15 20:25 UTC): the desktop is named Kasen
Maintainer's pick from the M-15 shortlist: **Kasen** (the 36-verse renga form). Replaces the working name "Hokku" everywhere M-15 work uses it (the single name constant, docs term, settings labels, roadmap F-25/F-41/F-65). Credits for Lumina as in M-15 item 2.

## M-16 (2026-12-15 20:35 UTC): Quasar moves to a local session for the batch 20 GPU item
When the batch 20 GPU work for Linux programs (DRM render node plus Vulkan through Quasar, F-35/F-47) is about to start, post a status line on the relay saying "Quasar local session needed", with the Quasar branch and any Renga requests it will depend on. The maintainer will then start a second local tmux session for Quasar (own clone, keep-alive, and a watcher that wakes it when docs/partners/QUASAR.md or docs/design/gpu-stack.md change on ce/main). Until then Quasar stays in its cloud session. During the GPU item, read Quasar's docs/RENGA-REQUESTS.md after every merged piece, not only at batch start, and treat a request that blocks the GPU item as top priority. Later option, not scheduled: automated tests on the real RTX 5070 (Linux host with GPU passthrough, or a session on bare-metal Renga).

## M-17 (2026-12-15 20:45 UTC): draft a batch 21-24 plan; roadmap gaps to schedule
Maintainer request. Under M-14 (no approval step): write the plan into the roadmap's batch plan section and post a short summary on the relay status (the maintainer sees it through the cloud session and may reorder). Nothing in batches 19-20 is delayed by this.

1. Suggested order (the architect may adjust with reasons, recorded in the decisions log):
   - Batch 21, desktop: Kasen phase 1 (M-15, A-18: snapping/tiling, title bars, overview, find window, profiles; imports from MIT/BSD desktops), the triple-reviewed Control Panel audit with the Legacy settings area, and F-38 multi-monitor and HiDPI (the Control Panel's scaling depends on it). F-61 responsiveness suite as the gate for every desktop PR.
   - Batch 22, drivers and connectivity: F-26 LinuxKPI redesign (shared module, driver database), FreeBSD imports iwlwifi, rtw88, rtw89 (M-12), mwx(4) from RenkuOS as a driver-choice alternative for MT7921/7922 (M-9, M-13), the Wi-Fi data-path asymmetry (19 vs 110 Mb/s) and the MT7922 hardware checklist, F-36 USB, and a Bluetooth plan (see 2).
   - Batch 23, Renguin completion: audio (pipewire-pulse compatible server on the Media Kit), D-Bus session bus and portals (F-43 phase D), the Renguin Manager, the remaining COVERAGE.md calls, F-52.
   - Batch 24, platform: F-37 power management and suspend/resume (Quasar R-9 suspend part), F-30 NTP, F-48, F-50 game mode, and the F-67 Test Station plus a real-hardware test campaign (see 2).
   - After: F-33 compositor (after the batch 20 GPU stack), F-40 themes, F-55 colour emoji, F-62 BFS search, F-64 automation, F-65 widgets, F-54 printing, F-53 Secure Boot, F-56 profiling, F-44 bundled apps, F-46 BeOS/32-bit compatibility, F-68 release readiness.

2. Gaps found in the roadmap (add entries, then schedule):
   - Accessibility has no feature entry (capability table says "Nothing"): screen reader, magnifier, high contrast, sticky/slow keys, larger pointer, on-screen keyboard, all in the Control Panel. Propose a new F-number; the native parts fit batch 21 with the Control Panel audit.
   - Bluetooth has no feature entry (capability table: no RFCOMM, HID host, A2DP or BLE): a plan covering the native stack versus LinuxKPI btusb/btmtk (the MT7922 is a Wi-Fi + Bluetooth combo), Bluetooth pads (F-42) and audio (F-31).
   - Disk encryption: none on the roadmap (installer option, unlock at boot, encrypted home); add an entry, schedule after F-23/F-24.
   - System updates for Renga itself: how an installed Renga moves to the next image or package set (update channel, restore point before update, rollback); add an entry or state where F-45/Depot covers it.
   - Real-hardware coverage: every feature is QEMU Tested only. Add a hardware test campaign to F-67 with a checklist per batch image for the maintainer's PC (MT7922, RTX 5070, USB pads, 8BitDo keyboard receiver, mouse polling rates, dual boot with Windows), run when he tests an image.
   - Translations of new Renga strings (F-17 remaining): schedule a catalog pass.
   - Stale statuses to correct: F-49 futex (done by R16, still "Designed"), F-25 (retired name, M-15), F-60 (now covered partly by the Control Panel audit), F-52 (check against batches 17-19).
