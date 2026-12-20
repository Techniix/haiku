# Renguin completion plan

Plan for batches 17 and 18 (Renguin only), maintainer request M-2 and decision A-5 (2026-11-28):
the real Chromium sandbox, with namespaces and seccomp-bpf (SIGSYS) in the Renguin module. Roadmap
`F-27`; system call status in `src/add-ons/kernel/personalities/renguin/COVERAGE.md`; Flatpak and Steam
detail in [flatpak-and-steam-under-renguin.md](flatpak-and-steam-under-renguin.md). Status: approved
(A-6, 2026-11-29); the native-API work that rides with the R items and the batch 19/20 order added by
A-8 (2026-11-29, roadmap `F-69`). Progress is kept in the checklist's last column.

## What "full featured" means

Renguin is full featured when a user can install a Linux program the way Linux users do (a package,
an AppImage, Flatpak from Flathub, Steam) and it runs:

1. **Isolated where Linux isolates it.** Chromium's sandbox and Flatpak's sandbox are both on, by
   default, with the same kernel semantics they rely on under Linux. Nothing reports isolation that
   is not enforced.
2. **With its devices.** Gamepads, webcams, microphones and speakers are found through the Linux
   interfaces programs use (sysfs, udev, evdev, V4L2, PipeWire and PulseAudio).
3. **With its tools.** Debuggers and tracers work (`gdb`, `strace`, Chromium's crash handler).
4. **In 32-bit and 64-bit form.** The Steam client starts and launches a game; Wine and Proton run
   Windows programs.
5. **As a Renga program.** Renga's theme, file panel, Open with, icons, Deskbar, Switcher, HiDPI,
   notifications and tray; every feature has a GUI and a switch in the Renguin Manager.
6. **Measured.** Every Linux system call is implemented or refused on purpose with a documented
   errno, and the hot paths (startup, futex, epoll) have numbers next to Linux on the same machine.

Each item below is done when its acceptance test passes in the harness (QEMU Tested) and, where it
says so, on the maintainer's hardware (Hardware Tested). The two are reported apart.

## Where Renguin stands (`ce/main` at `dfada0e6`, 2026-11-28)

- 242 of 350 x86-64 calls implemented, 7 stubbed, 101 missing (`COVERAGE.md`, counts corrected with
  this plan: `chroot` moved from stubbed to implemented; batch 16 adds `capget` and `capset`, `SO_PASSCRED`/`SCM_CREDENTIALS`, `/proc/<pid>/task`). `unshare`, `setns`, `seccomp`,
  `ptrace`, `mount`, `pivot_root`, `modify_ldt`, `futex_waitv`, `process_vm_readv` are `ENOSYS`.
- `chroot()` exists as a per-team root path (batch 14), without privilege checks. No mount table.
- x86-64 only. Renga images are built without an x86 secondary architecture, so the kernel's ia32
  compatibility mode (`_COMPAT_MODE`, `build/jam/ArchitectureRules`) is not compiled in.
- `/proc` is generated (`procfs.cpp`, including a few `/proc/sys` values); there is no `/sys`.
- Roots: Alpine 3.24 (musl, the default) and Debian 13 (glibc 2.41, entered through `chroot()`).
- Linux Chromium: separate zygote, renderers, GPU and network processes in PR #63 (open, batch 16),
  with `--no-sandbox --disable-gpu`. Flatpak: unsandboxed, Renga's `bwrap` shim (batch 14).
- Harness: the `renguin` suite (`3rdparty/ce/tests/renguin`: 34 static and `libc-*` test programs and the
  `dyn`, `debian`, `chrome`, `flatpak`, `ladder`, `brand` groups) and `renguinmanager`
  (`renguin_manager.*`, `linux_apps.*`). `wayland.linux_sdl_window` covers a Linux SDL window.
- Not in the tree: XWayland, a PipeWire or PulseAudio server, V4L2, the FileChooser portal
  (`src/servers/dbus/Services.cpp` says so), tray icons, notifications for Linux programs.
- Unknown until measured: Renguin's startup and futex/epoll costs against Linux (no benchmark
  exists); whether QEMU's USB webcam emulation is usable for a V4L2 check.

## Checklist

Sizes: S one session, M two or three, L four to six, XL seven or more (a session is about half a
day of implementation and its partial run). "QEMU" means the acceptance test runs in the harness;
"HW" means a step on the maintainer's machine through `status.md`.

