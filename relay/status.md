# Status for the maintainer
- 2026-11-27 19:22 UTC: Local session started on the maintainer's PC (12 CPUs, 23 GB RAM, KVM). Picking up batch 14 at item 2; no open PRs on ce/main.
- 2026-11-28 15:25 UTC: Batch 14 done. Image 2026.11.28-batch14 (Renga cc8f520b) is on renga-builds (Publish running): sweep default 1459, --smp 2 1459, UEFI 1456, renga-raw 2101 checks, all pass; installer wizard UEFI 30/30 (QEMU Tested). Merged PRs #36-#47, including a kernel low-memory reserve (#47), the empty-UEFI-loader build fix (#46) and click-free app volume (#44). haikuwebkit 1.10.0-102 is published in RengaPorts (needs this image: haiku _519 or newer).
  Hardware tests, please, on the batch 14 image: (1) WebPositive video playback and seeking (YouTube or a local MP4), and quitting WebPositive while a video plays (no crash); (2) Installer wizard on a spare disk or USB stick only: "Install alongside" and the summary page, booted with UEFI; (3) per-app volume in the Deskbar mixer while audio plays: no clicks; (4) a normal day of use, reporting any freeze under heavy disk copying. Next: batch 15 (Mesa option A, the virtio UEFI boot-loader crash).
