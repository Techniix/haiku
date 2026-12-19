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

## M-18 (2026-12-15 20:55 UTC): amendments to M-17
1. Accessibility: not now. Record it in the roadmap as a known gap, not scheduled (maintainer, 2026-12-15).
2. Bluetooth: through LinuxKPI (btusb plus the vendor parts, btmtk first for the maintainer's MT7922 combo card; btintel, btrtl, btbcm next), in batch 22 with the Wi-Fi work, under driver choice (M-13) next to Haiku's native stack. Uses: HID (mice, keyboards, gamepads per F-42), audio (A2DP/HFP into the Media Kit, F-31), a Control Panel Bluetooth page. FreeBSD's LinuxKPI status decides what can be imported; compare first.
3. Disk encryption: not now. Record it as a known gap, not scheduled.
4. System updates: work already exists (A-7: updates by installing a new image; restore points, boot counting and automatic recovery from batch 5; Renga Depot "Update all"). The batch 24 item starts with an audit of all of it end to end (fresh install, update to the next image, keeping settings and installed packages, restore point before the update, rollback from the boot menu, failed update recovery), triple reviewed (correctness and data safety; ease of use; failure and recovery paths), then fixes the gaps with tests. Record the findings in a design doc.
5. Graphical boot menu (F-22 remaining: the graphical, animated menu with icons; remember-last, boot next device, GPT on BIOS): not finished, only the text menu with other systems is done. Schedule it in batch 24 with the platform items.

## M-19 (2026-12-15 21:00 UTC): every triple review covers looks and ease of use; finish the partition manager
1. Standing rule for every triple review (the system-updates audit in M-18 item 4, the Control Panel audit in M-15 item 5, and any later one): besides correctness, at least one review checks that the result is intuitive, easy to use for someone new, and looks pleasing and consistent with Renga's style (layout, wording, icons, scaling at 100-200%), with screenshots on the relay.
2. Partition manager (F-24) is not finished: only the engine's first part (libdiskengine, rengadisk) and GUI part 1 (pending-changes queue in DriveSetup) exist. Schedule the rest with the system-updates and installer work (they share the disk engine): the partition manager GUI on the engine with one Apply, resize (userland ResizeChild, BFS resize unmounted, fsck before shrink), GPT attributes and backup repair, ext4/exFAT format, GPT move, SMART, restore on real disks; the libbe crash on tables larger than the disk. Under M-19 item 1 it gets a triple review including looks and ease of use, and disk-image tests only (never real disks). If batch 24 is too large, split it into 24 and 25 and record why.

## M-20 (2026-12-15 21:05 UTC): the partition manager follows the maintainer's direction in full
The F-24 work scheduled by M-19 follows the maintainer's own direction (roadmap F-24, 2026-11-09 to 11-11), not a reduced scope: a revamped DriveSetup that is a hybrid of macOS Disk Utility (clarity for everyday tasks) and GParted (depth for advanced ones), in the Renga style, on the one shared disk engine with the Installer. All of it:
- sidebar of disks and volumes (icon, name, size, file system, health) and a visual partition map; large, clearly named everyday buttons (Erase, Partition, Write image, Check and repair, Mount/Unmount, Info); resize, move, copy, flags, labels, GPT attributes, table backup and restore in an Advanced view; pending-changes queue with a preview and one Apply;
- Write image made intuitive: drag and drop or "Write image…", compressed images, system disk refused, checksum before and read-back after, progress and speed, "Create image from disk", Tracker context menu on image files;
- file systems: BFS (including resize), FAT12/16/32 (reuse the maintainer's tested fatresize tool from 2026-11-11 for FAT32 grow/shrink, through the engine), exFAT, NTFS (ntfs-3g tools), ext2/3/4 (e2fsprogs), Btrfs and XFS check where tools exist;
- resize and move with the safety rules (unmounted only, check before shrink, table backup), SMART health and self-tests for AHCI and NVMe;
- Control Panel Storage page, a command-line tool on the same engine.
Same rules as every Renga feature: GUI plus switches with sensible defaults, its own HVIF icon, the M-19 triple review (correctness and data safety; ease of use and looks; failure and recovery), screenshots at 100-200% on the relay, disk-image tests only, never real disks, QEMU results never shown as hardware results.

## M-21 (2026-12-15 23:50 UTC): Linux audio (R10) moves into the batch 19 image, tests deferred to the next batch
Maintainer request, so he can test Linux Chromium with sound on the next image.
1. Pull R10's first part forward into batch 19, before its image: a PulseAudio-protocol server on the Media Kit for Linux programs under Renguin (the pipewire-pulse approach), playback first: Chromium, mpv, paplay; each Linux program appears as its own application in Renga's per-application volume controls. Microphone/capture stays off in this first part (it needs Renga's permission prompt, which comes with the tested version).
2. Tests: by the maintainer's decision, the audio server's own test suite is deferred to the next batch. Everything else is unchanged: the batch 19 four-way sweep still runs on the image as always (it must show the audio server breaks nothing else), and it fails the image if any existing check fails. Do a short manual smoke check (Linux Chromium plays a sound in QEMU with virtio-sound or the harness audio device), screenshot on the relay.
3. Label it honestly: build.txt, the release notes and the Renguin Manager mark Linux audio "Experimental, not yet tested (tests in batch 20)". A switch to turn it off (Renguin Manager and renguin.conf), on by default in this image; if it fails to start, Linux programs fall back to silence as today, never a hang.
4. Add the deferred tests to batch 20's list, and record this decision in the decisions log (M-21) so the deferred tests are not lost. Batch 23 keeps the rest of R10 (capture, PipeWire protocol, patchbay) and D-Bus/portals.

## M-22 (2026-12-16 04:30 UTC): RenkuOS imports, the maintainer's choice
Maintainer approved the cloud session's evaluation of RenkuOS's feature list against the ledger (docs/design/renku-imports.md). All under M-9 (compare first, never replace what Renga does better, coexist behind a switch, no regressions, `cherry-pick -x` and THIRD-PARTY-IMPORTS.md, ledger updated) and M-19 reviews.
Note: so far only the scan and the December security fixes (#149) came in; the batch 19 import pieces (a)-(d) did not land. This replaces them.

1. Batch 21 gets a RenkuOS import pass (alongside Kasen and the Control Panel audit), in this order:
   a. Stability: the ledger's "take"/"port" rows for BFS (#981, #553, checkfs part of #715), fork/posix_spawn/abort (#695, #829, #671, #1082, env lock of #673), malloc pools (#1034 after upstream 13af6e77f2), UDP/TCP (#1039, #1081, #146, #1041 remainder, #912), tty/pty (#1078), the kernel bug rows (#972, #1095, #563/#343 via upstream), CPU microcode loading (check the Intel redistribution licence; package separately). Each with its test in the harness.
   b. Bluetooth native stack: the security bounds (#252), locking (#999), server/kit/pairing fixes (#315, #481, #582, #901, #1057), the key stores (#1000), and bluetooth_hid (#396) for keyboards, mice and gamepads (F-42). The native stack and the batch 22 LinuxKPI Bluetooth (btusb/btmtk, F-70) coexist under driver choice (M-13); the MT7922 goes through LinuxKPI.
   c. Laptop input: rmi4_smbus/i801 InterTouch (#877 and its base), Precision Touchpad handler (#1019), i2c_elan (#198), ThinkPad HKEY Fn keys and mic-mute (#732); each with a Control Panel switch.
   d. Audio and USB: USB Audio 2.0 and latency fixes, the hda mux/record fixes (#386, #954), mixer and media_server fixes (#797, #738, #645, #644, #404, #1017), USB hub recovery (#27, #687), EHCI/OHCI/xHCI and isochronous leak fixes (#43, #51, #1067, #1069, #1298, #986), usb_hid retries (#751), input bounds (#958). Keep Renga's own HDMI/DP audio, MixerTap routing and UVC work (do not take #941 or Renku's UVC pieces that overlap).
   e. Package kit: autoremove and hold, surfaced in Renga Depot and pkgman.
2. Kasen (A-18) is built on Renku's compositor family (#331-#337 and the rest of the WindowBuffer/Compositor series, window shapes, shadows, rounded corners, per-pixel transparency, wobble, rotation, the extensible decorator API and DecorStyle), compared first with Renga's plans (F-33, F-47 GpuPresent v2) and adapted, not replaced wholesale: off by default in its first image, safe mode always off, F-61 gate per PR. Its CPU path is the fallback; GPU composition comes after the batch 20 GPU stack.
3. GPU: before the batch 20 GPU item's code, complete gpu-stack.md step 2: compare Renku's vendor-neutral GPU interface (render nodes, per-client address spaces, buffer objects, command submission, Mesa integration) with the design, and adopt its shape where it fits, so Quasar and any later AMD/Intel driver share one interface. Record it for Quasar in QUASAR.md. The GFX8/Stoney driver itself: skip.
4. Skip: ARM64, RISC-V, PinePhone, Raspberry Pi, Apple Silicon and Hyper-V ARM64, PowerVR (Renga stays x86_64). Bay Trail tablet pieces (baytrail_gpio, i2c_goodix, axp288, intel_lpe, intel_hdmi_lpe, SDIO/RTL8723BS): not now; keep them in the ledger as a possible "tablet pack". Keep Renga's own 32-bit segment/LDT design (#627, f8e6f71321).

## M-23 (2026-12-16 04:35 UTC): M-22 imports merge into Renga's work, never replace it
Clarifies M-22 for every area where Renga already has substantial work, above all gamepads (F-42: usb_hid XInput and the pad families, virtual pads, configurator, connect notification), USB audio and the Media Kit (F-31/F-32: low latency, resampling, clock drift, MixerTap per-application routing, HDMI/DP audio), webcams (UVC), input (usb_hid KDL and hidraw work) and Bluetooth gamepads.
- Renga's implementation is the base. Compare Renku's unit with Renga's code first, line by line where they overlap, and record the comparison in the ledger row.
- Bring in only what Renga lacks or does worse: bug fixes, optimisations (latency, CPU, memory), missing features and device support. Port those pieces onto Renga's code; do not swap in Renku's file, driver or design.
- Where both have the same feature, keep Renga's and take nothing unless a test or measurement shows Renku's is better; then merge the better part and keep Renga's behaviour and settings.
- No regression: every existing Renga test and setting keeps working; add Renga tests for each imported piece; F-61 for latency-sensitive paths.
- Applies to bluetooth_hid (#396): it feeds Renga's gamepad API and pad families (F-42), not a separate path.

## A-19 (2026-12-16 22:05 UTC): Q-18, desktop performance gate baseline
Maintainer: **C**: every desktop PR shows no regression against its base (ce/main) beyond the noise margins, and the desktop's own processes (app_server, Deskbar, Tracker, input_server) never idle worse than stock Haiku on idle CPU and memory; Renga's extra services stay outside the stock comparison.
Addition from the cloud session, accepted with it: guard against slow drift. Margins let many small losses add up, so each batch also compares its final tree with the previous batch's final tree (and the stock numbers at each upstream sync) using the same metrics, with no per-PR margin: a net loss across a batch is listed in the batch summary and fixed or explained before the batch image. Keep the numbers history (one row per batch) in docs/design/desktop-imports.md or a perf history file so trends are visible.

## M-24 (2026-12-16 22:10 UTC): Kasen builds on Renga's existing window management
Maintainer reminder: Renga already has snapping and tiling (F-25: snap layouts, window menu and visible workspaces in app_server, afec25b4, QEMU Tested 2026-11-20). Batch 21's Kasen work expands, improves and integrates that code; it does not start over. Same rule as M-23: Renga's implementation is the base; imports from Renku's compositor (M-22) and from MIT/BSD desktops (M-15 item 4) are compared with it and ported onto it only where they add something (per-monitor snap zones, tiling layouts, animation curves, overview, damage tracking). Finish what is open on it too: the S1-S8 acceptance checklist and the known limitations (Stack & Tile not notified of moves, polling panel), and fold snapping and tiling into the Control Panel pages from the audit.

## A-20 (2026-12-17 01:10 UTC): Control Panel window position, no switch
Maintainer: no on/off switch for remembering the Control Panel's window size and position (PR #166); it behaves like other Haiku windows.

## M-25 (2026-12-17 01:20 UTC): set up the local Quasar session now (supersedes M-16's timing)
The maintainer is going to sleep and wants no stall overnight. Set up Quasar as a second local session tonight, without waiting for the GPU item. Do it at the end of the step you are on, then go back to your own work.

1. Wait for the hand-over: the cloud Quasar session is writing `docs/HANDOVER-LOCAL.md` on Techniix/nvidia-haiku branch `renga` and will stop. Poll `git ls-remote` / fetch every 10 minutes for up to 2 hours; if it has not appeared by then, start anyway (the local session reads the branch's own docs) and say so in a status line.
2. Clone: `~/quasar/nvidia-haiku` (branch `renga`), plus the maintainer's Mesa fork if Quasar's docs name one, next to it. Never inside `~/renga`.
3. tmux: new session `quasar` (separate from `renga`). Window `quasar:0` runs Claude Code started the same way you were started (same command, same permission mode, same login), working directory `~/quasar/nvidia-haiku`.
4. Keep-alive: window `quasar:1` runs a copy of your keepalive script pointed at `quasar:0` (target pane and log `~/quasar/keepalive.log` as parameters, or a second copy; your own renga:1 keeps running unchanged). Same rules: acts only on the 5-hour limit message, never sends while Claude is working or at a permission prompt.
5. Watcher: window `quasar:2` runs `~/quasar/watch-renga.sh`: every 15 minutes, fetch `ce/main` of Techniix/haiku; if `docs/partners/QUASAR.md` or `docs/design/gpu-stack.md` changed since the last note, and quasar:0 is idle (same idle test as the keep-alive), type one line: "Renga updated docs/partners/QUASAR.md (or gpu-stack.md) at <commit>; finish your current step, then read its catch-up." Log to `~/quasar/watch.log`. Never more than one note per change. Test it once.
6. Start it: paste into quasar:0 the contents of `relay/files/quasar/QUASAR-LOCAL-START.md`, followed by "Then read relay/files/quasar/QUASAR-SESSION-PROMPT.md from branch infra/maintainer-relay of Techniix/haiku and begin." (Or send the files' text; whichever works reliably with tmux paste-buffer.)
7. Your side of the coordination (applies from now, not only during the GPU item): read Quasar's `docs/RENGA-REQUESTS.md` after every merged piece; treat a request that blocks Quasar as high priority; keep QUASAR.md's catch-up and request table current on every merged piece (the merge-time check already enforces it).
8. Post a status line: Quasar running (session, windows, Claude version), keep-alive and watcher tested, what Quasar's first step is. Never type into quasar:0 for any other reason; talk to Quasar only through the files.
Usage: both sessions draw on the same limits; the 5-hour keep-alive covers both; the weekly limit stops both.

## M-26 (2026-12-17 01:45 UTC): both sessions always start automated, also after a restart
The maintainer always wants both sessions fully automated.
1. Make auto mode stick, for both sessions: set it as the saved default permission mode in each session's settings (project settings for ~/quasar/nvidia-haiku and for Renga's working directory, or the user settings if that is the supported place), so a fresh start comes up in auto mode without key presses. Check the Claude Code docs for the exact setting rather than guessing; verify by starting a throwaway session in each folder and reading the footer.
2. One start script, `~/renga/start-sessions.sh` (outside the tree): creates the `renga` and `quasar` tmux sessions if missing, starts Claude in each with `--continue` in its folder (auto mode from step 1), starts both keep-alives and the Quasar watcher, and does nothing to sessions that are already running. Document it in the hand-over notes.
3. After a Windows restart: propose (status line, no change to Windows without the maintainer) a Windows Task Scheduler task at logon running `wsl.exe -d <distro> -e bash -lc ~/renga/start-sessions.sh`, with the exact steps for him to add it. Note the update banner: restart each session to update only between pieces, through the same script.
4. Your in-session hourly cron (CronCreate) is lost on every restart; have start-sessions.sh's first message to Renga, or your own start routine, recreate it.
- M-26 addendum (2026-12-17 01:45 UTC): nothing in M-26 waits for the maintainer. Post the Windows logon-task steps as a status line and carry on with your own work at once; he adds the task when he can.

## M-27 (2026-12-17 02:10 UTC): Quasar code-complete by the end of batch 20; only hardware verification left
Maintainer goal, for Quasar (pass it on through docs/partners/QUASAR.md under a "Maintainer direction" heading, so the watcher wakes Quasar, and add it to its catch-up):
1. By the end of batch 20 everything Quasar needs is in place, built and ready, so the only remaining work is testing and verification on the RTX 5070. Concretely, every item on Quasar's next-steps list and every row of its RENGA-STATUS.md is at least "Built" (compiled for Renga against the current image, packaged, installable beside Renga's Mesa), with host or QEMU tests where they can run; nothing left "Written", "Not started" or "Blocked" except what only real hardware can settle.
2. Includes: the futex path; NVK beside Renga's Mesa and Zink; the OBS hang analysis tooling and hang recovery (stuck channel recovered without taking down app_server, no freeze on exit); R-18 GPU fences and syncobjs; zero-copy presentation and the GPU path for Linux programs (with Renga's batch 20 GPU item); Eglantine Vulkan completeness; display (hot-plug, VRR, high refresh, MST, HDMI/DP audio with Renga's HDA, per-output cursor); power, monitoring, the Graphics Control Panel page, quiet logs; the remaining RM panic stubs implemented or turned into logged refusals; hardware video decode (H.264 first) with encode as far as the open interfaces allow.
3. Quasar keeps one checklist (in RENGA-STATUS.md) of every feature with its state, and a single hardware test plan: one `tools/renga-test.sh` run per image that exercises everything and collects one report, with the expected result for each check. Status lines report checklist progress.
4. Renga treats Quasar's requests as high priority through batch 20 so nothing on Quasar's list waits on Renga. If a piece cannot reach "Built" in batch 20, say which and why in a status line rather than letting it slip silently.
- M-27 addendum (2026-12-17 02:15 UTC), maintainer: the target is parity with Linux's open NVIDIA stack (NVIDIA's open kernel modules plus Mesa NVK). Where Linux on that stack does not have a feature either (for example hardware video encode without NVIDIA's proprietary user-space), do not force it: mark it "Not available on Linux's open stack either" in the checklist and move on. Pass this on to Quasar with M-27.

## M-28 (2026-12-17 03:55 UTC): help Quasar reach "Built" without the RTX 5070
From the cloud session, so M-27 does not depend on hardware runs: Quasar currently builds only on Renga itself (`./Build.sh` on the PC's Renga install) and checks the rest with `-fsyntax-only`. Give it a real build path on this PC: either Renga's cross toolchain (the x86_64 Haiku cross gcc and sysroot the image build already uses, with the current image's headers and libraries), or a QEMU build VM booted from the current image with the harness (shared folder or 9p, enough disk and RAM, run with `nice`). Document it in QUASAR.md (catch-up) and in PORTING.md, so Quasar can compile, link and package the kernel driver, accelerant, NVK and the WSI for the current image and run its host/QEMU tests. Treat it as a Quasar request at high priority (file it in Quasar's table as R-22 if Quasar has not). Quasar's Q-M1 to Q-M3 are answered by the maintainer in Quasar's RENGA-STATUS.md, not here.

## A-21 (2026-12-17 10:40 UTC): Q-19, B
Maintainer: B. Items in the Deskbar's "Legacy settings" submenu launch with "--legacy" and open the legacy apps; plain launches elsewhere still open the Control Panel page.

## A-22: Q-20, B
Maintainer: B. Look at sound_audio.default_output_second as a separate fix after the current pieces.

## A-23: Q-21, A
Maintainer: A. Dual-head settings stay in Screen (--legacy); Displays shows "Dual-head settings…" only when the driver has that interface.

## A-24: Q-22, A, after verification
Maintainer: first double-check that both really are harness bugs (reproduce each, show the test passing or failing for the wrong reason, and rule out a real Renga bug: e.g. that renga-raw with several displays should not skip or finish the first-boot prompt in a way users would hit, and that an empty Deskbar frame is never a valid state). If both are confirmed, A: fix both in a harness piece, with tests. His approval for the protected harness core covers this piece; since auto mode will not use the approval override, leave the branch for him to push like the others and list the command.

## M-29 (2026-12-17 10:40 UTC): keep Quasar working without the maintainer
Quasar has pushed nothing since 01:42 UTC. An interactive session stops when its turn ends and waits at the prompt; Renga avoids that with its own hourly CronCreate re-prompt, Quasar has none.
1. Quasar's keep-alive (quasar:1) also handles the idle case: if quasar:0 has sat at an empty input prompt, not working and not at a permission prompt, for 20 minutes, type one line: "Continue with the next item on your list (M-27, HANDOVER-LOCAL.md next steps); do not stop between items." At most once per 20 minutes; log it. Test it. Give Renga's keep-alive the same idle rule (60 minutes, its own wording), as a backstop for the hourly cron.
2. In its next nudge, ask Quasar to create its own hourly CronCreate re-prompt like yours, and to recreate it after any restart (add it to start-sessions.sh's first message for quasar too).
3. Check what Quasar did since 01:42 UTC (its pane history and log) and say so in a status line; if it stopped on something it needs from Renga or the maintainer, file or relay it.
- M-29 addendum (2026-12-17 10:45 UTC): the watcher only looks at ce/main, so Quasar has not seen M-27 or its build VM (R-22): both sit in PR #168 (branch docs/quasar-m27), not merged. Until partner-note PRs merge promptly, have the watcher also follow the newest open partner-note branch (or merge #168 now if its checks pass; it is docs only). The maintainer is telling Quasar about #168 directly this morning.
- 2026-12-17 10:45 UTC: the maintainer pushed infra/buildvm-plain-image and docs/decisions-a19-m27. Open their PRs ("Architect-Approved: yes" for the protected paths) and carry on.

## M-30 (2026-12-17 14:05 UTC): tear-free output without a GPU driver, in the plan now
Maintainer: put it in the plan rather than wait for a report. Part of Kasen's compositor work (batch 21, with Renku's compositor family, M-22 item 2):
1. On every display path without Quasar or another GPU driver (framebuffer/UEFI GOP, VESA, QEMU's virtio/bochs), app_server composes into a back buffer and copies only finished frames to the screen: software double buffering, never drawing into the visible framebuffer mid-frame.
2. Where the driver can flip or report vertical blank (vesa/radeon_hd/intel_extreme/virtio where available), use it: page flip or copy timed to vblank. Where it cannot (UEFI GOP has no vblank), pace at the mode's refresh rate and copy only damaged regions, in one pass per frame.
3. Compare first with Renga's existing app_server back-buffer and Renku's WindowBuffer/compositor code (M-23 rule), and measure under the F-61 gate: idle CPU and memory, frame time, and input latency must not get worse than today; the extra buffer's memory is reported.
4. A switch (Control Panel, Displays or Windows page, Advanced: "Tear-free drawing", default on), and safe mode keeps the plain path.
5. Tests: a tearing check in the harness (a moving test pattern read back frame by frame) on the framebuffer and VESA paths; screenshots and numbers on the relay.
Record it in the roadmap with the F-33 compositor entry.

## M-31 (2026-12-17 16:00 UTC): find what leaves unsent lines in quasar:0
Twice now Quasar sat idle with a typed but unsent line in its input ("keep going with hang recovery and R-18 without stopping" at 10:47 UTC, "go on with the fence contexts" at 13:45 UTC). The maintainer typed neither of these to your knowledge? Check: they look like nudges (Quasar's own hourly CronCreate, the watcher, the idle rule, or start-sessions.sh) whose text arrived but whose Enter did not (send-keys racing a busy TUI, or a paste-buffer without a separate Enter). Find the sender from the logs, fix it (send the text, wait until it shows in the input, then send Enter; verify the input line is empty afterwards and retry Enter once if not), and let the idle rule treat a line that has sat unchanged for 20 minutes and was typed by our own scripts as ours to submit (press Enter), never text the maintainer typed. Test it, and say in a status line what it was.
- M-31 addendum (2026-12-17 16:10 UTC): the maintainer typed neither line. Both came from our own scripts; find which.
- 2026-12-17 16:10 UTC: the maintainer is away until this evening and cannot push docs/decisions-m28-m30 now; it waits (docs only, nothing depends on it). Keep further protected-path branches stacked and listed in one status line for him to push in one go.

## A-25 (2026-12-17 20:50 UTC): Q-23, A, with three additions
Maintainer: A (Appearance, Desktop background, Screen saver, Locale, Sounds built in, in that order; the editors stay list pages; then piece 12), plus, from the cloud session:
1. Appearance is built so Kasen's settings slot into it later (shadows, rounded corners, transparency, animations, tear-free drawing from M-30, the decorator choice): reserve its structure and index entries now, without dead controls; snapping and tiling stay on "Windows and workspaces".
2. Gamepads and Bluetooth are not left as list pages for good: each becomes a built-in page together with its batch work (Gamepads with the bluetooth_hid/F-42 import in batch 21's RenkuOS pass, Bluetooth with batch 22's LinuxKPI Bluetooth), so the page is designed once around the final feature set. Record both in the batch plan.
3. Piece 12's dark theme pass covers every page built so far, including the known label-colour polish item from piece 8.

## M-32 (2026-12-17 22:10 UTC): hardware-class bug: the EFI loader divides by zero in VirtualBox (batch 18 and 19 images)
Maintainer report (VirtualBox on his Windows PC, his words relayed; exact VirtualBox version and VM settings to follow): the batch 18 and batch 19 images do not boot in a VirtualBox EFI VM. The serial/debug output ends at "Calling ExitBootServices. So long, EFI!", then a #DE (divide error) exception inside BOOTX64.EFI:
- RIP 0xB6FB2513, loader image base 0xB6FA1000, so offset 0x11513 in the loaded image (0x513 past the entry point, per his reading);
- RAX 0x2E90EDD000 (200,000,000,000), RBX 0xC8 (200), divisor register zero.
An outside tool's guess (unverified): a TSC/APIC timer calibration after ExitBootServices whose measured delta is 0 in VirtualBox. Treat that as a hypothesis only.
1. Find the instruction: disassemble the exact loader shipped in 2026.12.14-batch18 and 2026.12.16-batch19-audio-preview (the build's haiku_loader.efi / BOOTX64.EFI with symbols) at offset 0x11513, map it to the source line, and say what is divided by what. Check whether stock Haiku's loader has the same code (upstream bug) or Renga changed it (our regression; the boot menu work touched the EFI loader).
2. Reproduce if possible without VirtualBox: QEMU EFI with TSC/HPET/PIT variations (e.g. -cpu with invtsc off, no HPET, -accel tcg vs kvm), or a unit test of the calibration with a zero delta.
3. Fix: never divide by a measured value without checking it; retry with a longer window, fall back to another clock source, and as a last resort a safe default with a warning in the syslog; never a fault. Same check in the kernel's timer setup if it shares the code. Test (a zero-delta test that fails before the fix), four-way sweep, and add a VirtualBox-like case to the harness if one can be made.
4. Priority: high. It blocks the maintainer's VM testing of every image. Ship the fix in the next image and name it in the image's build.txt. Until then, the maintainer can boot the VM in BIOS mode (EFI off), which you confirm still works on these images.

## M-33 (2026-12-18 04:55 UTC): VitruvianOS, a design reference only
Evaluated at the maintainer's request (cloud session, from its public descriptions): VitruvianOS (github.com/VitruvianOS, GPL-2.0) runs Haiku's userland (app_server, Interface Kit, Tracker, Deskbar) on the Linux kernel, with Linux kernel modules (nexus: BeOS-style node monitoring on fsnotify, messaging) and an app_server backend on Linux KMS/DRM. It goes the opposite way from Renga, its own code is GPL-2.0 (not importable into Renga's MIT app_server, M-6), and its Haiku code is what Renga already has. Nothing to import.
One design reference to record: its app_server KMS/DRM backend. Add a short row to the import ledger (a new "Other projects" section of docs/design/renku-imports.md, or a desktop-imports.md entry) and a line in F-26's DRM-bridge (drm-kmod) item: when that bridge is designed, study VitruvianOS's app_server KMS/DRM backend for how app_server maps onto KMS (modesetting, page flips, cursor planes, hot-plug), as reference only, writing Renga's own code. No scheduling change.

## A-26 (2026-12-18 14:10 UTC): Q-24, A
Maintainer: A. Judge the second-card audio checks in the guest from the per-node buffer counts (test-only query), keep the host recording informational. His approval covers the multi_audio and protected harness changes; list the branch with the push command as usual.
- 2026-12-18 14:10 UTC: the maintainer pushed docs/decisions-m33, harness/chromium-image-size and fix/pulse-identity-path (onto batch/19-linux-audio). Open the PRs and carry on.

## A-27 (2026-12-18 18:50 UTC): Q-25, A
Maintainer: A. Take Renku #1034 whole, MALLOC_OPTIONS parser included (off by default, ignored for set-ID processes).

## M-34 (2026-12-18 18:50 UTC): standing approval to push protected branches; approval moves to merge time
Maintainer: "I agree to let the session push the branches." From now on:
1. The architect pushes its own branches that touch protected paths itself, using `RENGA_ARCHITECT_APPROVED=yes git push origin <branch>:<branch>`, to feature branches only (batch/*, fix/*, docs/*, harness/*, infra/* other than infra/maintainer-relay's own rules). Never to ce/main, master, upstream tags, or any branch it did not create; never force. Pushing creates or updates a PR; nothing reaches ce/main until the maintainer merges it, and the maintainer's approval now happens at merge (PR body keeps "Architect-Approved: yes" plus a "Protected paths:" list so he sees what he is approving).
2. This relay entry is the maintainer's explicit, standing approval for those pushes; cite it (M-34) when auto mode asks. If auto mode still refuses, do not work around it: post in one status line the exact permission rule to add to his Claude settings (the narrowest one that allows only this push form, e.g. an allow entry for `RENGA_ARCHITECT_APPROVED=yes git push origin`, checked against the Claude Code docs), and keep stacking as now.
3. Also make the guard refuse protected changes pushed straight to ce/main even with the override, if it does not already, so the standing approval can never bypass a merge.
4. Push the six waiting branches now (batch/21-audio-guest-checks, batch/21-renku-fork, -malloc, -udp, -tty, batch/21-kernel-upstream) and open their PRs.

## M-35 (2026-12-19 01:00 UTC): start the GPU item now; nothing planned may slip silently
Maintainer: agreed.
1. GPU work starts now, in parallel with the rest of Kasen: the batch 20 GPU item (`F-35`, `F-47`: DRM render node for Linux programs under Renguin, Vulkan through Quasar, GpuPresent v2 / zero-copy presentation), on the design in gpu-stack.md (decisions 1-6, step 2's rules from #212). Order it so Quasar can build against Renga's side early: interfaces and headers first, then the render node, then presentation. Post a status line at each step Quasar can use, and update QUASAR.md's catch-up each time (the watcher wakes Quasar). This also unblocks M-27 (Quasar built by the end of batch 20) and Kasen phase 5.
2. No planned work slips silently. Add a "Commitments" table to the top of the roadmap (or the batch plan), one row per committed item with its batch, owner, state (Not started / In progress / Built / QEMU Tested / Hardware Tested / Done) and the date it last moved. It covers everything still open from batches 19-25 and the maintainer's M-/A- entries, including: batch 19's F-69 remainder and the RengaPorts/partner patch-removal pass; batch 20's deferred Linux-audio tests (M-21), the GPU item, and USB on the Devices and drivers page; batch 21's Kasen phases, snapping and tiling expansion (M-24), F-38, the Gamepads page with bluetooth_hid (A-25), the tearing test app; and batches 22-25 as planned.
3. Every status line ends with any row that has not moved for 3 days or whose batch has passed; at each batch end, an unfinished row is either carried into the next batch with a reason in the decisions log, or raised as a Q- for the maintainer. Never dropped.
4. Priority within a batch: commitments first, then new requests; if a new request pushes a commitment back, say so in the status line.
- M-35 addendum (2026-12-19 01:05 UTC), maintainer: the tracking must also catch work that was started or finished and then forgotten (it has happened: work was begun again on something already done). Thorough tracking; not one of his ideas may be missed.
  a. One-time harvest, before the table is called complete: every request and idea from the maintainer, from relay answers.md (A-1 onward, M-1 onward, addenda), questions.md answers, the decisions log, the roadmap's maintainer notes and the hand-over files. One row each, with its source (M-n/A-n/date) and the evidence of its state (commit, PR, branch, test, screenshot), never a state without evidence.
  b. One-time reconciliation against the repositories: every branch on origin and every local branch and worktree (including uncommitted changes), every open and closed PR, the import ledgers, RengaPorts and the partner repos. Each must map to a row; anything that does not (started and abandoned, finished but not recorded, duplicated work, a branch with no PR, a PR with no row) is listed in a status line and resolved: finished, recorded, merged into its row, or raised as a Q-.
  c. Before starting any piece: look it up in the table, `git log --all --grep`, branches, PRs and the ledgers, and write a "Prior work checked:" line in the PR body (what was searched, what was found). If it already exists, extend or finish it instead of starting over.
  d. Repeat (b) at every batch end, and post the table's summary (counts per state, plus every row that changed) on the relay.
  e. The cloud session will cross-check the table against the relay answers once a week and report any idea it cannot find in the table.
- M-35 addendum 2 (2026-12-19 01:10 UTC), maintainer: the tracking must not derail progress. Finish the piece you are on first; then do the one-time harvest and reconciliation (addendum a and b) as one bounded job, without pausing the GPU item or Kasen for longer than it takes. After that, the per-piece "Prior work checked" line and the batch-end recheck are routine and light.

## M-36 (2026-12-19 01:20 UTC): Quasar must feel official and polished by the end of the GPU phase; installer and delivery
Maintainer request, with the cloud session's additions (he left the details to us). Pass Quasar's parts to it through docs/partners/QUASAR.md ("Maintainer direction"); add every item to the commitments table (M-35), due with the GPU phase.

Ownership: Quasar owns its package, installer app, verification and Graphics settings; Renga owns detection, driver choice, Depot/RengaPorts delivery, and the Renga installer and first-boot hooks. Requests between them go through the usual tables.

1. Look and feel: a polished Renga-style product. Its own HVIF icon and artwork in the Renga style, consistent naming ("Quasar, graphics driver for NVIDIA GPUs"), version and build shown everywhere (About, Devices and drivers, Renga Doctor), release notes. Branding: Renga and Quasar branding only. No NVIDIA logos, trademark artwork or styling that suggests NVIDIA made or endorses it; name NVIDIA only to say which GPUs it supports, and carry the notice "NVIDIA and GeForce are trademarks of NVIDIA Corporation. Quasar is an independent project, not affiliated with or endorsed by NVIDIA." in About, the installer and the package. Licences of the bundled open kernel modules and GSP firmware shown and kept.
2. Installer ("Quasar Setup", also reachable from the Graphics page and Devices and drivers):
   a. Detect: the GPU(s) by PCI ID against the supported list (the open-module generations), show the model; refuse clearly, with the reason, on unsupported cards; never install on a machine with no supported GPU.
   b. Clean up first: find older Quasar versions, Nebula/nvidia-haiku leftovers, Haiku's legacy nvidia accelerant/driver for the same card, and stray files under non-packaged (drivers, accelerants, add-ons, firmware, Vulkan ICD and EGL vendor files, settings). Show what it found; disable through driver choice (M-13) rather than deleting system files; remove only files that belong to old Quasar/Nebula installs, after a backup.
   c. Install as packages (hpkg through the package kit, so nothing is left unowned), with a restore point first.
   d. Verify, on the spot and after the restart: driver attached to the GPU, GSP firmware booted, accelerant and modes, NVK's Vulkan device enumerates (vulkaninfo summary), GL through Zink, a short render test, no errors in the syslog. Show a clear pass/fail report and save it to Renga Doctor.
   e. If verification fails, roll back automatically through driver choice's switch-verify-revert to the previous driver, keep the report, and say what to send.
   f. Uninstall and repair from the same app; uninstall leaves no files behind (checked by a test).
   g. Command-line equivalent for scripts (`quasar-setup install|verify|repair|remove`).
3. Delivery (Renga side):
   a. Quasar packages published in RengaPorts (signed like the rest), updated through Renga Depot.
   b. Detection: when Devices and drivers or first boot finds a supported NVIDIA GPU and Quasar is not installed, offer "Recommended driver: Quasar for <model>. Install", which downloads it from RengaPorts and runs Quasar Setup. A switch to stop the suggestion.
   c. Offline: the Renga image carries the Quasar packages as optional, not installed (a local repository on the image), so installing works without a network; the Renga installer offers "Install recommended drivers" when it sees a supported GPU. Default: offered, not forced; the plain framebuffer/VESA path stays available and is what safe mode uses.
   d. build.txt names the Quasar version carried, if any.
4. Tests: install, verify, repair and uninstall in QEMU with a stubbed GPU (no real card), including leftover cleanup from a fake old install and a forced verification failure that must roll back; hardware verification goes into the RTX 5070 test plan (M-27).

## A-28 (2026-12-19 04:20 UTC): Q-26, the architect merges PRs itself
Maintainer: "Can't it handle this? I want it to work autonomously." The architect merges PRs into ce/main itself, protected paths included. This replaces M-34's "approval at merge time": the maintainer no longer reviews each PR. Rules, so this stays safe:
1. Merge in stack order (roots first: #150, #151, #156, #158, then each stack bottom-up), one PR at a time, with GitHub's merge (no squash of others' history, no rebase of pushed branches, never force).
2. A PR merges only when its own tests passed and, for each group merged, the four-way sweep (default, smp2, uefi, renga-raw) passes on the merged ce/main; known-flaky checks follow the existing rules. If the sweep fails, fix forward or revert the offending merge with `git revert` (never rewrite ce/main), and say so in a status line.
3. Keep a merge log (docs/MERGE-LOG.md or the commitments table): PR, merged commit, sweep run, protected paths. A status line after each group.
4. Never touch master, upstream tags, or other people's branches; never delete remote branches (leave merged ones in place).
5. After the batch 19-21 backlog is merged and swept, build and publish-ready the next image as usual (build.txt lists what it contains, the HPET fix and Linux audio included).
6. If auto mode refuses a merge, do not work around it: post the exact narrow permission rule (for `gh pr merge` on Techniix/haiku, never ce/main pushes) for the maintainer, and carry on with other work.

## A-29: Q-27, as recommended
Maintainer: carry Renguin R11 (V4L2 webcams), R15 (Steam launching a game), R16's WoW64/Proton part, the rest of R17 (native feel) and A-12's one-click Wine install into batch 22; RenkuOS ledger rows outside M-22's list are "not planned" (kept in the ledger, revisited at each rescan).

## A-30: Q-28, yes
Maintainer: carry the unfinished batch 19 and 20 items into batch 21 after the GPU steps, with the stated reason; R-requests with GPU step 3. Naming: "Kasen compositor phases 1-5" and "Kasen desktop phase 1" as proposed.

## A-31 (2026-12-19 14:40 UTC): Q-29, recommended defaults, and user control
Maintainer: the recommended defaults (gamepads, sound and the graphics card on; cameras and video capture off), plus a way to set it to the user's preference. The Renguin Manager's per-class switches already set the global defaults; add, from the cloud session:
1. Per-application overrides in the Renguin Manager (and its Control Panel page): a list of sandboxed Linux apps seen so far (Flatpak app ID, Steam game, or program path), each with Default / Allow / Deny per device class.
2. Ask on first use instead of silently refusing, for classes that are off by default (camera, video capture): "<App> wants to use the camera: Allow once / Always allow / Don't allow", through Renga's existing permission prompt and CapturePrivacy rules, remembered as the app's override; a switch to turn prompting off (then the default applies silently).
3. A "Reset to recommended" button; changes take effect for newly started apps, and the Manager says so.
4. Command-line equivalent (renguinctl or the Manager's CLI); tests for default, override, prompt (allow once, always, deny) and reset; screenshots on the relay. Add it to the commitments table.

## M-37 (2026-12-19 14:55 UTC): a simple Quasar hardware test kit, with an installer package
Maintainer: keep it small. Pass to Quasar through docs/partners/QUASAR.md ("Maintainer direction"), high priority; Renga helps only where Quasar asks.
1. Quasar builds a test kit for the batch 19 preview image (2026.12.16-batch19-audio-preview) on the maintainer's PC:
   - Quasar's installer package (the hpkg set plus Quasar Setup as far as it exists; install, verify, uninstall), built in its Renga build VM;
   - one test script (renga-test.sh run) that writes a single report file to the Renga Desktop (for example `~/Desktop/quasar-report-<date>.txt` plus a .tar.gz of logs if needed). No automatic rebooting, no writing to Windows drives.
2. Put the finished kit on the Windows side where the maintainer can copy it to a USB stick: `C:\Quasar\kit\` (WSL path /mnt/c/Quasar/kit/), with a short README.txt: numbered steps (copy to Renga, install, reboot if needed, run the script, where the report appears, how to uninstall if the display is broken, including booting with safe mode / "Native drivers only").
3. Tell the maintainer where to put the report afterwards for Quasar to read: `C:\Quasar\reports\` (WSL /mnt/c/Quasar/reports/). Quasar checks that folder each time it is nudged and reads any new report, records the results as hardware results (his run, his PC), and files Renga requests from them.
4. Post a status line when the kit is ready (path, kit version, steps count); the cloud session will pass it on.