| # | Item | What it means | Acceptance test | Where | Depends on | Size | Current state |
| --- | --- | --- | --- | --- | --- | --- | --- |
| R1 | seccomp-bpf | `prctl(PR_SET_NO_NEW_PRIVS)`, `seccomp()` strict and filter modes; a classic-BPF checker and interpreter run before dispatch; `RET_KILL_PROCESS/THREAD`, `RET_ERRNO`, `RET_TRAP` with SIGSYS (`si_syscall`, `si_arch`, `si_call_addr`), `RET_ALLOW`, `RET_LOG`; `TSYNC`; filters inherited on fork and clone, kept on exec | New `libc-seccomp`: each return action, a filter that reads `args[]` and `arch`, SIGSYS siginfo, TSYNC with threads, inheritance, rejected malformed programs; libseccomp's own tests from the Debian root | QEMU | none | L | R1a (2026-11-29, QEMU Tested, `libc-seccomp`): `no_new_privs`, strict mode, `(int)orig_rax` dispatch, native-exec rule. R1b (2026-11-29, QEMU Tested, `libc-seccomp-filter`): filter mode, checker, all actions but TRACE, TRAP with SIGSYS, inheritance; `TSYNC`, core files and libseccomp's tests R1c. R1c (QEMU Tested, `libc-seccomp-tsync`, `libseccomp_live` 9/11): `TSYNC`, `TSYNC_ESRCH`; core files open (none written, no flag) |
| R2 | User namespace | `unshare/clone(CLONE_NEWUSER)`, `/proc/<pid>/uid_map`, `gid_map`, `setgroups`; capabilities inside the namespace; set-uid bits ignored under `no_new_privs` and for an owner unmapped in the namespace (corrected: not "in a chroot", security model section 4.2) | New `libc-userns`: map writes, IDs seen inside and outside, `EPERM` cases, set-uid ignored | QEMU | R1 (`no_new_privs`) | M | R2 (2026-11-29, QEMU Tested, `libc-userns`; Linux host run matches): user namespaces, maps, `setns()`, capabilities and set-uid rules; other namespace kinds R3/R4 |
| R3 | Mount namespace | A per-team mount table over Renguin's path layer (generalises the batch 14 root): bind, read-only bind, tmpfs, `proc`, `pivot_root`, `umount2(MNT_DETACH)`, private propagation; `/proc/self/mountinfo` from it | New `libc-mountns`: binds and masks visible only inside, escapes by `..`, links and descriptors refused, fork/exec keep the table | QEMU | R2 | L | R3a (2026-12-03, QEMU Tested, `libc-mountns`; Linux host run matches): mount table per namespace, binds and read-only binds, the walk by vnode with no fall-through, locked mounts, mountinfo, `statfs`/`getmntent`, `openat2`; the memfd and `/proc` directory fixes of the R2 review. R3b (QEMU Tested, `libc-mountns2`; Linux host run matches): `tmpfs`, `proc`, `devpts`, `mqueue`, `pivot_root`, `MS_MOVE`, chroot rule, `mount_too_revealing()`; security review fixed (QEMU Tested, `libc-mountns2` tmpfsmeta, pivotsibling, proclinkscope, noexecrace); bubblewrap itself with R5 |
| R4 | PID, net, UTS, IPC, cgroup namespaces | PID 1 inside, `/proc` showing only the namespace; a network namespace with loopback only; hostname per namespace; SysV IPC per namespace; cgroup as a view | New `libc-ns`: one check per namespace kind, `setns()` through `/proc/<pid>/ns/*` | QEMU | R2, R3 | M | R4 PR A (2026-12-04, QEMU Tested, `libc-ns`, `libc-pidfd`, native `pidfd_test`; Linux host run matches): PID namespaces, `setns()` through `ns/pid`, pidfds native and Linux. R4 PR B (2026-12-04, QEMU Tested, `libc-ns` uts/ipc/net/cgroup; Linux host run matches): UTS, IPC (System V), network (loopback only, shared with the host: section 4.4) and cgroup namespaces with `setns()` |
| R5 | Sandboxed Flatpak | Alpine's real `bubblewrap` replaces the shim; `xdg-dbus-proxy`; Flathub remote; Manager GUI (search, install, remove, permissions shown as enforced) | `renguin.flatpak.sandboxed_app`: the test app cannot read a home file it has no permission for, and can with `--filesystem=home`; existing `flatpak.*` keep passing. HW: one Flathub app installed and run | QEMU + HW | R1-R4 | M | Unsandboxed step 1 (QEMU Tested); PR A: real bubblewrap, loopback ports per network namespace, `renguin.flatpak.sandboxed_app` (QEMU Tested); PR B: `xdg-dbus-proxy`, Flathub remote, the Manager's Flatpak tab (QEMU Tested: `renguin.flatpak.dbus_proxy`, `session_bus`, `renguin_manager_test` flatpak_*); HW pending: one Flathub app installed and run |
| R6 | Chromium sandbox | `--no-sandbox` dropped from `renguin.conf`; the namespace sandbox and the seccomp-bpf layer both active | `renguin.chrome.sandbox`: `chrome://sandbox` dump reports both layers; a renderer's forbidden call gets SIGSYS; `chrome.usable_*` still pass. HW: a browsing day, video, downloads. Without the GPU item below Chromium stays on `--disable-gpu`: WebGL and video decode and compositing in software | QEMU + HW | R1-R4, PR #63 | M | Implemented, QEMU Tested (batch 17, PR open): both layers on by default (`chrome.sandbox_layers`, `chrome.sandbox_sigsys`, `libc-chromens`); switch "chromium_no_sandbox" (off) and a status line in the Manager; HW pending: a browsing day, video, downloads |
| R7 | ptrace | `TRACEME`, `ATTACH`, `SEIZE`, `INTERRUPT`, `PEEK*/POKE*`, `GET/SETREGS`, `GETFPREGS`, `GETSIGINFO`, `SYSCALL`, `SINGLESTEP`, `CONT`, `DETACH`, event options (fork, clone, exec, exit); `process_vm_readv/writev`; `SECCOMP_RET_TRACE`; on Haiku's debugger interface | New `libc-ptrace`; `ladder.gdb` (break, step, backtrace of a test program) and `ladder.strace` (expected call list) | QEMU | R1 for `RET_TRACE` only | L | Batch 17: implemented (`ptrace.cpp`, `process_vm_*`, `/proc/<pid>/mem`, `RET_TRACE`), QEMU Tested; PR open |
| R8 | sysfs and udev | A generated `/sys`: `class/input`, `class/sound`, `class/video4linux`, `class/net`, `bus/usb`, `devices/system/cpu`; `NETLINK_KOBJECT_UEVENT` for hotplug; a libudev that reads them (eudev or libudev-zero in the roots) | New `libc-sysfs` (tree shape, attributes); `udevadm info` enumerates a uinput device; a uevent on create and remove | QEMU | none | M | Done, QEMU Tested (batch 17): generated `/sys`, uevents in kernel and udevd formats, libudev-zero (Alpine) and libudev1 (Debian) in the roots; `libc-sysfs`, `dyn.udev_musl` |
| R9 | evdev gamepads | SDL and Steam Input find pads through udev, not by probing `/dev/input` | `renguin.debian.sdl_gamepad`: SDL2 in the Debian root sees a uinput pad and its buttons. HW: a real pad in a Linux game | QEMU + HW | R8 | S | QEMU Tested (batch 17): `debian.sdl_gamepad` (udev mode, hot-plug, button); hardware pad pending |
| R10 | PipeWire and PulseAudio | A server on the Media Kit speaking the Pulse protocol (and PipeWire's, or `pipewire-pulse` itself), per-application nodes in the patchbay (`F-63`), capture behind Renga's permission prompt | `paplay` and `parecord` from the root through virtio-sound in the harness; the stream appears as a node. HW: audio in Linux Chromium and a game, microphone in a call | QEMU + HW | R8 (device listing) | L | Not started |
| R11 | V4L2 webcams | `/dev/video*` with the capture ioctls (`QUERYCAP`, formats, `REQBUFS`, `MMAP`, `STREAMON`) on Renga's uvc driver and the Media Kit; permission prompt | `v4l2-ctl --list-formats` and one captured frame from a test source (QEMU source unknown: a Renga test node if QEMU's USB video does not work). HW: webcam in Linux Chromium | QEMU + HW | R8 | M | Not started |
| R12 | XWayland | X11 programs on Renga's Wayland compositor with Renga's decorations | `wayland.xwayland_window`: an X11 test client maps a window and gets input | QEMU | none | M | Not started |
| R13 | i386 personality | ia32 compatibility mode built into Renga's kernel; ELF32 loader; `int 0x80`, `sysenter` and 32-bit `syscall` entry; i386 call numbers and structures (`stat64`, `iovec`, `msghdr`, signal frames, `ucontext`); `set_thread_area`, `modify_ldt`; 32-bit `mmap` limits | New `renguin.i386.*`: the static test programs rebuilt with `-m32` (same expected output), then dynamic i386 glibc; the x86-64 suite unchanged | QEMU | none (kernel, protected path) | XL | R13a done: compat mode built in, 32-bit entries fault (QEMU Tested); R13b PR 1-5 (batch 18): static and dynamic i386 programs, TLS and LDT, ptrace of i386 tracees (QEMU Tested) |
| R14 | Multilib root | Debian i386 and amd64 multiarch in the Debian root; `ld.so.cache` for both | `renguin.debian.i386_hello`, `i386_sdl` (headless) | QEMU | R13 | M | Done, QEMU Tested (batch 18): one multiarch root, shared `ld.so.cache` (`debian.i386_hello`, `debian.i386_sdl`, `debian.ld_so_cache_i386`) |
| R15 | Steam client | `steam` (32-bit bootstrap), `steamwebhelper` (CEF), Steam Linux Runtime with pressure-vessel under real `bwrap` | QEMU: bootstrap unpacks and starts to its login window from a pinned offline copy, if Valve's terms allow pinning; HW: log in, install and launch one native Linux game. On software rendering (llvmpipe) only 2D or light 3D games pass; a demanding game needs the GPU item | HW (QEMU partial) | R5, R6, R8, R9, R10, R12, R14 | L | 64-bit SDL game started outside a client (batch 14) |
| R16 | Wine and Proton | Wine (WoW64 build) from a root; then Proton through Steam; `futex_waitv` (fsync), `modify_ldt` (R13b PR 4 has it for 32-bit writable data segments only: Win16 and DOS programs, which need 16-bit and code segments, are out of scope) | `renguin.wine.cmd` (`wine cmd /c echo` output) and `renguin.wine.window` (a Win32 test program's window through XWayland). HW: one Proton game. DXVK and VKD3D-Proton on lavapipe make most Proton games unplayable: the acceptance is a light title until the GPU item lands | QEMU + HW | R12, R13 (32-bit parts), R15 for Proton | L | PR 1 (batch 18): i386 robust futex lists, robust futexes released at `exit_group()`, QEMU Tested (`libc-robust`, `i386.pthread`) |
| R17 | Native feel | GTK 3/4 and Qt 5/6 themes live with Appearance; FileChooser portal shown as Renga's file panel; Open with; icons and the badge on window tab and window list; Deskbar and Switcher entries; HiDPI; notifications; tray (StatusNotifierItem); drag and drop both ways | `linux_apps.*` all pass (today `open_with` and `appimage` are flaky); new `dbus.portal_file_chooser`, `linux_apps.notify`, `linux_apps.tray`, `linux_apps.theme_live`; `largefont` | QEMU + HW (look) | R12 for X11 programs | L | Partly: themes, Open with, Deskbar entries, HiDPI env, badge in Deskbar and Tracker |
| R18 | Renguin Manager polish | A GUI and a switch for every item above (sandbox per program, Flatpak, devices, audio server, i386, XWayland, tracer); a per-program compatibility report ("missing features by app"); Debian and Arch roots from the GUI | `renguin_manager.switches` lists every switch and each one changes behaviour; `largefont`; screenshots reviewed | QEMU | each feature | M | Tabs, switches, diagnostics exist; report and root choice open |
| R19 | System call coverage | Every call in `COVERAGE.md` implemented or refused on purpose with its errno; LTP's syscall tests as the measure | `renguin.ltp`: a pinned LTP subset run in the harness, pass count recorded and never lower than the last batch; `COVERAGE.md` updated | QEMU | R1-R4, R7 | L | 242 implemented, 7 stubbed, 101 missing |
| R20 | Performance | Startup time of a dynamic program, futex wake-to-run, epoll round trip, `getpid` round trip; a direct dispatch path for the hottest calls if the numbers ask for it | `renguin.bench.*` with QEMU baselines that fail on a 20 % regression; HW: the same numbers next to Linux on the maintainer's machine | QEMU + HW | none | M | Batch 20: `renguin.bench.*` with QEMU baselines (getpid 1.4 native calls, spawn 20 % gate; futex and epoll 2x, too noisy under nested KVM for 20 %); no fast path needed (getpid costs 1.4 native calls); HW comparison with Linux pending |

## Order

Foundations first, features on top. Kernel work (R1-R4, R7, R8, R13) is in the protected Renguin
module or the kernel: each step is its own branch and PR with a design paragraph, a regression test
shown failing on the old code, a fresh review subagent, the `renguin` suite, and one default-profile
boot run. Steps are small enough to revert alone.

### Batch 17: sandbox primitives, ptrace, sysfs

1. **Security model note** (architect, docs): which Linux semantics are kept exactly (filter
   evaluation, return action precedence, SIGSYS siginfo, ID mapping rules, mount visibility), which
   are refused, and the threat model for each. Reviewed before code.
2. **R13a** the kernel's ia32 compatibility mode built into Renga's kernel, nothing else of i386:
   all four profiles boot and the x86-64 `renguin` suite is unchanged. It goes first because it
   carries the boot-break risk (entry and signal paths of every program), it gives the whole batch's
   runs a chance to expose a regression, and it blocks R14-R16.
3. **R1a** `no_new_privs`, seccomp strict mode, set-uid ignored under `no_new_privs`.
4. **R1b** filter mode: BPF checker and interpreter, all return actions except `TRACE` (`TRAP` with
   its SIGSYS siginfo moved here from R1c), inheritance at clone, fork and exec.
5. **R1c** `TSYNC`, core files, libseccomp's tests.
   - Native API (`F-69`, A-8): the `prctl` subset for native programs, on R1c's `prctl` code.
6. **R2** user namespace and ID maps.
7. **R3a** mount table per team; bind and read-only bind; mountinfo from it.
   - Native API (`F-69`, A-8): `statfs`/`getmntent` and `openat2` on the same mount table.
8. **R3b** tmpfs, `proc`, `pivot_root`, `umount2`; the chroot privilege rule.
   - Native API (`F-69`, A-8): one `/proc` shared by native programs and Renguin (`/proc/self/exe`, `/proc/<pid>` stats).
     **Split (R3b):** native programs already reach Renguin's generators for a short allowlist
     (`vfs_native_proc_open()`: `self/maps`, two `sys/fs/inotify` values); a native `/proc` mount
     point needs a file system add-on over those generators (readdir, stat, `readlink` of
     `self/exe`, other teams' entries with a permission rule for native teams), which is not
     small. It moves to batch 19 with the rest of `F-69`; R3b changes nothing on the native side.
9. **R4** PID, network, UTS, IPC and cgroup namespaces.
   - Native API (`F-69`, A-8): pidfd (`pidfd_open`, `pidfd_send_signal`, poll on exit) for native programs.
     Status (2026-12-04, R4 PR A): done, `<sys/pidfd.h>` in libroot with `waitid(P_PIDFD)` (security model 4.5).
10. **R5** real bubblewrap; sandboxed Flatpak; `xdg-dbus-proxy`; Flathub and the GUI.
11. **R6** Chromium sandbox on by default (switch to turn it off, named plainly).
12. **R7** ptrace in two steps (attach, memory, registers; then syscall stops, events, `RET_TRACE`).
   - Native API (`F-69`, A-8): `process_vm_readv`/`process_vm_writev` for native programs.
13. **R8** `/sys` and uevents; **R9** SDL gamepads on top.
14. Four-way sweep, image, hardware list: Chromium sandbox browsing, a Flathub app, `gdb` on a
    Linux program, a real gamepad in a Linux game, a normal boot of the image (R13a).

### Batch 18: devices, 32-bit, Steam, Wine, polish

1. **R12** XWayland.
2. **R10** PipeWire/PulseAudio server; **R11** V4L2.
3. **R13** i386 personality, the remaining steps (R13a is in batch 17): (b) ELF32 static programs,
   `int 0x80`; (c) the i386 structure layouts and signal frames; (d) `set_thread_area`,
   `modify_ldt`; (e) dynamic i386 glibc.
4. **R14** multilib root; **R15** Steam client and one game (hardware).
5. **R16** Wine, then Proton (hardware).
   - Native API (`F-69`, A-8): native `futex()` and robust mutexes from Renguin's futex code.
6. **R17** native feel; **R18** Manager polish; **R19** coverage; **R20** performance.
7. Four-way sweep, image, hardware list: Steam login and a game, a Proton game, webcam and
   microphone in Chromium, audio in a game, the look of GTK and Qt programs, the benchmark numbers.

Rough total, from the sizes in the table: batch 17 about 25-38 sessions, batch 18 about 36-54. Batch
18 is the larger risk: if it runs long, R16 (Proton part), R19 and R20 move to batch 19, beside the
native-API work, keeping Steam and Wine's first steps in 18. Hardware lists go through `status.md` at
the end of each batch, and after R6, R13 and R15 if a QEMU result leaves doubt.

### Batch 19: native APIs (A-8)

The rest of roadmap `F-69` (the ranked list in relay Q-8), mostly libroot, libgnu and libbsd and
QEMU-testable, then a pass removing patches in RengaPorts and the partner ports that these APIs and
the batch 17-18 pieces make unnecessary. Not Renguin work; listed here because it shares the order.

### Batch 20: GPU for Linux programs (A-6, moved by A-8)

The GPU item below: a DRM render node and Vulkan through Quasar (`F-35`, `F-47`).

## Decision needed: GPU for Linux programs

Without GPU acceleration, Linux programs render with llvmpipe (OpenGL) and lavapipe (Vulkan). That
holds back three items: Chromium keeps `--disable-gpu` (WebGL, video and compositing in software,
R6); Steam games pass only as 2D or light 3D titles (R15); DXVK and VKD3D-Proton on lavapipe make
most Proton games unplayable (R16). Choices:

- **(a)** accept software rendering for batches 17 and 18, and say so in the Manager and the docs;
- **(b)** a GPU item: a DRM render node (`/dev/dri/renderD*`) for Linux programs and Vulkan through
  Quasar (`F-35`, `F-47`), in batch 18 or 19.

Recommendation: (b) in batch 19, after R13-R16 make a game launchable at all, so the GPU work has a
real game to be measured on; batches 17 and 18 run on (a) meanwhile.

Decided: (b) (A-6, 2026-11-29), scheduled as batch 20 (A-8, 2026-11-29: batch 19 is the native-API
batch, which the GPU work partly uses: Quasar's clocks, Chromium's GPU-process memory and `/proc`
calls). Batches 17-19 run on software rendering.

## Risks

- **Sandbox semantics are security-critical.** A sandbox that is almost right is worse than none,
  because programs and users trust it. Seccomp's precedence rules, filter inheritance across threads
  (`TSYNC`), and the order of filter and dispatch must match Linux exactly; a call that bypasses the
  filter (a second entry path, the vDSO, a native call reached from a Linux team) is a hole. The
  mount namespace sits on Renguin's path translation, which falls through to Haiku's tree for paths
  the root lacks: inside a namespace that fall-through must be off, and every lookup route (absolute,
  `*at()` with descriptors, working directory, links, `/proc/self/fd`, `AF_UNIX` names) needs a
  regression test. Descriptors opened outside, native helpers (the `linux` command, D-Bus) and
  Haiku's own system calls reachable from a Linux team are other escape routes to close or document.
- **User namespaces widen the kernel's attack surface** on Linux too. Renguin's IDs are a view, so
  the risk is lower, but `no_new_privs`, set-uid handling and capability checks must be right first.
- **The i386 personality touches the kernel's entry and signal paths** for all programs. Haiku's
  compat mode has had little use on x86-64 without a secondary architecture; building it into Renga
  may break native boots (hence R13a alone, early in batch 17, with a boot run on every profile). 32-bit structure
  layouts are a large, error-prone table; each one needs a check.
- **Steam and Proton depend on outside code** (Valve's runtime, CEF, anti-cheat) and on network and
  an account: their acceptance is hardware-only and may expose missing pieces late.
- **Scope.** Twenty items in two batches is ambitious; the order keeps every batch useful on its own.

## Out of scope

- Kernel-level anti-cheat, Linux kernel modules, eBPF (`bpf()`), Landlock, `io_uring`, real cgroup
  resource control (cgroup files stay a view), systemd and Snap.
- 32-bit native Haiku/BeOS programs (a separate roadmap item).
- Any hardware result claimed from QEMU.