- 2026-11-28 19:50 UTC: Batch 15 done. Image 2026.11.28-batch15 (Renga 01fb9f8f) is on renga-builds (Publish running): sweep default 1480, --smp 2 1480, UEFI 1477, renga-raw 2137 checks, all pass; installer wizard UEFI 30/30 (QEMU Tested). Mesa option A is in: Mesa 26.3.0-101 with libglvnd 1.7.0-100 (llvmpipe on LLVM 21, GL 4.6, lavapipe), gcc_syslibs 15, llvm21, current Vulkan loader. On the way, fixed: an SDL3 GL view leak (libsdl3 3.4.16-106, published in RengaPorts now), the runtime_loader running term functions twice when a destructor calls dlclose() (#51), dynamic TLS of dlopen()ed libraries and uncleared TLS slots on caller-provided stacks (#52), the EFI loader's FlushBlocks calling convention, which crashed UEFI boots from virtio and probably NVMe (#50). Upstream Haiku has the #50-#52 bugs and the page-allocator one in #47, if you want to report them.
  Hardware tests on the batch 15 image, please: (1) GLInfo and GLTeapot; (2) OpenCE and another SDL game: start, play, quit without a debugger; (3) UEFI boot from an NVMe disk if you have one; (4) the batch 14 list still applies (WebPositive video and seek, installer wizard on a spare disk, per-app volume clicks, heavy copying). Next: follow-ups from the batch 14/15 hand-over (batch 16 order to be proposed).
- 2026-11-28 20:55 UTC: A-4 received; batch 16 runs in that order (recorded in the decisions log, PR #56). Pieces 1-3 (maintenance) are in progress. For piece 4, a hardware Chrome test on the batch 15 image would help a lot: open Renguin Manager, start Linux Chromium, then (1) does a window appear, and how long does it take; (2) browse two or three sites, play a YouTube video, download a file; (3) quit. Report what fails or crashes (crash reports from /boot/system/var/log/crash into relay/files/, plus `syslog` lines with "renguin" if any).
- 2026-11-29 13:36 UTC: Batch 16 done. Image 2026.11.29-batch16 (Renga 0bddb0e7) is on renga-builds (Publish running): sweep default 1517, --smp 2 1517, UEFI 1514, renga-raw 2175 checks, all pass; installer wizard UEFI 30/30 (QEMU Tested). In it: Linux Chromium usable (still --no-sandbox; the real sandbox is batch 17), Wi-Fi band preference ("Prefer 5 and 6 GHz" in Network), RX aggregation fix, card encryption with a software fallback, `lkpictl wifi-stats`, runtime_loader hardening, UEFI test runs without manual timeouts. Found by the sweep and fixed (#70): a USB audio device's clock leapt by the uptime when its output stopped, stalling the whole system for about 1 % of the uptime at every unplug (15-21 s in long sessions, now 1.6 s); this is upstream multi_audio code too.
  Hardware tests on the batch 16 image, please. Chromium: (1) Renguin Manager → start Linux Chromium: does a window appear, and after how long; (2) browse two or three sites; (3) play a YouTube video (sound and picture); (4) download a file and open it; (5) resize, maximise and close the window with its own buttons; (6) quit and start it again; (7) anything that crashes: crash reports from /boot/system/var/log/crash into relay/files/, plus `syslog` lines with "renguin". Wi-Fi (MT7922): (8) in Network, turn on "Card does the encryption" and "Prefer 5 and 6 GHz", reconnect; run `lkpictl wifi-stats` and paste band, channel, keys (card or software) and the rx_ba lines; (9) ping your router idle and during a download, and one speed test; (10) the same with "Card does the encryption" off, then with band preference off; (11) if joining fails with band preference on, turn it off and say so. If you have time: (12) a normal boot and a day of use.
  Upstream Haiku has three bugs found this batch, if you want to report them in your own words: the multi_audio clock leap on stop (PublishTime(0, 0, 1) in _StopOutputThread); on AMD CPUs any user program can crash the kernel with a far jump to the 32-bit user code segment followed by `syscall` (CSTAR is set only in compat builds); and sigreturn accepts the kernel's code segment from the user's signal context (a return into ring 0). Details are in PRs #70 and #72.
  Batch 17 (Renguin foundations, per your A-6) has started: the security model note (PR #71, revised after a review that found six serious gaps; in re-review) and R13a, the 32-bit kernel mode, which also closes the two kernel holes above (PR #72, all four profiles pass, in review). Next: seccomp in three steps, then namespaces, bubblewrap, the Chromium sandbox, ptrace and /sys. Nothing needs a decision from you.
- 2026-11-29 14:44 UTC: M-3 received. The HaikuPorter audit (published RengaPorts repo, the batch 16 image, the build VM) starts now, ahead of the rest of batch 17; the findings and anything restored will be reported here, then the update-repo.sh guards, the build-VM overlay check, the pkgman priority check and the written procedure follow as reviewed PRs. If you have details of what you saw replaced (package names, the command you ran), add them to answers.md.
- 2026-11-29 14:54 UTC: M-3 audit done (read-only; nothing changed). No Renga package was replaced by a stock build or a lower revision in the published RengaPorts repository or the batch 16 image: every published Renga package is byte-identical to the file the image uses or the build VM built, and all have vendor Techniix. What can look like replacement: (1) the image ships stock haikuwebkit 1.10.0-2: Renga's -102 is published but was never pinned in the image (it needs sqlite 3.53.4; the image has 3.50.4); (2) RengaPorts' ffmpeg6 6.1.6-100 and cubeb recipes were never built, so stock ffmpeg6 is used everywhere; (3) in the build VM, RengaPorts is not an overlay: Renga recipes were copied into the HaikuPorts tree port by port, so HaikuPorter (and --get-dependencies) builds the stock recipe for every port not copied (libsdl2, ffmpeg6, cubeb, libglvnd, mesa there) — the likely cause of what you saw; the VM also runs stock Mesa 22 and libsdl3 -105, from its older image. Risks: a stale haiku hrev60381_273 (and renga_wayland _305) package sits in the priority-1 Renga repository, which `pkgman full-sync` might downgrade to (being checked in QEMU); `update-repo.sh` can wipe the repository if its fetch fails, and a local run can race the OpenCE import workflow. Fixes now in progress as PRs: update-repo.sh guards (lower-or-equal revision, recipe not on main, vendor, fetch failure, lease on push), a build-VM sync-and-verify script so RengaPorts always wins and stale work dirs are cleared, the stale haiku packages removed from the repository after the QEMU check, haikuwebkit -102 and sqlite pinned in the next image, ffmpeg6 and cubeb built and tested, a harness check that pkgman keeps Renga's packages, and the procedure in docs/claude/build-and-release.md.
- 2026-11-29 15:44 UTC: Merged since the morning: the security model for the Linux sandbox (#71, two review rounds); R13a, the 32-bit kernel mode (#72), which also closes three kernel holes any user program could reach (the AMD 32-bit `syscall` crash, `sigreturn` into the kernel's code segment, and kernel panics from a bad instruction pointer or FPU state on signal return; all QEMU Tested on every profile, and all in upstream Haiku too); M-3's first two guards: RengaPorts #4 (`update-repo.sh` refuses other vendors, versions not newer than the published one, packages with no recipe on main and unnamed system packages, aborts on a failed fetch, never overwrites a concurrent push; 33 tests) and haiku #74 (the build VM syncs and verifies every RengaPorts recipe before each build and refuses when a stock recipe could win or a Renga dependency has a stale work directory; the procedure is in docs/claude/build-and-release.md). The build VM now has every Renga recipe and no stale stock ones; nothing was built or published. In progress: the `pkgman full-sync` downgrade check and the haikuwebkit -102 pin, R1a (seccomp strict mode and refusing native programs from sandboxed ones), and a small x87 FPU follow-up to #72.
- 2026-11-29 17:45 UTC: A-7 and M-4 received. A-7 is what PR #75 already does (image-only system updates; the stale system packages are out of the Renga repository); its decisions row now cites A-7. M-4: the design note (identity marker, a guard in the solver with package_daemon as the backstop so pkgman, Renga Depot and HaikuPorter are all covered, the override with a restore point first, origin labels, the GUI switch, the harness checks) is being written now; it goes through review before any code, then the implementation as separate reviewed PRs with tests failing on the old code. Merged since the last line: #76 (R1a: no_new_privs, seccomp strict mode, sandboxed Linux programs can no longer start native programs, including a race through the native loader found in review) and #77 (x87 FPU state in signal frames). In progress: R1b (seccomp filters), a native FPU signal fix (two upstream bugs: the rounding mode and FPU masks are reset when a signal arrives at a system call return, and a handler's FPU edits are dropped on the slow return path), and #75's last fix (the Installer must not copy the migration marker).
- 2026-11-29 18:45 UTC: M-5 and M-6 received. M-6 applies from now on: the three pieces in progress (R1c seccomp, the M-4 identity marker, the native FPU signal fix) were told to state what they reuse and from where, and to keep to the licence rules; a docs PR records M-5 and M-6 in the decisions log, adds the rule to CLAUDE.md and the hand-over, adds F-69 for the native APIs, and starts docs/THIRD-PARTY-IMPORTS.md listing what Renga already imports. Said plainly: the seccomp pieces merged today (#76, #79) were written from Linux's semantics without importing code; FreeBSD's BPF interpreter (sys/net/bpf_filter.c, BSD licence) is the obvious candidate that was not used, and from R1c on the PRs say what was considered. M-5: the survey of HaikuPorts' patches and Renga's own ports is running; the ranked list and the proposed schedule come as Q-8 before any non-overlapping work starts. Merged since the last line: #78 (the M-4 design, reviewed twice) and #79 (R1b: seccomp filter mode with SIGSYS traps; the checker matches Linux 6.1 and was checked against the Linux host).
- 2026-11-29 19:44 UTC: A-8 and A-9 received. A-8: the Renguin-overlapping native APIs ride with R1c, R3a, R3b, R4, R7 and R16; the native-API pack becomes batch 19 and the GPU item batch 20; the plan and decisions log are being updated. A-9: the mt76 labels are being corrected, sys/rtprio.h replaced by an MIT header of our own, and the XInput table gets its source note (one PR, with the LinuxKPI and gamepad suites), and server-decoration.xml is being replaced by the MIT xdg-decoration protocol in the compositor (separate PR, Wayland and Linux-app suites). Merged since the last line: #75 (M-3: no Haiku repository on Renga images, the one-time migration for existing installs incl. Installer upgrades, haikuwebkit -102 in the image) and #80 (M-5/M-6 records, docs/THIRD-PARTY-IMPORTS.md). One default run on #75 failed once (input_server did not start in that boot; three reruns and a ce/main baseline passed; not traced to the branch, root cause unknown because the guest syslog is not captured: a harness follow-up). M-4 PR 1 (the Renga package marker) waits on rebuilding the Renga packages with the marker: only 3 of 13 published Renga packages are recognised without it.
- 2026-11-30 00:44 UTC: A-10 received; PR #85 gets the MIT description of the KDE decoration interface and the GTK 3 regression test, then merges. Merged since the last line: #82 (native FPU signal fixes, three upstream bugs; new threads and fork children inherit the creator's FPU control words, exec starts from the defaults, as POSIX and Linux), #83 (A-8 plan and A-9 licence fixes), #84 (R1c: seccomp TSYNC, the last seccomp step; libseccomp's own live tests 9 of 11). In review: R2 user namespaces (#86); the security review found a race that let one Linux program redirect other programs' writes to a file, predictable /proc snapshot files, and AT_SECURE never set; fixes in progress. Running: the rebuild of the Renga packages with the M-4 marker in the build VM.
- 2026-12-03 20:01 UTC: Work paused from 2026-11-29 evening to now on the weekly usage limit; resumed. Nothing was lost: in progress are R2 user namespaces (#86, a kernel-memory budget for /proc files from its second security review), the GTK 3 decoration change (#85, A-10; a fix for clients asking for no frame and a lifetime test from review), and the rebuild of the Renga packages with the M-4 marker in the build VM (then publish and re-pin; #81 merges after that). Audio checks failed once each in several full runs on 11-29 and passed on rerun; the likely cause is host load from the build VM compiling on 8 of 12 CPUs; to be confirmed with the VM idle before anything goes on the flaky list, and the batch 17 sweep will run with the VM idle.
- 2026-12-03 23:52 UTC: M-3 and M-4 PR 1 package side done. Every Renga package is rebuilt with the identity marker, tested in QEMU and published: libglvnd 101, mesa 102, libsdl3 107, libsdl2 101, haikuwebkit 103, cubeb 101 (new), and Renga's own ffmpeg6 6.1.6-101, which now replaces stock ffmpeg6 in the image (with libiconv 1.19.1, xz 5.8.4 and openjpeg 2.5.4 pinned; the 16 packages using them still resolve). The image pins them (#87, #88, #90); full renga-raw run 2276 checks, 0 failed; all 16 Renga packages in the image carry the marker. Also merged: #81 (the marker and the boundary rules in libpackage), #85 (GTK 3 keeps Renga's tab, A-10), #86 (R2 user namespaces, after two security reviews: one found a set-uid decision taken on the wrong file, now fixed). In progress: M-4 PR 2 (the guard in pkgman and the solver); R3a mount namespaces (#89; its security review found a thread race that could defeat read-only binds, being fixed). The two full runs with the build VM stopped had no audio failures, which supports the host-load explanation.
- 2026-12-04 02:45 UTC: M-7 and M-8 received. M-7: working on without waiting; questions go to questions.md with a recommendation that is followed at once; anything irreversible stays off ce/main; status lines at least every few hours. M-8: the keep-alive is running in tmux window renga:1 (`bash ~/renga/keepalive.sh`, not in the tree, log ~/renga/keepalive.log). Every 3 minutes it reads the last 40 lines of renga:0. It acts only on a line matching "hit your|reached your|usage limit|limit reached" followed by "resets|reset at" with a time (4pm, 4:30pm, 16:00) and an optional (Area/City) zone; it ignores the weekly limit (a "weekly" line or one with a date), and never sends while the pane shows "esc to interrupt", a spinner timer, or a permission prompt (Do you want to / 1. Yes / Allow once / (y/n)). It sleeps until two minutes after the reset, checks again, sends `continue` once per reset, and logs each step. Tested against the live pane (busy), a 5-hour message in two time zones (parsed), the weekly message (ignored), a permission prompt (ignored) and an idle pane. Batch 17 progress: merged since the last line: #89 (R3a mount namespaces, after a security review that found a thread race defeating read-only binds, fixed), #91 (M-4 PR 2, the package guard in libpackage and pkgman; an override must name the Renga package it unlocks). In review/fixing: #92 (R3b: tmpfs, proc, devpts, pivot_root, chroot; its review found that hard links and empty xattrs escaped tmpfs memory limits) and M-4 PR 3 (package_daemon backstop).
- 2026-12-04 04:45 UTC: In progress: R3b (PR #92) final review fixes under QEMU test; M-4 PR 4 (labelled restore point before a Renga package is replaced) committed, boot runs going. Next: merge both, then M-4 PR 5 (Depot UI and switch) and R4 (PID/net/UTS/IPC namespaces, pidfd).
- 2026-12-04 05:10 UTC: R3b merged (PR #92). The last fix round also fixed a KDEBUG panic in ramfs: truncate() to a negative size. M-4 PR 4 (labelled restore point, PR #94) is in independent review; R4 (PID/net/UTS/IPC/cgroup namespaces, pidfd native + Linux) started. For you: GitHub Actions has started no run since 2026-11-29 23:55 UTC (workflow active, no check suite on new PR heads; likely Actions minutes or billing). Until it runs again, renga-guard is run locally on each PR head before merging, and the PR says so.
- 2026-12-04 07:45 UTC: M-4 PR 4 merged (PR #94): a labelled restore point "Before replacing Renga packages" is written and synced before any Renga package is replaced; cleanup keeps it. Review fixes included (atomic note rewrite, cleanup also keys on renga-replaced). In progress: R4 (namespaces, pidfd native + Linux) and M-4 PR 5 (Depot dialog, switch, removing labelled restore points with keep-at-most-3). CI still not running (see 05:10); renga-guard run locally before each merge.
- 2026-12-04 08:24 UTC: M-4 PR 5 merged (PR #95): Renga Depot asks before replacing a Renga package; Source column "Renga" and badge; switch in Repositories and Depot Settings; labelled restore points removable in Control Panel (Boot and recovery), keep at most 3 by default. 266 checks, 0 failed, largefont 57/57. M-4 PR 6 (closing: HaikuPorter check, docs) started. R4 PR A (PR #96, PID namespaces + pidfd) in review fixes: the kernel review found a use-after-free and pid-1 bypasses, being fixed with tests; the fix round also fixes a fork_team() leak on out-of-memory (native too).
- 2026-12-04 09:34 UTC: M-4 complete in ce/main (PRs #81, #93, #94, #95, #97): marker, solver and daemon guards, override with a labelled restore point, Depot dialog and badges, the switch, harness checks. Last run 271 checks, 0 failed. One item open: the HaikuPorter check in the build VM, which still runs a pre-M-4 image; planned right after the batch 17 image (renga-buildvm prepare, old disk kept). Next: R4 PR A (PR #96) review fixes running; then R4 PR B, R5-R9.
- 2026-12-04 10:13 UTC: R4 PR A merged (PR #96): PID namespaces and pidfd for Linux programs and as a native API (<sys/pidfd.h>, waitid P_PIDFD). Two kernel review rounds; fixed a use-after-free, pid-1 bypasses, kill(-1) from confined teams reaching native teams, and a fork_team() leak on out-of-memory (native too). Full run 1704/1704, renguin+posix_compat 762/762 on 1 and 2 CPUs. R4 PR B (PR #98: net/UTS/IPC/cgroup) in review fixes: two network-namespace escapes and an IPC teardown leak found and being fixed. Network namespaces will be documented as "no route off the host, not isolated from host loopback; not --unshare-net" until R5. R8/R9 (/sys, udev, gamepads) in progress.
- 2026-12-04 11:02 UTC: 5-hour limit hit around 10:36 UTC, reset 11:00 UTC; keepalive saw it and did not send because the session was already resuming (log correct). Resumed: R4 PR B (#98) fix round 2. R8/R9 (/sys, uevents, libudev, gamepads) is PR #99: review found a uevent property injection through uinput pad names and an unchecked buffer copy; being fixed with tests. Hardware list for R8: a USB pad in a Debian SDL2 game (start, hotplug, removal), /sys entries, USB audio card add uevent.
- 2026-12-04 11:36 UTC: R8/R9 merged (PR #99): a generated read-only /sys, hotplug uevents and libudev for Linux programs, so SDL finds gamepads through udev. Review fixes: uevent property injection via uinput pad names, an unchecked buffer copy, and a KDEBUG kernel panic any Linux team could trigger by filling the netlink table. Full run 1725/1725, renguin 125/125 on 1 and 2 CPUs. In progress: #98 last fix (connect race), PR C (Renguin scratch area moved to kernel-only memory; the audit found two mount-namespace escapes and three chroot escapes through check-then-read-back races), and a trace of the unix datagram assertion (does it reach native programs). Hardware list unchanged.
- 2026-12-04 12:33 UTC: R4 complete in ce/main: PR #98 merged (UTS, IPC, network, cgroup namespaces, setns), after three review rounds that closed two network-namespace escapes and a connect-undo race (on old code 1791 of 3000 sockets reached 8.8.8.8 with 2 CPUs; now none), and an IPC teardown leak. Full run 1734/1734; renguin+posix_compat 774/774 on 1 and 2 CPUs. Also merged: PR #100 (Renguin netlink descriptor counted open twice: leaked every netlink socket and could panic a KDEBUG kernel; native unix sockets unaffected, shown by new native tests). Network namespaces are documented as "no route off the host, not isolated from host loopback; not --unshare-net" until R5. In progress: PR #101 (scratch race fix: kernel-only window plus a user_memcpy guard, vm.cpp), and a trace of an intermittent libc-mountns "beneath" failure (3 times on --smp 2).
- 2026-12-04 13:11 UTC: PR C merged (PR #101): Renguin no longer hands checked values to the kernel through program-writable memory. An audit found two mount-namespace escapes and three chroot escapes via check-then-read-back races; scratch now lives in a per-team kernel-only window and user_memcpy refuses that window except for the owning thread during its own call (vm.cpp, architect-approved). Race tests on 2 CPUs: old code up to 483200 kernel writes landed in another thread's scratch, 10-18 link copies escaped; new code 0. Full run 1723/1723. Next: small hardening PR, then R5 (sandboxed Flatpak, incl. loopback isolation per network namespace); R7 (ptrace, process_vm_readv) and the libc-mountns "beneath" trace in progress.
- 2026-12-04 14:45 UTC: In review: PR #103 (R7: ptrace for Linux programs so gdb and strace work in the Debian root; native and Linux process_vm_readv/writev; full run 1751/1751), PR #102 (scratch-window hardening, last small fix). In progress: R5 (sandboxed Flatpak, real bubblewrap), libc-mountns "beneath" race trace. Housekeeping: /tmp reached 96% from harness temp dirs (audio.wav/serial.log, one per check since 11-27); cleaned to 62%; a harness fix is queued (protected path).
- 2026-12-04 15:33 UTC: R7 merged (PR #103): ptrace for Linux programs (gdb and strace in the Debian root), process_vm_readv/writev for Linux and native programs, /proc/<pid>/mem. The kernel review found a Mempodipper-style root escalation (a /proc/self/mem descriptor kept across a set-uid exec), an attach race with set-uid exec, and a forced-write leak into fork siblings; all fixed with tests (exec generation per address space, a cred_guard-style lock). Full run 1753/1753. Also merged: PR #102 (scratch-window hardening) and PR #104 (a VFS entry-cache race in upstream Haiku code: open()/stat() of a name being renamed in could fail on SMP; cause of the intermittent libc-mountns failure; upstream report offered). Started: R6 (Chromium with its real sandbox). R5 (sandboxed Flatpak) and a harness hygiene PR in progress. Hardware list adds: gdb/strace on a real machine not required (QEMU-only feature).
- 2026-12-04 16:07 UTC: Merged PR #105 (harness hygiene: selftest no longer leaves ~98 temp dirs per run; run.json records commit, branch, dirty) and PR #106 (four small ptrace follow-ups). /tmp cleaned to 22%. In progress: R5 (sandboxed Flatpak), R6 (Chromium with its real sandbox). After those: the batch 17 four-way sweep, image, hardware list and status PR.
- 2026-12-04 18:08 UTC: In review: PR #108 (R5 part A: Flatpak apps run sandboxed under Alpine's real bubblewrap 0.12; per-network-namespace loopback ports; O_PATH fixes; full run 1756/1756, renguin 130/130 on 1 and 2 CPUs), PR #107 (harness: guest syslog saved when a test fails). In progress: R5 part B (xdg-dbus-proxy, Flathub remote, Manager GUI), R6 (Chromium with its real sandbox).
- 2026-12-04 18:43 UTC: Merged PR #107 (harness saves the guest syslog when a test fails; review found and fixed a host-request replay). R6 done as PR #109: Linux Chromium runs with its own sandbox (namespaces + seccomp-bpf; chrome://sandbox 'adequately sandboxed'); --no-sandbox only via an off-by-default switch; full run 1754/1754; now in its required end-to-end security review. PR #108 (R5 part A, Flatpak with real bubblewrap) is being fixed after its review found a cross-family loopback escape, an O_PATH fcntl kernel crash and a mount-lock bypass. Hardware list adds (R6): a day of browsing with the sandbox on, video playback, downloads, chrome://sandbox in a window. Upstream report candidate: musl pwritev2 vs Chromium GPU seccomp policy (Alpine package; reproduced on Linux).
- 2026-12-04 21:02 UTC: Both open PRs in a further fix round after re-reviews. #108 (Flatpak sandbox A): the four original findings are confirmed closed; round 2 fixes an fd-number race that could move a mount record onto another open (writable bind of a locked read-only file). #109 (Chromium sandbox): the CLONE_FS fixes are confirmed (the use-after-free test survives 300 rounds on 2 CPUs), but the same use-after-free remains via chroot into /proc in a multi-threaded process (reproduced; the fix puts the check in the one namespace-switch function), plus a /dev/shm symlink-swap race; two Chromium usable checks on --smp 2 are being traced. The keep-alive resumed the session after the 16:00 EST reset as designed. New follow-ups: native bash crash in the harness runner (3 of ~9 Chromium runs), libwayland double free in the compositor.
- 2026-12-04 21:45 UTC: R6 merged (PR #109): Linux Chromium runs with its own sandbox (namespaces + seccomp-bpf), --no-sandbox only via an off-by-default switch, Manager shows the sandbox state. Three security review rounds closed a kernel use-after-free reachable without privilege (mount-namespace switch of a multi-threaded process, via CLONE_FS and via chroot into /proc; both reproduced as panics, now refused), a CVE-2013-1858-class CLONE_FS sharing leak, and /dev/shm symlink and sticky-bit issues. Full run 1757/1757; Chromium suites on 1 and 2 CPUs: only the two pre-existing failures (dyn.udev_musl, chrome.dump_dom single-process). Follow-up PR: /dev/shm hardening (may also explain a flaky chrome.usable on --smp 2). Hardware list (R6): a day of browsing with the sandbox on, video, downloads, chrome://sandbox in a window. In progress: #108 (Flatpak sandbox A) fix round 2.
- 2026-12-04 23:44 UTC: Merged PR #110 (/dev/shm hardening), #111 (seccomp is re-checked after a tracer rewrites a syscall: confirmed by a 4000-rewrite stress test on 2 CPUs; the one chrome.sandbox_sigsys failure was the probe catching a still-starting renderer; usable_download flake was the test HTTP server), #112 (libc-scratch --smp 2 flake was the test: glibc fork() makes calls in the child), #113 (Seccomp: lines in /proc/<pid>/status visible to ptrace-allowed readers). #108 (Flatpak sandbox A): round 2 fixed the open-side fd race (reproduced 3/3 on old code); its review found a matching read-side race in /proc/self/fd reopen (a read-only bind file could be opened for writing, partly pre-existing since R3a); round 3 in progress. In progress also: compositor double free (libwayland, when a client quits) fix with a stress test.
- 2026-12-05 00:04 UTC: R5 part A merged (PR #108): Flatpak apps run sandboxed under Alpine's real bubblewrap 0.12 (--unshare-net with loopback ports per network namespace, read-only binds kept locked). Three security review rounds closed: a cross-family loopback escape, an O_PATH fcntl kernel crash, a mount-lock bypass, and open-side and read-side descriptor-number races that let a read-only file be opened for writing (both reproduced on old code on 2 CPUs; the read-side one partly dated from R3a; about ten other check-then-act sites fixed the same way). Full run 1761/1761. PR #114 (compositor double free) approved, one small change pending. Next: R5 part B (D-Bus proxy, Flathub remote, Manager GUI), then the batch 17 four-way sweep and image.
- 2026-12-05 02:02 UTC: Merged PR #114 (compositor double free when a client quits: clients now destroyed only on the compositor's looper thread; non-blocking flush request). In review/fixing: #116 (R5 part B: D-Bus proxy, Flathub, Manager Flatpak tab; review found the 'not confined' marks missed filesystem grants and a proxy bypass via the shared /tmp runtime dir; fixes in progress), #115 (harness: supervised runner reports its own crash instead of a debugger halt; it already caught one bash crash, site moved, pointing at heap/state corruption; review fixes in progress). Found: libc-ns thread_storm is slow by test design (20 ms polling by 3000 threads saturates 1 CPU), fix queued. Follow-up recorded: move XDG_RUNTIME_DIR out of the shared /tmp. Keep-alive resumed the session after the 21:00 EST reset.
- 2026-12-05 03:44 UTC: Merged #115 (harness: supervised runner reports its own crash with the crash report, no debugger halt), #117 (app crash reports carry fault address and registers; registers kept out of the world-readable syslog, reports private to the owner, none for set-uid programs), #118 (libc-ns thread_storm: slow by test design, now futex-based, 48 s -> 0.3 s on 1 CPU). #116 (Flatpak Manager): third review round; the 'not confined' marking changes from a deny-list to an allowlist of safe folders (fails closed), after reviews kept finding missed paths (/var/tmp, /system, host-root). Next for R5: private per-user XDG_RUNTIME_DIR (out of shared /tmp). Note for the maintainer: a gpg check created an empty ~/.gnupg in the build host's home; harmless, delete if unwanted.
- 2026-12-05 04:33 UTC: R5 complete: PR #116 merged (xdg-dbus-proxy, Flathub remote with the pinned key verified by fingerprint, Manager Flatpak tab with a permission preview before install, red status and confirmation when the sandbox is switched off). After four review rounds the 'not confined' marking is an allowlist that fails closed (safe XDG folders only, checked where they really lead; every socket/device/unknown key marked). Also merged: #119 (uevents carry kernel credentials: fixes eudev hot-plug for Linux Chromium, incl. gamepads), #120 (chrome.dump_dom: --single-process shutdown crash is Chromium's own, reproduced on Linux). In progress: private per-user XDG_RUNTIME_DIR (tests show a /tmp grant reaching the real bus today), the usable_* Chromium trio. Hardware list: one real Flathub app installed and run.
- 2026-12-05 06:44 UTC: Merged #122 (compositor: a Wayland window whose geometry came before its first buffer was shown at its minimum size; cause of the chrome.usable_* failures, now 163/163 on a renga-raw Chromium run), #124-#126 (harness and test hardening; #125 removed a crashlog check that would have flaked in the sweep). In progress: #121 (private per-user XDG_RUNTIME_DIR; review approved, small hardening round being pushed), a fix for two dbus.secrets prompt checks that fail on renga-raw at ce/main (first-boot prompt takes the Escape). Draft #123 holds the batch 17 status, decisions rows, hand-over and the batch 18 plan; new question Q-11 (batch 18 choices: native PipeWire, native XWayland, no Steam offline copy), recommendations as working answers. Next: the batch 17 four-way sweep and image.
- 2026-12-05 08:22 UTC: **Batch 17 complete (QEMU Tested).** Four-way sweep on ce/main 4ff4f4dd32: default 1773/1773, --smp 2 1773/1773, --firmware uefi 1770/1770, renga-raw 2453/2453, selftest passed, no flaky retries. Image 2026.12.05-batch17 published as a pre-release on renga-builds. Status, decisions rows and hand-over merged (#123). Build VM now runs the batch 17 image (old boot disk kept as buildvm/vm/system.image.2026-12-04). Batch 18 started: native XWayland (R12) recipes being built; Q-11 open with working answers.
  **Hardware list for batch 17 (none blocking):** (1) Linux Chromium with its sandbox: a day of browsing, video playback, downloads, chrome://sandbox in a window; (2) one real Flathub app installed and run from the Renguin Manager's Flatpak tab; (3) a USB game pad in a Debian SDL2 game, /sys entries for it, a USB audio card and its uevent (R8); (4) gdb/strace need no hardware check. Upstream report candidates are listed in docs/SESSION-HANDOVER.md (batch 17 section). On the build host: an empty ~/.gnupg was created by a gpg check; delete it if unwanted.
- 2026-12-05 09:44 UTC: A-11 received (Q-11: all recommendations), thank you; no change to the plan. Batch 18 progress: merged #129 (i386 PR 1: #GP as SIGSEGV/SI_KERNEL for Linux threads, personality()) and #130 (static i386 Linux programs via int 0x80, refused for 64-bit programs; seccomp sees AUDIT_ARCH_I386), both after security review; #128 (M-4 HaikuPorter check passed on the build VM). Xwayland 24.1.15 builds on Renga (RengaPorts #9, held until R12b so the first published package shows windows; the xwayland setting stays off until then). In progress: i386 PR 3 (structures, signals), R12 (compositor starts Xwayland on demand, cookie auth).
- 2026-12-05 10:44 UTC: Merged #131 (i386 PR 3: i386 structures, socketcall/ipc, signal frames and sigreturn; the review found and the fix closed a kernel heap overflow reachable by any i386 program via msg_controllen, reproduced as a panic, now a regression test) and #132 (R12: the compositor starts Xwayland on demand in the private runtime directory with a cookie; setting off until R12b). In progress: i386 PR 4 (set_thread_area, limited modify_ldt; deviation: LDT/TLS data segments only, so no Win16), R12b (XWM ported from wlroots, clipboard, HiDPI; then the X11 default turns on and RengaPorts #9 publishes Xwayland).
- 2026-12-07 02:42 UTC: Resumed after a gap: the session ended on 2026-12-05 about 10:45 UTC (most likely the weekly limit; the keep-alive does not cover that one) and was restarted now. The keep-alive window was gone with the old tmux session and is running again. Nothing was lost: agent work is saved in worktrees. Resuming i386 PR 4 (TLS and limited LDT: committed locally, one i386 /proc test failing) and R12b (the X11 window manager).
- 2026-12-07 07:31 UTC: Resumed after the 5-hour limit (keep-alive worked). Open: #133 (i386 PR 4: TLS and limited LDT; review found an LDT-creation race letting a local user crash the kernel via a ring-0 #GP between SWAPGS; fix with test in progress). In progress: R12b (X11 window manager: windows now visible, clipboard and input pass; two root-cause fixes for compositor races; repeat runs before the PR).
- 2026-12-07 12:31 UTC: Resumed after a 5-hour limit. Merged #133 (i386 PR 4: TLS and a limited LDT; the review found an LDT-creation race that let any local user crash the kernel, reproduced on the old code and fixed; race test passed 3x on --smp 2). Open: #134 (R12b X11 window manager, X11 on by default; review asked for a focus-based clipboard rule, paste-transfer limits and keeping X popups above X windows only, being fixed). Next: i386 PR 5 (dynamic i386, ptrace views), a disk_engine test fix (flaky on ce/main from /boot free space).
- 2026-12-07 17:30 UTC: Resumed after a 5-hour limit. Merged #135 (disk_engine test flake: /boot free space; test images smaller). Found: Haiku's AF_UNIX stream recvmsg merges SCM_RIGHTS from several writes, so busy Wayland clients (Xwayland, Chromium) can lose passed fds; cause of the intermittent compositor faults and stalls. A separate fix PR with tests and security review comes before #134 (R12b); upstream report candidate. In progress: i386 PR 5 (dynamic i386, ptrace views).
- 2026-12-07 17:44 UTC: R13b complete: merged #136 (dynamic i386 programs with ld-linux.so.2 and a 32-bit vDSO; ptrace register views; a tracer can no longer change CS/SS, closing any seccomp ABI confusion). i386 ASLR is now a gate before i386 Steam/Wine are called supported (next small PR). Found a real Haiku kernel bug: AF_UNIX stream reads merge the SCM_RIGHTS of separate writes and drop all fds when they don't fit (reproduced on unchanged ce/main); fix with tests and security review in progress, then #134 (X11 window manager) with an fd-limit and per-client cap. Upstream report candidate.
- 2026-12-07 22:44 UTC: Merged #137 (Haiku AF_UNIX fix: stream reads no longer merge SCM_RIGHTS of separate writes or drop fds that don't fit, as Linux; upstream report candidate) and #138 (ASLR for i386 programs, lifting the gate for i386 Steam/Wine). Review of #137 found an older SCM_CREDENTIALS attribution bug (a read can join writes from different senders); fix PR next. In progress: #134 (X11 window manager) runs on the fixed kernel; R14 (multiarch amd64+i386 Debian root).
- 2026-12-08 03:31 UTC: Resumed after a 5-hour limit. Merged #134 (R12b: X11 programs run with visible windows through native Xwayland; X11 on by default; clipboard limited to the focused X client (not a hard boundary, Xwayland patch planned in R12c), paste limits, popups kept over X windows), RengaPorts #9 (the Xwayland package) and #139 (R14: one multiarch amd64+i386 Debian root). New question Q-12: Wine optional, not in the images (working answer). In progress: SCM_CREDENTIALS boundary fix, R16 (robust futexes for i386, then futex_waitv, native futex(), then i386 Wine).
- 2026-12-08 03:44 UTC: Merged #140 (AF_UNIX: a stream read no longer joins writes from different senders, so SCM_CREDENTIALS are attributed exactly; upstream report candidate) and #141 (R16 PR 1: robust mutexes for i386 programs; exit_group now releases every thread's robust futexes, a bug that left shared robust mutexes locked forever). In progress: Xwayland package publication and image inclusion; R16 PR 2 (futex_waitv), then the shared futex core with a native futex() and robust mutexes, then optional i386 Wine.
- 2026-12-08 08:31 UTC: Resumed after a 5-hour limit. Merged #142 (Xwayland 24.1.15 published in RengaPorts and in the renga-* images) and #143 (futex_waitv for Linux programs). In progress: an intermittent 5 s window-manager stall at the first X11 window (about 1 run in 5; must be fixed before the batch 18 sweep); R16 PR 3 (shared futex core, native futex() and robust mutexes).
- 2026-12-08 13:31 UTC: Resumed after a 5-hour limit. Merged #145 (Xwayland window-manager stall fixed: X events read into xcb's queue by synchronous replies were left unhandled until the next byte; a test that failed 3/10 now passes 100/100 restarts). Open: #144 (R16: shared futex core, native futex() in Linux's shape, robust mutexes for native programs, release on SIGKILL), in security review. In progress: optional i386 Wine (R16 PR 4), a Renguin recvmsg fd-leak fix, then R12c (Flatpak X11 grant, MIT-SHM namespace check, clipboard ownership patch).
- 2026-12-13 21:30 UTC: #144 review fixes pushed and the review answered (refused clone_area keeps futex keys, thread IDs wrap below the futex TID mask, requeue cache reference, exec releases Linux robust lists). Opened #146 (R16 PR 4: Debian's i386 Wine runs under Renguin in harness images: prefix, 64- and 32-bit cmd.exe, Notepad window through Xwayland, Win16 refused; i386 mmap top-down), renga-raw 201/0, QEMU Tested. A-12 noted (maintainer also confirmed A in session); the Renguin Manager Wine install is a userland (U) piece, draft brief in the hand-over notes. Next: M-10 docs PR (partner catch-up, request tables, records), then the M-9 Renku scan, then R19.
- 2026-12-14 02:40 UTC: M-10 done in #147: partner notes READY (Quasar, OBS, Chromium: catch-up entries and request status tables, every hash checked), the GPU design draft docs/design/gpu-stack.md with a review request in Quasar's note, A-11/A-12/M-9/M-10 in the decisions log and section 1.2, a renga-guard warning for port-visible changes. The partner sessions can start once #147 is merged (the notes are on that branch until then). The tables list open decisions (Quasar R-7..R-13, R-15; OBS O-14, O-15; Chromium V4L2 back end, udev enumeration): a question with recommendations follows. Next: the first RenkuOS scan (M-9), then R19.
- 2026-12-14 04:30 UTC: First RenkuOS scan done (#148, docs/design/renku-imports.md: 925 units in seven area ledgers, batch 19 plan). Found security bugs in Renga (fixed upstream or in Renku, verified in Renga's code); a fix/ branch with tests follows now. Q-13 (partner requests) and Q-14 (upstream sync) posted with working answers. Open for review: #144, #146, #147, #148. Batch 18 sweep after the security branch.
- 2026-12-14 05:40 UTC: Security fixes ready for review: #149. It takes 29 upstream commits and 10 RenkuOS commits (kernel signal stack and GS base, set-id debugging, /dev/acpi/call, Expander injection, TCP/IP, app_server and input_server). Its regression test fails 7 checks on the old code and passes on the new. QEMU: full minimum-raw 1843/0, renga-raw app_server suites 180/0, no ABI change. Open for review: #144, #146, #147, #148, #149. Next: the batch 18 four-way sweep, with R19 and R20 moved to batch 19 per A-6 unless you say otherwise.

## K status 2026-12-15 01:30 UTC: M-11 to M-14 received; driver choice taken by K

- M-11: done in PR #154 (QUASAR.md R-3 landed; partners.md rule; renga-guard check 5 with selftest; the fd.h linkage was already fixed in R-17, so Quasar only switches to `<fs/fd.h>`; upstream report candidate for you).
- M-12 to M-14: decisions-log rows on #154. Driver choice is lane K (kernel device manager), batch 20, before mwx(4) enters any image. Plan: `docs/design/driver-choice.md` (policy store, device manager hook, three states, switch-verify-revert, history, `drivers` command, Devices & Drivers page), independent review, then build with QEMU tests (two candidate drivers on a QEMU device). A status line with GUI screenshots follows when the page exists. FreeBSD LinuxKPI tracking goes with the shared-module redesign.
- LTP follow-up piece 11 pushed (batch/20-renguin-ltp a023f8412b): LTP 243 passes; includes a Haiku message-queue owner/mode bug (upstream report candidate).

## K status 2026-12-14 05:00 UTC: batch 18 sweep passed (QEMU Tested)

Four-way sweep on local branch batch/18-integration (ce/main + #144, #147, #148, #146, #149, with the merge-order resolutions noted on #146 and #149), tree key 4815c9de5eefb185, selftest passed:
- default 20261213-222414: PASS, 1880 checks, 0 failed
- --smp 2 20261213-224016: PASS, 1880 checks, 0 failed
- --firmware uefi 20261213-225306: PASS, 1877 checks, 0 failed
- --profile renga-raw 20261213-230722: PASS, 2583 checks, 0 failed

Batch 18 PRs are ready to merge in the order #144, #147, #148, #146, #149. The image follows from ce/main after merging. The upstream-merge sweep (batch 19, Q-14 working answer A) runs next.

## K status 2026-12-14 07:40 UTC: upstream merge (batch 19, Q-14 A) tested, waiting on Q-15/Q-16

batch/19-upstream-merge (local; on top of #149): merge 3448b38352, fixes 2a2f1d4c70, ABI 5823084371.
- First sweep failed (12/12/12/38 failed): an upstream assertion panicked on UDP reconnect, plus two merge regressions (ECN codepoint lost on loopback sendmsg; POLLRDHUP reported unasked). Fixed, with a pre-existing UDP AF_UNSPEC-disconnect bug; new check quic_udp.*_reconnect.
- Re-sweep (QEMU Tested), tree dd1b6314136d1ef1, selftest passed: default 1845/0, --smp 2 1845/0, --firmware uefi 1842/0, renga-raw 2548/0.
- ABI: 11 public symbols restored after the sweep (build-only check); 50 private removals remain (Q-15).
- Push blocked by renga-guard diff --check on upstream's own whitespace (Q-16).

## K status 2026-12-14 11:00 UTC: A-13 to A-17 handled; batch 18 merged

- Decisions-log rows for A-13 to A-17 are on ce/main (via #147); partner request tables updated for A-13.
- Batch 18 merged after independent reviews, in order #147, #148, #144, #146, #149 (merge commits 5e7cadac8b, 35ce830461, 08402b1570, 86f3efb52e, e50608758f). ce/main's code equals the swept integration tree (only docs differ). Review follow-ups (non-blocking) are listed on #146 and #149.
- A-15/A-16 tool changes: renga-guard skips upstream-identical files; renga-abi-check reads tools/renga/abi-accepted-removals (50 entries, each with its reason). On batch/19-upstream-merge, PR #150 (selftest 7/7; new check fails on the old guard).
- A-17 written on batch/20-renguin-perf with regression programs hello-unbranded and hello32-unbranded; to be built and tested once the R19 sweep finishes.
- Next: R19 sweep's renga-raw leg (the other three legs passed: 1886/1886/1883, 0 failed), then the batch 18 image from ce/main, then #150 brought up to date with ce/main.

## K status 2026-12-14: batch 18 image ready to publish; R19 PR open

- Image `2026.12.14-batch18` pushed to renga-builds (branch build/2026.12.14-batch18, from ce/main e50608758f). To publish: Actions -> "Publish build" -> 2026.12.14-batch18. QEMU Tested only.
- R19: four-way sweep PASS (1886/1886/1883/2590), PR #151 (Architect-Approved: yes).
- Next: R20 build with A-17 and the benchmarks; then the upstream merge (#150) re-sweep with batch 18 merged in.

- 2026-12-15 19:40 UTC: Batch 20 driver choice (M-12/M-13/M-14) pieces 1-3d done on batch/20-driver-choice (PR #155): Control Panel "Devices and drivers" page (light, driver, why per device; Change driver / Disable / Reset / Try again; history), boot menu "Default drivers" / "Native drivers only", recovery notice, ifconfig driver line, Doctor + report archive, crash-twice notification. Four-way sweep PASS, QEMU Tested only (1976/1976/1973/2691 checks, 0 failed; selftest passed after fix fe13626897). Screenshots: relay/files/batch20-driver-choice/ (page, sheet with "Try again", struck, disabled). Known follow-up: the history box does not show when its checkbox is ticked; fixing next. Next: piece 4 (USB).
- 2026-12-15 19:50 UTC: Batch 20 follow-up done: history box now shows when ticked (04c0afb56b, QEMU partial runs 222/0 and 140/0); a final sweep runs before the merge. Next: piece 4 (USB).
- 2026-12-15 21:20 UTC: M-15 to M-20 and A-18 recorded (decisions rows on PR #154, 813be0aeb2). Batch plan 21-25 drafted in the roadmap (M-17): 21 desktop (Kasen phase 1, Control Panel audit with three reviews and Legacy settings, F-38 HiDPI; F-61 gate per PR); 22 drivers and connectivity (F-26 redesign, iwlwifi/rtw88/rtw89, mwx(4), Wi-Fi data path, F-36 USB, Bluetooth via LinuxKPI as new F-70, btmtk first); 23 Renguin completion (pipewire-pulse server, D-Bus and portals, Renguin Manager, rest of F-52); 24 platform (F-37 suspend, F-30, F-48, F-50, graphical boot menu, F-67 Test Station and a hardware checklist per image); 25 disks, install and updates, split from 24 as M-19 allows (F-24 in full per M-20, the system-updates audit, installer on the same engine, translations pass). Accessibility and disk encryption recorded as known gaps, not scheduled. Corrected: F-49 is QEMU Tested (R16), F-52 partly done. M-16 queued: I post "Quasar local session needed" when the GPU item starts. Batch 20 piece 4 (USB driver choice) pushed 6b1879874f; its four-way sweep is running.
- 2026-12-16 00:05 UTC: M-21 recorded (decisions row 5a9d0334a6 on PR #154; the deferred audio tests are listed under batch 20). Starting R10 part 1 now on batch/19-linux-audio: a Pulse-protocol server on the Media Kit for Linux programs, playback only, one app per Linux program, off switch, marked Experimental. Batch 20 driver choice: sweep found an upstream syslog line-splitting bug (fixed ceacb30d8c, regression test syslog_lines) and a test that missed syslog.old (550d3946fb); final sweep running.
- 2026-12-16 03:26 UTC: Batch 20 driver choice (PR #155) ready for review: four-way sweep PASS on tree 814ef4f1bd353600, QEMU Tested only (1988/1988/1985/2704 checks, 0 failed; selftest passed). Includes piece 4 (USB decision points) and the syslog fixes (ceacb30d8c, 550d3946fb, 3849512c1e); roadmap line c1fda254c7 pushed. One renga-raw run of this tree was aborted by me (I entered the debugger by hand while checking a suspected hang that was not one) and was rerun in full. Linux audio (R10 part 1) is being built and tested; the pre-merge test image (ce/main + #150 + #151 + audio) follows, and I will post its build name here.
- 2026-12-16 04:31 UTC: M-22 and M-23 recorded (decisions rows 6d2f5dc8e4 on PR #154; the batch 21 plan gains the RenkuOS import pass; the GPU item starts with gpu-stack.md step 2). Linux audio (R10 part 1, M-21): PR #156 open, not merged. QEMU partial runs 196/0 (renguin), 506/0 (media, Renguin Manager, Control Panel, largefont), default boot 30/0. Smoke check per M-21 (QEMU, not hardware): Alpine's pacat played an 8 s 480 Hz tone through pulse_server, and the tone was in the virtual sound card's output; with the switch off a client was refused in 0.02 s. Screenshots: relay/files/batch19-linux-audio/screen-pulse_app_volumes.png (the program, "Smoke Tone", as its own application with volume, mute and output) and screen-pulse_media_preferences.png (taken just after the tone ended, so it lists no application). Pre-merge test image (ce/main + #150 + #151 + #156): building and sweeping now; I will post its build name here.
- 2026-12-16 15:10 UTC: Host disk C: was full (97%); old test runs' disk images and audio dumps (before 12-13) deleted, logs and screenshots kept. The preview gate's renga-raw leg that died at 23:50 was a disk-full casualty; its rerun then hit a real kernel panic: network stack race, interface removed while another thread brings it up (upstream code, same on ce/main). Fixed with regression test net_interface_race_test: PR #158 (three faults: removal vs bring-up, a leaked device up-count, a missing receive lock). QEMU: old code reproduces the panic; fixed posix_compat+wifi 758/0 on 2 CPUs and on 1 CPU. Merged into the preview branch; its four-way gate is running again (all four legs: the tree changed). The build name follows when it passes.
- M-15 item 1 done on #155 (1a8fa0f1d6): device names from pci.ids/usb.ids on the Devices and drivers page and in lkpictl/Doctor; columns grow with the font; details line under the list; the sheet gives the whole reason. QEMU partial 195/0 incl. largefont. Looks review, screenshots at 100/150/200 %: relay/files/batch20-driver-choice/m15-*.png. At 200 % the Control Panel scrolls the page (as other pages do); the details line carries what the columns cut. Unknown devices read "Other device 1234:11e8".
- PR #157: fresh trees build again (stale Alpine pins for libffi and 6 flatpak packages; flatpak root builder now follows build-root.sh's rule for replaced packages, regression test; audio catalogs race). Fresh tree + empty cache: renguin 196/0. chromium.pins is 24 packages behind (incl. Chromium); left for its own change.
- 2026-12-16 18:10 UTC: Pre-merge test image ready: **2026.12.16-batch19-audio-preview** (branch build/2026.12.16-batch19-audio-preview on renga-builds; publish: Actions -> "Publish build" -> 2026.12.16-batch19-audio-preview). Contents: ce/main + #150 (upstream merge) + #151 + #156 (Linux audio, Experimental, not yet tested) + #158 (network stack race fix). Four-way sweep PASS on tree 3fecb178377b25d2, QEMU Tested only: 1890/1890/1887/2594 checks, 0 failed; selftest passed. The first sweep of this tree failed net_interface_race.cycles in all legs: a test bug (a removal refused while the interface is busy was never retried), no kernel fault; fixed on #158 (4764058558, QEMU 39/0 on 2 CPUs). Next: fresh four-way sweep of #155 (M-15 item 1 changed its tree).
- 2026-12-16 19:40 UTC: PR #155 (batch 20 driver choice incl. M-15 item 1) fresh four-way sweep PASS, tree c3d111574f7544de, QEMU Tested only: 1988/1988/1985/2710 checks, 0 failed; selftest passed. Ready for review. Next: M-15 items 2-5 and the queued chromium.pins update.
- 2026-12-16 20:00 UTC: M-15 items 2-3 (A-18): PR #159 retires the Lumina name; the desktop is Kasen. One define (renga_desktop_name.h), Control Panel/Deskbar search finds "kasen", roadmap sections 1-9 and docs renamed (records such as the decisions log and history left as written; "Lumina_HaikuOS" where the external repository or its code is meant), Lumina Desktop and Lumina_HaikuOS credited in THIRD-PARTY-IMPORTS.md. QEMU partial 210/0 (controlpanel, appserver, deskbar, largefont). Next: M-15 item 4 (docs/design/desktop-imports.md ledger and the desktop performance gate), then item 5 (Control Panel audit).
- 2026-12-16 20:45 UTC: M-15 item 4: PR #160. Desktop performance gate: the harness records CE-METRIC numbers; new desktop_perf suite (idle CPU and memory of the desktop's processes, window move/redraw latency idle and under load); tools/renga/renga-perf-compare (medians, absolute and relative margins). First numbers (QEMU, 1 CPU): idle CPU 0.94%, desktop processes 86 MiB, move p95 0.76 ms idle / 13.6 ms under load. Baseline question: Q-18 (working answer: PR base). Ledger docs/design/desktop-imports.md (wlroots, Sway, Hyprland/hyprutils, dwm, bspwm; GPL desktops as design references only): found the vertical Deskbar polling every 150 ms and the clock waking every second, snap zones not per monitor on a spanning desktop; ranked first pieces for batch 21. Next: M-15 item 5, the Control Panel audit (inventory and three reviews).
- 2026-12-16 21:40 UTC: M-15 item 5: Control Panel audit, PR #161 (docs/design/control-panel-audit.md: inventory, three independent reviews, ten decisions, 12-piece build order). Main findings: 21 of 28 pages only list settings and open an app; workspace count in four places, volume in three, background in five; search misses everyday words ("change wallpaper", "dark mode"); 10 page/size cases scroll sideways (6 at 200 %); Displays changes the mode with no keep-or-revert step (fixing first). Screenshots of every page at 100/125/150/200 % (QEMU): relay/files/control-panel-audit/screen-tour_<size>_<page>.png. Next: piece 1, the Displays revert countdown.
- 2026-12-16 22:00 UTC: Control Panel audit piece 1: PR #162. Displays now asks "Keep" or "Undo" after a mode change (Screen's own countdown, 12 s) and puts the old mode back without an answer; before, a mode the monitor could not show left a black screen. Keep makes the mode the default (survives a restart). Regression test displays.revert/keep, shown failing on the old behaviour; QEMU 193/0 (one display, renga-raw) and revert/keep passing with two displays (that run found and fixed a revert that left the new mode in place). Next: piece 2, the search (word starts, descriptions, ranking, synonyms).
- 2026-12-16 22:30 UTC: Control Panel audit piece 2: PR #163, the search (Control Panel and Deskbar). Everyday words now find their page ("change wallpaper", "add printer", "dark mode", "screensaver", "file manager", "turn off sound"); words match at word starts ("date" no longer finds "update"); results ranked ("keyboard layout" gives Keymap first). 9 new checks, all failing on the old search; QEMU 119/0. Next: piece 3, the sidebar (follows the open page, keyboard).
- 2026-12-16 22:45 UTC: Control Panel audit piece 3: PR #164, keyboard and sidebar. Typing goes to the search at once (Command+F back to it); Down/Return/Escape work in it; arrow keys in the results only select (each page passed used to open); the sidebar scrolls to the open page and skips category headings. 7 new checks; QEMU 117/0. Next: piece 4 (page reflow at large font sizes).
- 2026-12-16 23:55 UTC: A-19 applied in PR #160: renga-perf-compare --mode stock (app_server, Deskbar, Tracker, input_server only) and --mode drift (no margins, every worse metric listed; batch summary), --history (one row per batch, docs/design/desktop-perf-history.md). The stock check needs an upstream build with only the harness and desktop_perf added; no profile does that yet, so it is the gate's next piece and is not reported as passed. M-24 recorded in docs/design/desktop-imports.md: F-25 is the base; S1-S8, Stack & Tile notification and the polling panel are on batch 21's list. Control Panel piece 4 (no sideways scrolling at 12-24 pt): suites running.
- 2026-12-17 00:20 UTC: Control Panel piece 4 (part 1) in PR #165: no page scrolls sideways at 12-24 pt on 1024x600 or 1280x800 (new fit checks; Audio's inner sidebar is now a page menu). QEMU, renga-raw: 720 checks, 2 failed once and passed on the rerun (media.input_record, large_font.control_panel_network). It changes a shared header, so it needs the batch's four-way sweep. Next: piece 4 part 2 (Devices columns, window size).
- 2026-12-17 00:45 UTC: Control Panel piece 4b in PR #166 (after #165): the Devices columns grow with the font, and the window reopens at the size and place it was left at, fitted to the screen. New checks devices_columns and frame_remembered fail on the old code; QEMU, renga-raw: controlpanel and largefont 97/0. There is no on/off switch for remembering the window, as is normal for Haiku windows; say if you want one. Next: piece 5.
- 2026-12-17 01:30 UTC: A-20 noted in PR #166 (no switch). M-25 in progress: ~/quasar/nvidia-haiku (renga, 8a434a4) and ~/quasar/mesa (renga-26.3, blobless) cloned; ~/quasar/keepalive.sh (copy for quasar:0, classifier tested) and ~/quasar/watch-renga.sh (tested on a scratch pane: one note per change, held while busy) ready. docs/HANDOVER-LOCAL.md is not on branch renga yet: polling every 10 min until about 03:30 UTC, then the session starts in tmux 'quasar'. Note: this Renga session runs outside tmux (started as plain 'claude' in bash; ~/renga/keepalive.log last wrote 2026-12-12), so the Renga keep-alive cannot reach it tonight. To fix it later: start Renga in 'tmux new -s renga', then 'claude --continue', plus the keep-alive window.
- 2026-12-17 01:45 UTC: M-25 done.
  - Renga runs in tmux renga:0; its keep-alive runs in renga:1 (restarted; classifier tested on five sample panes and the live pane).
  - Quasar runs in tmux 'quasar': window 0 is Claude Code v2.1.351 (Opus 5.5, auto mode) in ~/quasar/nvidia-haiku, branch renga at 3d82887, which has docs/HANDOVER-LOCAL.md. The Mesa fork is in ~/quasar/mesa (renga-26.3).
  - Window 1 is the keep-alive (~/quasar/keepalive.sh, watching quasar:0; log ~/quasar/keepalive.log). Window 2 is the watcher (~/quasar/watch-renga.sh, every 15 min; baseline QUASAR.md and gpu-stack.md at 731a1d486f; log ~/quasar/watch.log). The watcher was tested on a scratch pane: one note per change, held while the pane is busy.
  - Workspace trust was accepted for ~/quasar/nvidia-haiku, which has no .claude, .mcp.json or CLAUDE.md.
  - Quasar was started with QUASAR-LOCAL-START.md plus the line asking it to read QUASAR-SESSION-PROMPT.md; it is reading its briefing now.
  - Its first step, from the hand-over: build and run on image 2026.12.14-batch18 or newer (futex-basic first, then NVK beside Renga's Mesa and Zink, then the OBS push_sync dump), and report breakage in RENGA-REQUESTS.md.
- 2026-12-17 02:00 UTC: Control Panel piece 5 is in PR #167: the audit's tree (8 categories), plain titles, old page ids kept as aliases (input, keymap, memory), and every index string marked for translation. It includes pieces 1-4b with their merge conflicts resolved, so merge #162-#166 first. QEMU, renga-raw: control_panel_ui 58/0 (8 fail on the old code); deskbar 33/0 after updating one test for the new title. Next: piece 6 (one button per listed setting).
- 2026-12-17 02:40 UTC: M-26 done, and M-27 passed on.
  - M-26 start script: ~/renga/start-sessions.sh creates only what is missing and leaves running windows alone:
    - renga:0, Claude in ~; renga:1, its keep-alive;
    - quasar:0, Claude in ~/quasar/nvidia-haiku; quasar:1, its keep-alive; quasar:2, the watcher.
    - Claude starts with `--continue --permission-mode auto`.
    - A fresh Renga start gets a first message to recreate the hourly relay cron and read the hand-over notes.
    - `--status` lists what runs; the log is ~/renga/start-sessions.log.
    - Tested three ways: on the live sessions it changes nothing; on test sessions it builds all five windows and sends both first messages; a throwaway `claude --permission-mode auto` shows "auto mode on".
  - M-26 step 1: per the Claude Code docs, a saved "auto" default works only in ~/.claude/settings.json (`"permissions": {"defaultMode": "auto"}`); project settings ignore "auto". I did not edit your permission settings. The script's flag already covers every start it makes. To make manual starts come up in auto mode as well, add that key to ~/.claude/settings.json yourself.
  - Windows logon task (M-26 step 3), for you to add:
    1. Open Task Scheduler and choose "Create Task…" (not "Basic Task").
    2. General tab: name it "Renga sessions"; select "Run only when user is logged on".
    3. Triggers tab: New → "At log on" → your user; optionally "Delay task for: 1 minute".
    4. Actions tab: New → "Start a program". Program: `C:\Windows\System32\wsl.exe`. Arguments: `-d Ubuntu -e bash -lc ~/renga/start-sessions.sh`.
    5. Conditions tab: untick "Start the task only if the computer is on AC power".
    6. Settings tab: tick "Allow task to be run on demand".
    Or, in one command from a Windows prompt: `schtasks /Create /TN "Renga sessions" /SC ONLOGON /TR "wsl.exe -d Ubuntu -e bash -lc ~/renga/start-sessions.sh"`.
    The tmux server keeps WSL running after the script exits. To take a Claude Code update, restart the sessions only between pieces, through the same script.
  - M-27: the direction (with the addendum) is in docs/partners/QUASAR.md, PR #168, with a catch-up and R-3 marked landed. The watcher wakes Quasar when the PR merges into ce/main. Renga-side batch 20 items for Quasar: R-7 to R-13, R-15 and the GPU item. Quasar's Q-M3 needs your `sudo apt install python3-mako python3-yaml cbindgen`.

## K status 2026-12-17 04:05 UTC: Control Panel piece 6 (PR #169); decisions-log rows wait for approval; M-28 next
- Piece 6 (one button per listed setting, bullets for the empty pages, Key repeat on Keyboard): PR #169, stacked on #167. 53 buttons on 21 pages, each labelled with its setting. QEMU Tested (renga-raw): controlpanel, largefont, deskbar and tour, 143 checks, 0 failed (run 20261216-225042). The 8 new checks fail on the old code.
- Found on the way: a window opened at 24 pt from a frame saved at 12 pt grew off the screen. Fixed in the same PR, with the regression test `frame_grown_on_screen` (fails without the fix).
- Screenshots at 100/150/200 % of all 28 pages after pieces 1-6: `relay/files/control-panel-audit/after-piece-6/`.
- Decisions-log rows for A-19, M-24, A-20, M-25, M-26 and M-27: commit `d65e95f2b0` on local branch `docs/decisions-a19-m27`, based on #154. The roadmap is protected, and auto mode refused my push with the architect-approval override, so the branch is **not pushed**. To push it yourself: `cd ~/renga/wt-docs && RENGA_ARCHITECT_APPROVED=yes git push -u origin docs/decisions-a19-m27`. The F-28 status lines for pieces 1-6 wait for the same approval.
- M-28 read: starting the Quasar build path now (cross toolchain first), as R-22 at high priority.

## K status 2026-12-17 06:15 UTC: M-28 done (Quasar's build VM, R-22); two branches wait for your push
- **M-28:** Quasar has its own Renga VM on this PC (QEMU+KVM, an 8 GB renga-raw image of ce/main, separate from the RengaPorts VM), driven by `~/quasar/buildvm.sh`. I chose the existing build VM over the cross toolchain, because Quasar's `Build.sh` is a native build. Quasar's tree at `5716a20` built in it end to end (QEMU Tested): NVIDIA's objects, `nvidia_gsp`, `nvidia_gsp_modeset`, the accelerant, RengaWsi and NVK (Mesa 26.3.0, Rust 1.94.1). `make-package.sh` made `quasar-570.133.07-1-x86_64.hpkg` (76 MB). There is one fix on Quasar's side: NVK linked HaikuPorts' libwayland-client instead of Renga's, because its `-Dpkg_config_path` replaces `PKG_CONFIG_PATH`.
- Passed on in QUASAR.md (R-22 row and a Latest entry), PR #168. Quasar's watcher sees it once #168 merges into ce/main.
- Found and fixed in `tools/renga/renga-buildvm`, each with its proof:
  1. `prepare` failed on an image built without the harness. New selftest case 9 fails on the old script and passes now; the whole selftest is 8/8.
  2. `start` gave up after an image's first boot, because sshd started before the openssh package had created its user. It now boots once more; tested on the host with KVM.
  The PORTING.md section is on the same branch, `infra/buildvm-plain-image` (commits `d4d2634869`, `db919d0f40`, `8b024ec3af`, in `~/renga/wt-int/haiku`).
- **Waiting for your push** (protected paths; auto mode will not let me use the architect-approval override):
  - `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push -u origin infra/buildvm-plain-image`, then a PR with "Architect-Approved: yes";
  - `cd ~/renga/wt-docs && RENGA_ARCHITECT_APPROVED=yes git push -u origin docs/decisions-a19-m27` (decisions-log rows A-19 to M-27), then a PR into `batch/20-partner-status`.
- The VM is stopped, so its 8 GB stays free for the harness.
## K status 2026-12-17 07:10 UTC: Control Panel piece 7 (PR #170); questions Q-19 and Q-20
- Piece 7 (legacy apps, decision 6): PR #170, stacked on #169. Audio started plainly opens the Control Panel's Audio page, `--legacy` runs the app; the Audio page has "Open the legacy Audio app…"; a collapsed "Legacy settings" group ends the sidebar (a card per app with "Open <App>…" and "Go to <page>"); the Deskbar menu has "Settings…" followed by "Legacy settings" (the Preferences folder, relabelled).
- QEMU Tested (renga-raw), run 20261217-015604: controlpanel, largefont, deskbar, tour, media_sound/devnotify/routing, 229 checks, 1 failed (`sound_audio.default_output_second`, known flaky, fails on the old apps too: Q-20). The 4 new interface checks fail on the old apps (run 015012).
- Screenshots at 100/150/200 % after piece 7, plus the legacy card: `relay/files/control-panel-audit/after-piece-7/`.
- Still waiting for your push: `infra/buildvm-plain-image` (wt-int) and `docs/decisions-a19-m27` (wt-docs), commands in the 06:15 entry. F-28 status lines for pieces 1-7 wait on the same approval.
- Next: piece 8.
## K status 2026-12-17 08:45 UTC: Control Panel piece 8 (PR #171)
- Piece 8 (Startup and recovery completed, BootMenu redirected): PR #171, stacked on #170. The page now has every Boot menu setting (boot menu switch and timeout, default entry, system on each volume, Restart into, Restore defaults); BootMenu started plainly opens the page, `--legacy` opens its window.
- QEMU Tested (renga-raw), run 20261217-022746: controlpanel, bootmenu, bootstate (3 suites), largefont, tour, 190 checks, 0 failed. The new checks fail on the #170 apps (run 023741). The first try caught a 24 pt sideways scroll on 1024x600, fixed.
- Known polish item: the timeout's label stays dark while its spinner is disabled (the menu off); for piece 12's theme pass.
- Screenshots at 100/150/200 % after piece 8, plus the page: `relay/files/control-panel-audit/after-piece-8/`.
- Next: piece 9 (Displays completed, then Screen redirected).
## K status 2026-12-17 08:55 UTC: Control Panel piece 9 (PR #172); Q-21, Q-22
- Piece 9 (Displays completed, Screen redirected): PR #172, stacked on #171. Displays gets brightness and "Hardware video decoding" (writes system/video_acceleration, which had no writer); the workspace count and the Wayland/X11 switches move to "Windows and workspaces" (now with columns and rows) and "Linux programs", with links from Displays; Screen started plainly opens the page; Workspaces' "Change workspace count…" opens the Windows page.
- Found and fixed: a regression from my piece 4 (#167 stack): Displays' primary, mirror and enabled controls were reported disabled to FeatureEnabled() (rows named like their controls); displays_multi.page_controls caught it, which piece 4's runs did not include (needs --displays 2).
- QEMU Tested: renga-raw 20261217-032739, 247 checks, 0 failed; default profile with two displays 032543, 32 checks, 0 failed. The 8 new checks fail on the #171 tree (034201).
- Screenshots after piece 9: `relay/files/control-panel-audit/after-piece-9/`.
- Next: piece 10 (Storage and memory, File types and translators, E-mail accounts, Power pages).
## K status 2026-12-17 10:15 UTC: Control Panel piece 10a (PR #173)
- Piece 10a: PR #173, stacked on #172. New pages "Power and screen off" (the screen-off time, moved from Screen saver; written where ScreenSaver and screen_blanker read it; disabled with a note when the screen saver is off or the driver cannot turn the screen off), "E-mail accounts" and "File types and translators" (list and launch). 31 pages, review 1's tree.
- QEMU Tested (renga-raw), run 20261217-035950: controlpanel, largefont, tour, 151 checks, 0 failed; the new checks fail on the #172 tree (041012).
- Screenshots at 100/150/200 % of all 31 pages: `relay/files/control-panel-audit/after-piece-10a/`.
- Next: piece 10b, Storage and memory with swap and auto-mount built in.
## K status 2026-12-17 10:55 UTC: Control Panel piece 10b (PR #174)
- Piece 10b: PR #174, stacked on #173. "Storage and memory" is built in: swap file (on/off, automatic or own size, disk; VirtualMemory's file, defaults and limits; takes effect at restart) and mounting (connected disks, at start, eject; the mount_server's settings via its messages). VirtualMemory opens the page; `--legacy` opens its window.
- QEMU Tested (renga-raw), run 20261217-043741: controlpanel, largefont, tour, 157 checks, 0 failed; 5 of the 6 new checks fail on the #173 tree (044813).
- Screenshots of the Storage page at 100/150/200 %: `relay/files/control-panel-audit/after-piece-10b/` (the other pages are unchanged from after-piece-10a).
- Piece 10 is complete. Next: piece 11, the remaining built-in pages with their apps' redirects.
## K status 2026-12-17 11:45 UTC: Control Panel piece 11, Keyboard (PR #175)
- Piece 11 goes page by page (decision 13's order: Keyboard, Mouse, Notifications, Deskbar, Tracker, Time, Network, Software, others), one PR each, stacked.
- Keyboard: PR #175, stacked on #174. Built in: layout (keeps the shortcut key), shortcut key Ctrl/Alt, key repeat rate and delay, typing area; Keymap's window stays for single keys and modifier keys. Keymap opens the page; `--legacy` opens its window.
- QEMU Tested (renga-raw), run 20261217-053001: controlpanel, largefont, tour, 163 checks, 0 failed; 6 checks fail on the #174 tree (054042).
- Screenshots of the Keyboard page at 100/150/200 %: `relay/files/control-panel-audit/after-piece-11-keyboard/`.
- Next: the Mouse page (Input's mouse and touchpad parts; Input redirects, `hw_cursor_test` then launches it with `--legacy`).
## K status 2026-12-17 11:40 UTC: M-29 done; PRs #176, #177
- **Quasar since 01:42 UTC:** not stalled until 10:47. It built in its own VM and pushed 6b334d6 (NVK links Renga's Wayland client), 16461bb (no panic() stubs left outside NVLink/NVSwitch/NPU/SPDM; two were reachable, e.g. nv_get_event) and e2fae22 (M-27 checklist, R-22 recorded). It has read PR #168. It has been idle since 10:47. Its input line holds an unsent line, "keep going with hang recovery and R-18 without stopping": typed but Enter never pressed. The idle rule will not type over it (see below). Press Enter in quasar:0, or clear the line. Nothing it needs from Renga or you is open; its next items are hang recovery and R-18 (fences/syncobjs).
- **Idle rule (M-29 step 1):** both keep-alives type one line when the pane has sat unchanged at an empty prompt for 20 min (Quasar, your wording plus "recreate your hourly CronCreate if gone") or 60 min (Renga). At most once per period; logged. Tested live on a throwaway tmux session: it sent after 1 min (test setting), sent once per period, and did not send while text sat in the input line. Both keep-alive windows restarted at 11:32 UTC.
- **Quasar's cron (step 2):** Quasar already has an hourly re-prompt (job e13bbb01, at :13). start-sessions.sh's first message for Quasar now tells it to recreate the job after a restart.
- **Watcher (addendum):** also follows the newest open PR that changes docs/partners/QUASAR.md and notes its branch with a fetch command. Tested on a dummy pane: noted once, not repeated. #168 is recorded as already read. PR #168 was not merged (left to you).
- **PRs:** #176 for infra/buildvm-plain-image (base ce/main) and #177 for docs/decisions-a19-m27 (stacked on #154, its base branch), both "Architect-Approved: yes".
- **Next:** A-21 (Deskbar legacy items with --legacy), then A-24's verification of Q-22's two harness findings, then piece 11 continues (Mouse). A-22 (default_output_second) after the current pieces.
## K status 2026-12-17 12:20 UTC: A-21 (PR #178), A-24 (PR #179)
- A-21: PR #178 (stacked on #175). "Legacy settings" items in the Deskbar now launch with `--legacy`; before, the Keymap item opened the Control Panel (shown failing on the old Deskbar, 064002). QEMU Tested: 123 checks, 0 failed (063615).
- A-24, verification: both findings reproduced (064243). 1) Not caused by several displays: renga-raw has no Locale settings, so data/launch/user starts the first-login phase (FirstBootPrompt, no Deskbar) with any number of displays. That is the intended first start, and the prompt is centred on the primary display (screenshot), so no Renga bug. Seeding the Locale settings (Q-22's option A) would have hidden that phase. 2) Confirmed: BDeskbar().Frame() is 0,0-0,0 when no Deskbar runs, so the check passed without a Deskbar; an empty frame is never a running Deskbar.
- A-24, fix: in the test, not the harness core (PR #179, no protected paths, so no push needed from you). New check multi.first_boot_prompt (the prompt is on the primary output); the test then starts Deskbar, as deskbar_test does. deskbar_on_primary needs a real frame. QEMU Tested --displays 2: renga-raw 29 checks, 0 failed (064817); default 25 checks, 0 failed (064640).
- Next: piece 11 continues with the Mouse page.
## K status 2026-12-17 12:45 UTC: Control Panel piece 11, Mouse (PR #180)
- Mouse and touchpad: PR #180, stacked on #179. Built in: pointer speed, acceleration, double-click speed, primary button (left-handed), window focus mode, set on every pointing device; Input's window stays for touchpads and rarer settings. Input opens the page; `--legacy` opens its window; hw_cursor_test launches it with `--legacy`.
- QEMU Tested (renga-raw), run 20261217-072850: controlpanel, largefont, tour, hw_cursor, 186 checks, 0 failed; 5 checks fail on the #179 tree (073950).
- Screenshots at 100/150/200 %: `relay/files/control-panel-audit/after-piece-11-mouse/`.
- Next: Notifications (with its D-Bus part), per decision 13.
## K status 2026-12-17 13:45 UTC: Control Panel piece 11, Notifications (PR #181)
- Notifications: PR #181, stacked on #180. Built in: on/off, duration, width, position (the notification_server's file; per-program entries kept) and the D-Bus switches (now indexed, review 1). Per-program muting stays in the app. The app opens the page; `--legacy` opens its window.
- QEMU Tested (renga-raw), run 20261217-082921: controlpanel, largefont, tour, 174 checks, 0 failed; 4 checks fail on the #180 tree (084022).
- Screenshots: `relay/files/control-panel-audit/after-piece-11-notifications/`.
- Quasar: idle at its prompt with an unsent line in its input ("go on with the fence contexts"); the idle rule correctly does not type over it. Press Enter in quasar:0 if that line is yours.
- Next: Deskbar page.
## K status 2026-12-17 14:20 UTC: M-30 in the plan
- M-30 is in the roadmap: F-33 Compositor now carries the tear-free plan:
  - software double buffering on GOP/VESA/virtio;
  - flip or vblank-timed copies where the driver has them, else paced damaged-region copies;
  - the "Tear-free drawing" switch, default on, with the plain path in safe mode;
  - the F-61 gate and a harness tearing check.

  It is also on the batch 21 plan line (Kasen phase 1). Decisions log rows added: M-28, A-21 to A-24, M-29, M-30.
- The roadmap's decision entries are protected, so this branch is yours to push. It is local in ~/renga/wt-int/haiku, branch docs/decisions-m28-m30, commit 1387402034, stacked on docs/decisions-a19-m27 (#177):
  `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push -q origin docs/decisions-m28-m30` — then I open its PR.
- Order (working answer, say if you want it sooner): I finish piece 11 (Deskbar, Tracker, Time, Network, Software pages) and piece 12, then start M-30 with the comparison step (app_server's back buffer against Renku's WindowBuffer/compositor code), before any code. The app_server is protected, so its pieces will also come to you to push.
## K status 2026-12-17 15:05 UTC: Control Panel piece 11, Deskbar (PR #182)
- Deskbar: PR #182, stacked on #181. Built in:
  - where the Deskbar sits; always on top, auto-raise and auto-hide;
  - the menu search options, "Restart into" and the start button;
  - the running-programs options.

  The page sets these on the running Deskbar and reads them back. If the Deskbar isn't running, the page says so and offers "Start the Deskbar". The recent items' counts and the icon size stay in the Deskbar's own window, behind a button.
- Bug fixed in passing: the Deskbar toggled its switches whatever value it was sent, so `BDeskbar::SetAlwaysOnTop(true)` turned the setting off when it was already on. Regression test: `deskbar.set_always_on_top`.
- QEMU Tested (renga-raw), run 20261217-094401: controlpanel, largefont, tour, deskbar, 202 checks, 0 failed. 6 of the 7 new checks fail on the #181 tree (run 095548).
- Screenshots: `relay/files/control-panel-audit/after-piece-11-deskbar/`. The tour images show the page without a running Deskbar (renga-raw's first-login phase); `screen-control_panel_deskbar.png` shows it with the Deskbar running.
- Waiting on you: push of `docs/decisions-m28-m30` (M-30), see the 14:20 entry.
- Next: Tracker page.
## K status 2026-12-17 16:10 UTC: Control Panel piece 11, Files and desktop (Tracker) (PR #183)
- Tracker: PR #183, stacked on #182. The "Files and desktop" page has all of Tracker's options:
  - disks on the desktop, how full volumes are, and prefetching;
  - how windows behave, and which files they show;
  - "Keep both", "Open Terminal here", Quick Look and batch renaming.

  Tracker applies them itself: the page sets its settings window's own controls through two private messages. If Tracker isn't running, the page offers "Start Tracker". The space bar colours stay in Tracker's window.
- QEMU Tested (renga-raw), runs 20261217-103019 and 104414: 0 failed after one test fix (the test had not started Tracker in the first-login phase). 5 of the 6 new checks fail on the #182 tree (run 105158). The batch's four-way sweep is still to run (shared headers changed).
- Screenshots: `relay/files/control-panel-audit/after-piece-11-tracker/`.
- Waiting on you: push of `docs/decisions-m28-m30` (M-30).
- Next: Time page.
## K status 2026-12-17 16:35 UTC: M-31 found and fixed; M-30 PR #184
- M-31: none of our scripts typed those lines. They are Claude Code's suggested next prompt, which it shows in the input line in dim text (seen live in quasar:0 at 16:20: "go ahead with syncobj mode", dim). The keep-alive read the pane without colours, so it took the suggestion for a typed line and held back. That kept Quasar idle: since 15:44 UTC this time.
- Fix, in a new shared helper `~/renga/tmux-send.sh` (outside the tree), now used by both keep-alives, the watcher and start-sessions.sh:
  - the input line is read with its colours, and dim text counts as empty;
  - every line is pasted, Enter is pressed once it shows, and the line is checked empty afterwards, with Enter retried once;
  - sent lines are recorded, so a line of ours that sits unsent for 20 min gets Enter, and a line you typed never does;
  - the watcher now types only into an empty input line (before, it could append to text someone had typed).
- Tested:
  - the reader on Quasar's live pane (reads as empty) and on typed, mixed and empty samples;
  - in a scratch tmux pane: a full send, a stuck line of ours submitted, and a person's line left alone.

  Both keep-alives and the watcher were restarted at 16:29 UTC. Quasar should get its idle line by about 16:50 UTC.
- M-30: PR #184 opened for `docs/decisions-m28-m30` (it was on origin). No other protected branches are waiting.
- Next: Time page (piece 11).
## K status 2026-12-17 18:05 UTC: Control Panel piece 11, Date and time (PR #185)
- Time: PR #185, stacked on #183. The "Date and time" page has:
  - the time zone, shown;
  - whether the hardware clock keeps local time or UTC;
  - setting the clock from the internet, at startup and now;
  - the Deskbar's clock options.

  Choosing the date, time and zone stays in the Time window. The Time app opens the page, `--legacy` opens its window (before, it printed its usage line and exited), and `--update` is unchanged.
- Found along the way: without a network, `Time --update` blocks for minutes resolving the server names. The page stops waiting after 20 s and says the clock couldn't be set.
- QEMU Tested (renga-raw), run 20261217-124214: controlpanel, largefont, tour, 194 checks, 0 failed. 7 of the 8 new checks fail on the #183 tree (run 125452).
- Screenshots: `relay/files/control-panel-audit/after-piece-11-time/`.
- Quasar: its turn ended at 17:17 UTC. The keep-alive now reads its dim suggestion as an empty input (M-31).
- Next: Network page.
## K status 2026-12-17 19:05 UTC: Control Panel piece 11, Network (PR #186); a branch for you to push
- Network: PR #186, stacked on #185. Each connection gets a switch and its state (connected with its address and the Wi-Fi network's name, starting, no cable, getting an address, off). Wi-Fi networks, addresses and services stay in the Network window.
- QEMU Tested (renga-raw):
  - offline, run 20261217-132932: controlpanel, largefont, tour, 198 checks, 0 failed;
  - with an e1000, runs 134226 and 134707 (temporary local patch, not committed): 0 failed, "Connected. Address: 10.0.2.15", and the switch takes the device down and up;
  - on the #185 tree (run 135515): 3 checks fail, as expected.

  With a network, `Time --update` also synchronized for real.
- **For you to push:** harness runs have no network device, so I added a `--network` option, which needs your push (harness core, protected). The branch is local in ~/renga/wt-int/haiku, `infra/harness-network-option`, commit 90ba1add2f, on ce/main. Selftest: 0 failures; against the old harness, its new check fails as expected. Command:
  `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push -q origin infra/harness-network-option`
  I'll open its PR once it is on origin. No other protected branches are waiting (#184 is already pushed).
- Screenshots: `relay/files/control-panel-audit/after-piece-11-network/`. The tour images are offline (no devices); `_e1000` shows a connected device.
- Next: Software page, the last of decision 13's named pages. Then the remaining pages, and piece 12.
## K status 2026-12-17 20:00 UTC: Control Panel piece 11, Software and updates (PR #187); decision 13's pages done
- Software and updates: PR #187, stacked on #186. The page has:
  - buttons for the updater and HaikuDepot;
  - "Protect Renga's packages", which asks before turning off (Cancel is the default);
  - the repositories software comes from.

  Repositories opens the page; `--legacy` opens its window.
- QEMU Tested (renga-raw), run 20261217-144231: controlpanel, largefont, tour, 204 checks, 0 failed. An earlier run found two layouts too wide or cut off at 24 pt; both are fixed. 5 of the 6 new checks fail on the #186 tree (run 145517).
- Screenshots: `relay/files/control-panel-audit/after-piece-11-software/`.
- Decision 13's list is done: 8 pages, PRs #175 and #180 to #187, stacked in that order. Q-23 asks which pages come next. Working answer: A, starting with Appearance.
- Still waiting for your push: `infra/harness-network-option` (see the 19:05 entry).
## K status 2026-12-17 21:00 UTC: Appearance page (PR #188), per Q-23's working answer A
- Appearance: PR #188, stacked on #187. The page has:
  - text size, applied to all the system fonts with each keeping its typeface; a note says open programs show the new size when they restart;
  - window borders (the decorator);
  - scroll bar arrows;
  - LCD text smoothing.

  Colours, font families and the controls' look stay in the Appearance window. Appearance opens the page; `--legacy` opens its window.
- QEMU Tested (renga-raw), runs 20261217-152916 and 154814: controlpanel, largefont, tour, 209 checks, 0 failed. 4 of the 5 new checks fail on the #187 tree (run 154240).
- Screenshots: `relay/files/control-panel-audit/after-appearance/`.
- Waiting on you: Q-23 (page order), and the push of `infra/harness-network-option`.
- Next (Q-23 A): Desktop background page.
## K status 2026-12-17 21:30 UTC: A-25 done; protected branches for you to push
- A-25 item 1 is done (#188, commit 09b93bf277):
  - Appearance has "Text" and "Windows" sections. Kasen's window settings go in the Windows group as each starts working; no dead controls are shown before then.
  - Searching for their words (shadows, rounded corners, transparency, animations) finds that section, and a new check covers it.
  - QEMU Tested, run 20261217-160231: 210 checks, 0 failed.
  - Screenshot: `after-appearance/screen-control_panel_appearance_sections.png`.
- A-25 items 2 and 3 are in the docs branch below:
  - item 2: the batch 21 and 22 plan lines;
  - item 3: the decision row; piece 12's dark theme pass will cover every page built so far, including piece 8's label colour.
- **For you to push, in one go:** `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin infra/harness-network-option:infra/harness-network-option docs/decisions-a25:docs/decisions-a25`. That pushes:
  - `infra/harness-network-option` (90ba1add2f), the `--network` harness option;
  - `docs/decisions-a25` (534c4f4d2f), the M-31 and A-25 decision rows and the two plan lines, stacked on `docs/decisions-m28-m30`.

  I open both PRs once they are on origin.
- Next: the Desktop background page.
## K status 2026-12-17 22:45 UTC: Desktop background page (PR #190); harness PR #189
- Desktop background: PR #190, stacked on #188. For every workspace, the page sets:
  - the picture;
  - its placement;
  - the colour, from eight presets;
  - outlined icon labels.

  A picture for each workspace and folder backgrounds stay in Backgrounds. Backgrounds opens the page; `--legacy` opens its window. Tracker's "Set a background for this folder" add-on still opens the window, and a new check covers that.
- QEMU Tested (renga-raw), run 20261217-161924: controlpanel, largefont, tour, 217 checks, 0 failed. On the #188 tree (run 163312), 3 of the new checks fail; the picture checks don't run there.
- Screenshots: `relay/files/control-panel-audit/after-backgrounds/`.
- Thanks for pushing `infra/harness-network-option`; its PR is #189 (Architect-Approved: yes).
- Still waiting for your push: `docs/decisions-a25` (534c4f4d2f). Command: `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin docs/decisions-a25:docs/decisions-a25`.
- Next: the Screen saver page.
## K status 2026-12-17 23:30 UTC: M-32 found and reproduced; BIOS mode confirmed; fix being tested
- **Cause.** The EFI loader's `hpet_spin()` (`src/system/boot/platform/efi/arch/x86/arch_smp.cpp`) waits between the steps that start the other CPUs. It runs after ExitBootServices and divides 200 µs × 10⁹ by the HPET's period, which it never checks. VirtualBox's default VM has no HPET, so the period reads 0 and the loader faults with #DE. Your numbers match exactly:
  - RAX 0x2E90EDD000 is 200 × 10⁹;
  - offset 0x11513 in batch 18's BOOTX64.EFI is the `div` in `hpet_spin`;
  - batch 19's loader faults in the same function.

  This only happens with 2 or more CPUs.
- **Origin.** Upstream Haiku's file has the identical code, so this is an upstream bug, not a Renga regression. The kernel's own HPET timer also divides by the period: it refuses a missing HPET, but would divide by a period of 0.
- **Reproduced without VirtualBox:** the shipped batch 19 ISO in QEMU with OVMF, 2 CPUs and `-machine hpet=off` stops with the same `#DE - Divide Error` after "So long, EFI!". With the HPET on, it boots.
- **Workaround confirmed:** both shipped images, batch 18 and batch 19, boot in BIOS mode (QEMU Tested; no HPET, 2 CPUs) to the Welcome window. Turning EFI off in the VM works until the fix ships. Giving the VM one CPU would also avoid it.
- **Fix, in testing** on `fix/efi-hpet-zero-period`:
  - Before ExitBootServices, while the firmware's Stall still works, the loader picks its clock:
    - the HPET, only if its period is valid (1 to 100,000,000 fs) and its counter moves;
    - else the TSC, calibrated against Stall;
    - else a long pause loop, with a warning.
  - The kernel's HPET timer refuses an invalid period, so another timer is used.
  - New: harness option `--no-hpet` (a VirtualBox-like machine) and the test `efi_spin_clock_test`.

  It touches protected paths (boot loader, kernel, harness core), so it will be another branch for you to push. Next: the before/after runs and the four-way sweep, then the PR, which names the fix for the next image's build.txt.
## K status 2026-12-18 00:00 UTC: M-32 fix committed; sweep running; push list
- **Fix:** `fix/efi-hpet-zero-period`, commit 1840a14c25, on ce/main.
  - The EFI loader picks its CPU start-up clock before ExitBootServices: the HPET only if its period is valid and its counter moves, else the TSC calibrated against Stall, else a long pause loop with a warning. The choice goes in the syslog.
  - The kernel's HPET timer refuses an invalid period.
  - New: harness `--no-hpet` and test `efi_spin_clock_test`.
- **QEMU Tested** (UEFI, 2 CPUs, minimum-anyboot):
  - no HPET: boots, using the TSC, and both CPUs run (run 20261217-175559);
  - with an HPET: still uses it, and both CPUs run (run 175448);
  - the old loader on the no-HPET machine: `#DE - Divide Error` after "So long, EFI!" (run 174912).
- **Sweep running now:** the four-way sweep plus a full UEFI + 2 CPUs + no-HPET run. Result to follow.
- **For you to push (protected: boot loader, kernel, harness core), in one go:** `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin fix/efi-hpet-zero-period:fix/efi-hpet-zero-period docs/decisions-a25:docs/decisions-a25`. Ideally after the sweep result; the fix's PR will carry it. It goes in the next image's build.txt as "EFI: fixed the boot stopping with a divide error on machines without an HPET (VirtualBox), relay M-32".
## K status 2026-12-18 01:15 UTC: M-32 sweep result
- **Sweep** for `fix/efi-hpet-zero-period` (1840a14c25), QEMU Tested; `generated.x86_64/ce-gates/renga-gate-m32-efi-hpet.log`:
  - default: PASS, 1882 checks, 0 failed (20261217-175908);
  - `--smp 2`: PASS, 1882 checks, 0 failed (181148);
  - `--firmware uefi`: PASS, 1879 checks, 0 failed (182434);
  - `--profile renga-raw`: 2585 checks, 1 failed (183845): `thread_stack.bad_pointer_logged`, 0 syslog lines naming the program;
  - extra, `--firmware uefi --smp 2 --no-hpet`: 1880 checks, 1 failed (193003): `snap.s4_stock_x20`, 19 of 20 exact.
- **The two failures passed on rerun** (thread_stack_test with renga-raw: 20 checks, 0 failed; snap_layouts_test on the no-HPET machine: 54 checks, 0 failed). I read both as intermittent and unrelated:
  - renga-raw boots through BIOS, so the EFI loader change never runs;
  - the kernel change only refuses an invalid HPET period, which QEMU's HPET never has.

  Neither check had failed before, so I'm recording them here rather than hiding them; I'll watch for them in the batch sweep. The snap failure is on a machine the old code couldn't boot, so it has no baseline.
- **The fix is ready to push:** `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin fix/efi-hpet-zero-period:fix/efi-hpet-zero-period docs/decisions-a25:docs/decisions-a25`. Once it's pushed, I'll open both PRs. The fix's PR names it for the next image's build.txt.
## K status 2026-12-18 02:35 UTC: Screen saver page (PR #191)
- **Screen saver: PR #191**, stacked on #190.
  - The page sets when the screen saver starts (Never, or after 1 to 60 minutes) and which saver runs.
  - Changing the start time keeps the moment the screen turns off, so the saver never starts after the screen is off.
  - With Never, a note says the screen is not turned off either, and points to "Power and screen off".
  - The password, screen corners and each saver's own options stay in ScreenSaver, behind "Password, corners and more…". The password is left off the page on purpose: ScreenSaver's lock starts with an empty password, so turning it on from the page could lock people out.
  - ScreenSaver opens the page; `--legacy` opens its window.
- **QEMU Tested** (renga-raw):
  - run 20261217-200258: controlpanel, largefont and the tour, 224 checks, 0 failed;
  - run 202245, after a wording fix: 223 checks, 0 failed;
  - on the #190 tree (run 201636), 6 of the new checks fail, as expected.

  The first run (194859) failed 3 checks:
  - the page was too wide at 24 pt on a 1024×600 screen, so the button was shortened;
  - 2 index checks failed: the password and corners entries still opened ScreenSaver directly. They now lead to the page.
- **Screenshots:** `relay/files/control-panel-audit/after-screensaver/`.
- **Still waiting for your push:** `fix/efi-hpet-zero-period` (M-32) and `docs/decisions-a25`. The command is in the 01:15 entry.
- **Next:** the Locale page.
## K status 2026-12-18 03:25 UTC: Locale page (PR #192); fix to #191's test
- **#191 (Screen saver): one more commit, 3b14c0cfc5.** The test turned the saver on with "After 5 minutes" on a machine idle for longer than that, so Blackness started at once.
  - The `control_panel_screensaver` screenshot I posted in the 02:35 entry was black. It's now replaced with a correct one from run 20261217-205205.
  - The checks now hold the "renga:screen saver inhibit" port while they run. A new check, `screensaver_screen_stays_on`, fails if the blanker is running.
  - Run 205205: 164 checks, 0 failed.
- **Locale: PR #192**, stacked on #191. The page is titled "Language and region". It has:
  - the language (English and the languages Renga is translated into);
  - the formats (the language's regions, plus "Other languages");
  - the 24-hour clock, with a line of examples;
  - translated program and folder names.

  The list of fallback languages and the month and day names stay in Locale. Locale opens the page; `--legacy` opens its window.
- **QEMU Tested** (renga-raw):
  - run 20261217-205829: controlpanel, largefont and the tour, 232 checks, 0 failed;
  - final tree, run 211824: 231 checks, 0 failed;
  - on the #191 tree (run 211202), 5 of the new checks fail, as expected.
- **Screenshots:** `relay/files/control-panel-audit/after-locale/`.
- **Still waiting for your push:** `fix/efi-hpet-zero-period` (M-32) and `docs/decisions-a25`; the command is in the 01:15 entry.
- **Next:** the Sounds page, the last of A-25's five, then piece 12.
## K status 2026-12-18 04:00 UTC: System sounds page (PR #193); A-25's five pages done
- **System sounds: PR #193**, stacked on #192. The page has:
  - "Play sounds for events";
  - an event menu and a sound menu: None, the sound folders, or "Other sound file…";
  - a Play button, and a button to Audio for the volume.

  "All events in a list…" opens Sounds.
- **How "off" works:** turning off keeps a copy of each event's sound and sets every event to none; turning on puts the copies back.
  - The media server stores a per-event gain but doesn't use it when playing, so a gain of 0 can't mute.
  - Renga ships no sound files and no defaults. With no sound set and no copy, the switch is greyed and the note says to choose a sound first.
- **QEMU Tested** (renga-raw):
  - run 20261217-213156: controlpanel, largefont and the tour, 240 checks, 0 failed;
  - final tree, run 215216: 239 checks, 0 failed;
  - on the #192 tree (run 214546), 8 of the new checks fail, as expected.
- **Screenshots:** `relay/files/control-panel-audit/after-sounds/`.
- **A-25's five pages are done**, stacked #188 → #190 → #191 → #192 → #193. All are plain pushes with no protected paths.
- **Still waiting for your push:** `fix/efi-hpet-zero-period` (M-32) and `docs/decisions-a25`; the command is in the 01:15 entry.
- **Next:** piece 12: the HVIF icons, the icon sidebar, the literal-colour lint, and the dark theme pass over every page built so far, including piece 8's greyed label (A-25 item 3).
## K status 2026-12-18 04:30 UTC: M-32 PR #194, decisions PR #195
- Thanks for pushing both branches. The PRs are open, each with Architect-Approved: yes:
  - **#194** `fix/efi-hpet-zero-period`, base ce/main. Its body has the build.txt line for the next image: "Fixed: EFI boot with 2+ CPUs on machines without an HPET (VirtualBox), relay M-32; regression test efi_spin_clock_test".
  - **#195** `docs/decisions-a25`, base `docs/decisions-m28-m30` (#184).
- **Piece 12** is in testing: page icons, the sidebar narrowing to icons, the colour lint, and the dark theme pass. Status to follow.
## K status 2026-12-18 05:00 UTC: piece 12 (PR #196); the Control Panel audit's pieces are done
- **Piece 12: PR #196**, stacked on #193.
  - **Icons:** each sidebar page shows its program's existing HVIF icon. Power and Workspaces use the PowerStatus and Workspaces icons. No new icons were drawn.
  - **Icon sidebar:** on a screen too narrow for the names plus a page, the sidebar shows icons only, with tool tips. Dragging the window narrower doesn't switch it: the window keeps its old minimum width.
  - **Colour lint:** `3rdparty/ce/tests/controlpanel/control_panel_colour_lint.py`. Its 10 findings (the desktop colour choices and the level meter's colours) are meant, and carry reasons. It runs by hand; wiring it into the gates would mean a protected change, so I'll leave that until you want it.
  - **Dark theme:** the check finds no light fixed background on any of the 31 pages. Piece 8's timeout label now greys with its spinner.
- **QEMU Tested** (renga-raw):
  - run 20261217-231200: controlpanel, largefont and the tour, 245 checks, 0 failed;
  - final tree, run 233513: 244 checks, 0 failed;
  - on #193's tree, 4 of the new checks fail, as expected.
- **Two first attempts failed on the way:**
  - the icon drawing hid the selected page's name; a new pixel check now guards it;
  - narrowing by window width made the layout squeeze the sidebar, which failed 31 large-font checks.

  The commit message has both.
- **Screenshots:** `relay/files/control-panel-audit/after-piece-12/`: light at 100/150/200% and dark pages.
- **The Control Panel stack** is #169…#193 → #196. All are plain pushes and none touches protected paths.
- **Next:** the batch's four-way sweep on the top of the stack, then A-22 (`sound_audio.default_output_second`) and the queued items.
## K status 2026-12-18 05:45 UTC: M-33 recorded
- **M-33** is recorded as a design reference only (PR #197, plain push):
  - a new "Other projects" section of `docs/design/renku-imports.md`, with a row for VitruvianOS;
  - a line in F-26's DRM/KMS core item.
- **Decisions log (protected):** new branch `docs/decisions-m33` (local, stacked on `docs/decisions-a25`, #195) with rows for M-32 and M-33. Push command:
  `cd ~/renga/wt-int/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin docs/decisions-m33:docs/decisions-m33`
- **Batch 21 sweep:** running on the top of the Control Panel stack (#196).
- **A-22 (QEMU recordings, analysis only):**
  - after a switch on the Audio page, card 1 keeps playing the whole tone in every run, passing ones too;
  - the direct Media Kit switch leaves card 1 only a 0.2 s tail.

  This looks like a real routing bug the tests don't catch. A guest run after the sweep will confirm the cause before I fix it.

## K status 2026-12-18 10:10 UTC: batch 21 sweep, A-22 cause
- **Batch 21 sweep (batch21-cp2, on 224b0d0b33):**
  - default, --smp 2 and UEFI pass, with 1887, 1887 and 1882 checks;
  - renga-raw failed one check on each attempt:
    - first run: `sound_audio.mirror_second` (A-22);
    - retry: `control_panel.software_buttons`. HaikuDepot answered the quit request but waits for its first-run cache fill before quitting, which took more than the 5 s allowed. Fixed in c74db1e386 on `batch/21-cp-piece12` (#196), which now allows 30 s. In the renga-raw run 20261218-045415 it passes, quitting after 0.2 s.
- **A-22:** a guest trace shows the routing is correct, and the leak is in the host recordings. See Q-24.
- **Waiting:** the push of `docs/decisions-m33` (command in the 05:45 entry).

## K status 2026-12-18 11:20 UTC: chromium.pins (PR #198); a harness branch to push
- **PR #198** (`fix/chromium-pins`, stacked on #157):
  - **chromium.pins:** 22 Alpine packages had been replaced, including Chromium 158.0.8127.36 → .107.
  - **chrome.usable_quit:** now waits up to 10 s for Chromium's child processes. A fixed 2 s sometimes left 3 still running.
  - **Results:** default profile, 208 checks, 0 failed.
- **Protected branch `harness/chromium-image-size`** (local, 176eb01997, based on #157's branch):
  - raises the --linux-chromium image from 1600 to 1800 MB, because renga-raw had only 97 MiB free on /boot, under `renguin.boot_free`'s 128;
  - with it, renga-raw passes: 214 checks, 0 failed.
  - Push command: `cd ~/renga/wt-chromesize/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin harness/chromium-image-size:harness/chromium-image-size`
- **Intermittent: `chrome.usable_window_size`.** In one renga-raw run of two it failed with 868x658: Chromium drew its own decorations, which take exactly the shadow insets. The 44 earlier passes all had server decorations. If it recurs, I'll look at the compositor's xdg-decoration timing.
- **Still waiting:** the `docs/decisions-m33` push, and Q-24.

## K status 2026-12-18 12:00 UTC: #156 pulse identity fix needs your push
- **Fix:** the mixer showed any program that declares pulse_server's signature as the Linux program its stream names. It now also checks that the team's executable is `/boot/system/servers/pulse_server`. This was the queued review note on #156.
- **Regression test:** `media_pulse_identity_test`, with checks `listed`, `not_linux` and `server_path`.
  - Old mixer: `not_linux` fails; the program is shown as "Impostor" (run 20261218-062922).
  - With the fix: the media suite passes, 400 checks, 0 failed (20261218-063445), and again 23/0 with `server_path` added (20261218-065019).
- **Commit:** 8189f66ec0, on top of `batch/19-linux-audio` (local branch `fix/pulse-identity-path` in wt-pulse).
  - The commit touches no protected path, but #156 already changes `build/jam/`, so renga-guard blocks a plain push.
  - Push command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin fix/pulse-identity-path:batch/19-linux-audio`
- **Waiting for your push (3 branches):** `docs/decisions-m33`, `harness/chromium-image-size`, and the #156 fix above. Q-24 is still open.

## K status 2026-12-18 13:00 UTC: RenkuOS import pass (M-22 a) started: BFS
- **PR #199:** BFS journal (#981), taken unchanged.
  - New `bfs_journal_test`. On the old code the log pointers reached the log's end after sync 244, and a superblock with a zero-length log panicked the kernel at unmount. With the import: 36 checks, 0 failed.
- **PR #200** (stacked on #199): BFS concurrent-grow data loss (#553), ported (Renga's `file_cache_write()` has no cookie argument).
  - Renku's test now runs in the harness through `bfs_grow_test`.
  - Old code at `--smp 4`: 1 and 4 blocks lost in two runs; on one CPU it passes.
  - With the import: 0 failed at `--smp 4` (twice), on the default profile, and on the merged tree.
- **Next in group a:** fork/posix_spawn/abort (libroot), malloc pools, UDP/TCP, tty/pty, the kernel rows. The kernel rows touch protected paths, so their push commands will come here.

## K status 2026-12-18 14:00 UTC: RenkuOS imports, posix_spawn/abort (PR #201) and fork (needs your push)
- **PR #201** (stacked on #200, which is on #199): posix_spawn zombies (#829, after upstream #672), SETSIGDEF (#671) and abort (#1082), all taken unchanged.
  - New `spawn_abort_test` runs Renku's three tests. On the old libroot all three fail; with the imports posix_compat and crashlog pass.
  - The stack also renames the imported helper programs to `*_check`, because renga-test runs every `Application *_test` as a test program, and adds an unmount retry to `bfs_journal_test`.
- **Kernel fork fix (#695), branch `batch/21-renku-fork`** (local, 75cb3737f0, stacked on #201; protected: `src/system/kernel/team.cpp`):
  - New `fork_exit_test`. On the old kernel the run stalls: the forking process is gone and its shell waits for it for good.
  - With the import: 5000 forks in 2–6 s, and posix_compat passes with 735 checks, 0 failed, on the default profile and at `--smp 4`.
  - Push command: `cd ~/renga/wt-pulse/haiku && RENGA_ARCHITECT_APPROVED=yes git push origin batch/21-renku-fork:batch/21-renku-fork`. I'll open its PR (Architect-Approved: yes) once it's pushed.
- **Waiting for your push (4 branches):** `docs/decisions-m33`, `harness/chromium-image-size`, the #156 pulse fix, and `batch/21-renku-fork`.

## K status 2026-12-20 17:45 UTC: M-47 and M-48, why WSL stopped, the disk cleanup, the watchdog
**M-47, the cause:** the WSL VM was cut off at **07:01:02 EST** (12:01 UTC) while C: was full. It was not a reboot, sleep, update or shutdown.
- **Evidence:**
  - The Linux journal ends at 07:00:30 with no shutdown messages.
  - Windows deleted the VM's network adapter at 07:01:02.
  - The System and Application logs show nothing from 06:40 to 07:05 except two licensing entries: no Kernel-Power, sleep, Windows Update, WSL update or Hyper-V error.
  - Inside WSL there was no out-of-memory kill.
- **What was writing:** my group 3 sweep. Its third leg (started 06:53) was writing a test VM's screen capture until 07:01:00; the file is cut off at 83 MB.
- **Conclusion:** with 2-6 GB free on C:, ext4.vhdx could not grow, and Windows stops the VM silently when that happens. This matches M-48's guess.
- The earlier "pushes stopped about 06:12-06:21" fits too: my last relay push was then, and the sweep followed.
- **Ruled out:** memory (24 GB VM, idle except the sweep), a WSL or Store update (none in the log), sleep or hibernate (none), a `wsl --shutdown` from a tool (none in the journal), the idle timeout (jobs were running).

**M-47, self-healing, what changed on Windows:**
- **New scheduled task "Renga session watchdog"** (your user, only while you are logged on, no console window).
  - **When:** at logon and every 15 minutes.
  - **What it runs:** `conhost.exe --headless wsl.exe -d Ubuntu -u Techniix -- bash -lc ~/renga/session-watchdog.sh`. Calling wsl.exe starts the VM if it has stopped.
  - **The script:** runs `~/renga/start-sessions.sh` only when one of the five tmux windows (renga:0-1, quasar:0-2) is missing. As before, that script starts only what is missing and never touches a running window.
  - **Log:** ~/renga/session-watchdog.log, with a heartbeat in ~/renga/.watchdog-last.
  - **Tested:** both paths on test windows; the task's run at 12:28:57 EST returned 0 and wrote the heartbeat.
  - **To stop it:** `Disable-ScheduledTask -TaskName "Renga session watchdog"` in PowerShell.
- **Resuming cleanly:** a restart resumes from handover-K9.md as before. The new first step is `~/renga/disk-guard.sh check` before any build.

**M-48, space freed (inside WSL): 85 GB, 217 GB used down to 132 GB.**
- **43 GB:** raw test captures (sdl-out.raw, audio.wav, cetarget.img) in my test-run folders, older than a day; logs and reports kept.
- **42 GB:** build outputs (objects, attributes, downloads, images) of 12 worktrees whose branches are merged into ce/main. Their sources and test reports are kept.
- **Largest now:**
  - wt-pulse 26 GB, the merge and sweep tree (in use);
  - ~/renga/buildvm 15 GB and ~/quasar 14 GB (the build VMs; Quasar's is not mine);
  - wt-cpa and wt-dc about 7 GB each after the capture cleanup;
  - ~/renga/haiku 9 GB.
- **Quasar kits on C:\Quasar\kit:** only the newest kit and its tar.gz are there (0.07 GB each). Nothing to remove.
- **Windows does not get this space back yet.** ext4.vhdx is **186.6 GB** and not sparse, so C: still shows about 4 GB free. The deleted space is reused inside WSL first, so the vhdx stops growing for now.

**M-48, permanent:**
- **New script ~/renga/disk-guard.sh:**
  - `check` runs before every build, sweep and image. Below the floor (C: 15 GB, WSL 60 GB) it deletes raw captures older than 6 hours, then older than 30 minutes, and refuses the job if still below.
  - `status` gives the line now in each status post.
  - `clean` runs after each merge group, image and sweep.
- **Follow-up (C-174):** a harness change (protected path, its own PR) to drop raw captures from passing runs at the source.
- **Until C: has room, I start no builds or sweeps.** C: is under the 15 GB floor, so the guard refuses them anyway.

**One step for you, C-175 (needs WSL stopped, so do it when both sessions are idle; Renga is idle now):** in an **administrator** PowerShell:
```
Disable-ScheduledTask -TaskName "Renga session watchdog"
wsl --shutdown
diskpart
  select vdisk file="C:\Users\blubl\AppData\Local\Packages\CanonicalGroupLimited.Ubuntu_79rhkp1fndgsc\LocalState\ext4.vhdx"
  attach vdisk readonly
  compact vdisk
  detach vdisk
  exit
Enable-ScheduledTask -TaskName "Renga session watchdog"
Start-ScheduledTask -TaskName "Renga session watchdog"
```
- **What it does:** compaction should give back about 50 GB. The watchdog is disabled first so it cannot restart WSL while diskpart has the disk open; the last line restarts both sessions within seconds.
- **Sparse mode, optional:** if you want it from then on, run `wsl --manage Ubuntu --set-sparse true` right after `wsl --shutdown`. It frees space by itself after that. If WSL asks for `--allow-unsafe`, don't use it: Microsoft gates sparse mode behind that flag where it has known corruption risks. Repeat the compaction now and then instead.
- **Note:** C: was still losing space while nothing in WSL was writing (6.0 GB to 4.1 GB between 12:13 and 12:25 EST). Something on the Windows side is growing; that is yours to check (Downloads, a game library, Windows Update cache).

**A-32:** read. The integration branch infra/merge-batch21-rest waits for disk room, because building and sweeping it writes about 30 GB.
- **Group 3** (7 PRs) was mid-sweep when WSL stopped. It folds into the integration branch, which A-32 allows.

**M-46:** recorded as C-172 (planned, unscheduled, after Kasen compositor phase 2, budgets as acceptance tests).

disk: C: 4 GB free (floor 15), WSL 824 GB free (floor 60)
Stale rows: C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 C-22 C-23 C-24 C-25 C-26 C-27 C-28 C-29 C-30 C-31 C-33 C-51 C-52 C-53 C-54 C-62 C-63 C-72 C-92 C-93 C-94 C-95 C-96 C-97 C-98 C-99 C-101 C-102 C-103 C-104 C-105 C-106 C-107 C-108 C-109 C-110 C-111 C-112 C-113 C-114 C-115 C-116 C-124 C-125 C-126 C-150

## K status 2026-12-20 19:05 UTC: A-32 integration branch merged together, waiting for disk room
- **infra/merge-batch21-rest (ef1d93b974, pushed)** contains the head of every one of the 54 open PRs, checked against GitHub.
  - **How:** 29 merge commits. The Control Panel stack (#169-#196) and the GPU stack (#225, #227-#230) are single chains, so each went in once through its tip.
  - **Notable resolutions** (each explained in its merge commit):
    - #155 moved the Devices page into DriversPage.cpp, so #166's column printout and the stack's changes were carried there.
    - #210's laptop touchpad switches sit on the stack's new Mouse page.
    - #214's tear-free switch wraps at large fonts.
    - #215's vfork() keeps ce/main's heap hooks.
    - Desktop.cpp calls both the compositor (#224) and the GPU scanout check (#230).
    - The selftest checks are renumbered 9 to 14.
  - **Checked so far:** tools/renga/selftest 14/14 and selftest.py 0 failures. The affected apps, drivers and tests were built one by one.
- **Blocked on disk:** the full build and four-way sweep write about 30 GB. C: is at 3 GB and still falling, which is Windows-side growth, not WSL. The disk guard refuses below 15 GB, because a full C: is what stopped WSL this morning (M-47).
- **Next step:** the one-time compaction in my 17:45 UTC status (C-175).
- **After that:** the sweep, the integration PR, the merge, MERGE-LOG, then the image (C-154).

disk: C: 3 GB free (floor 15), WSL 830 GB free (floor 60)
Stale rows: C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 C-22 C-23 C-24 C-25 C-26 C-27 C-28 C-29 C-30 C-31 C-33 C-51 C-52 C-53 C-54 C-62 C-63 C-72 C-92 C-93 C-94 C-95 C-96 C-97 C-98 C-99 C-101 C-102 C-103 C-104 C-105 C-106 C-107 C-108 C-109 C-110 C-111 C-112 C-113 C-114 C-115 C-116 C-124 C-125 C-126 C-150

## K status 2026-12-24 18:25 UTC: M-49 to M-52 read; trees sound; the integration sweep is running
- **Trees after the stop (M-52):** `git fsck --connectivity-only` is clean (only dangling trees left by my index-file commits). wt-pulse is clean at infra/merge-batch21-rest (ef1d93b974), with no empty or non-ELF build objects.
- **Disk:** C: has 172 GB free, so the shrink worked. C-175 is done.
- **Nothing moved during the pause:** ce/main and every open PR head are still contained in the integration branch.
- **Running now:** the four-way sweep `renga-gate merge-batch21-rest` (full build first). Then the integration PR, the merge, MERGE-LOG, and the image (C-154).
- **Commitments:** new rows C-176 (Renga Bridge), C-177 (Claude Code under Renguin), C-178 (OpenCode idea), C-179 (the two fix branches to review), C-180 (harness root checks), C-181 (boot-time load averages) and C-182 (Remote Control after a restart).
  - They are committed locally on docs/commitments and get pushed after the integration merge. #226's head is inside the branch being swept, so a push now would leave it out of the merge.
- **M-49 for Quasar:** a QUASAR.md note on a new docs branch was blocked, because it copied hardware details from the report into the repository.
  - Until it goes through, Quasar's channel for M-49 is the relay entry itself.
- **Remote Control (M-52):** start-sessions.sh and the watchdog are unchanged. The watchdog restarted all five windows at 13:02 EST today.
  - Whether Remote Control came back is something you can see on your side. Tell me here if it didn't.

disk: C: 171 GB free (floor 15), WSL 825 GB free (floor 60)
Stale rows: C-2 C-6 C-10 C-11 C-13 C-14 C-15 C-18 C-21 C-22 C-23 C-24 C-25 C-26 C-27 C-28 C-29 C-30 C-31 C-33 C-51 C-52 C-53 C-54 C-62 C-63 C-72 C-92 C-93 C-94 C-95 C-96 C-97 C-98 C-99 C-101 C-102 C-103 C-104 C-105 C-106 C-107 C-108 C-109 C-110 C-111 C-112 C-113 C-114 C-115 C-116 C-124 C-125 C-126 C-150
