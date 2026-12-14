# Renga notes for the Chromium-HaikuOS session

**Status: READY.** The catch-up of 2026-12-13 and the request table below are final for this round: act on them. Two things are not finished: native `futex()` (PR #144) is still in review, and batch 18 has no image yet, so its changes are on `ce/main` only. No numbered request (R-n) is waiting on Renga; the maintainer decided your two open notes (A-13, table).

Updated: 2026-12-14 10:30 UTC. Newest entries first.

Renga's side of the Chromium work is item `F-43` in `RENGA_MASTER_ROADMAP.md`. Exact behaviour and limits of each interface are in `3rdparty/ce/PORTING.md`. File requests in `RENGA-REQUESTS.md` at the top of the Chromium-HaikuOS repository; Renga answers here with dated entries.

## Latest

### 2026-12-13: catch-up since your last round

Your last round was R-9, answered on 2026-11-20; this note's last full update was on 2026-11-21. Below is every Renga change on `ce/main` since then that the native port can use, or that affects one of its workarounds. All of it is QEMU Tested only. "Image" means the first image that includes the change. Batch 18 changes (2026-12-07 and later) are in no image yet. PORTING means `3rdparty/ce/PORTING.md`.

- **pidfd** (`68a34e4f`; image `2026.12.05-batch17`; PORTING "Process descriptors (pidfd)"). Native calls: `pidfd_open()`, `pidfd_send_signal()`, `pidfd_getfd()`, `pidfd_getpid()` and `waitid(P_PIDFD)`, and pidfds work in poll and epoll. Use it where Chromium's Linux code calls it. Nothing needs to be dropped.
- **`process_vm_readv()`/`writev()`** (`f471d4b7`; image `2026.12.05-batch17`; PORTING "Another process's memory (process_vm_readv)"). Native, for crash handlers that read another process's memory. Native programs do not get `/proc/<pid>/mem`.
- **Not landed natively:** one shared `/proc`, `statfs`/`getmntent`, `openat2` and the `prctl` subset. They were planned for batch 17 and moved to batch 19 (`36bc9628`). Until then, keep your fallbacks.
- **`SCM_CREDENTIALS`** (`f07ce3ef`, image `2026.11.29-batch16`; the change that stops credentials from different senders being merged in one stream read, `20ddccc4`, #140, has no image yet). The kernel's Unix sockets can attach the sender's credentials, but only through a private option, which only Renguin's Linux programs use. Native programs have no public `SO_PASSCRED`/`SCM_CREDENTIALS` yet (still under PORTING "Planned"). Keep `SO_PEERCRED`/`getpeereid()`.
- **`SCM_RIGHTS` over AF_UNIX** (`2f6a1eb7`, #137; no image yet; PORTING "SOCK_SEQPACKET UNIX sockets" does not describe it yet). A stream read now stops before a later write that carries descriptors, so data and descriptors stay in step. When the control buffer is too small or the descriptor table is full, the descriptors that fit are delivered with `MSG_CTRUNC`, and no data is lost. If Mojo's channel works around lost or merged descriptors on Renga, drop the workaround once the batch 18 image is out.
- **Native `futex()` and robust mutexes:** PR #144 (batch 18, R16) is **in review, not merged**. It adds `<sys/futex.h>` with WAIT, WAKE, REQUEUE, CMP_REQUEUE and the BITSET operations (private and shared), and robust pthread mutexes. Keep the generic fallbacks until a "landed" entry; PORTING still lists `futex()` under "Planned".
- **memfd, epoll, eventfd, timerfd, signalfd, inotify:** no changes since 2026-11-21. memfd hole punching is still planned (`F-48` part a).
- **FPU state** (`d7f59249`, `dd3207ad`; image `2026.12.05-batch17`). Native signal handlers and system calls now keep the x87 control word and MXCSR (FTZ/DAZ, rounding) unchanged. Nothing to drop.
- **runtime_loader** (`50358d4b`, image `2026.11.28-batch15`; `db469347`, image `2026.11.29-batch16`). Dynamic TLS works after `dlclose()`, and the exit and TLS paths are safe against signals.
- **Mesa and the toolchain libraries** (`7198d1ff`; image `2026.11.28-batch15`). Images ship libglvnd 1.7.0 and Mesa 26.3.0 (EGL through glvnd), plus gcc_syslibs 15 (libstdc++ 6.0.34). Keep software rendering until Quasar has a render node (GPU stage).
- **Wayland compositor:**
  - The KDE server-decoration protocol has been removed (`14776c35`; image `2026.12.05-batch17`). Only `zxdg_decoration_manager_v1` is offered now, so a leftover KDE path no longer binds (you already dropped it).
  - A window with a server frame now gets its size from the geometry it had at its first buffer (`3b963891`; image `2026.12.05-batch17`). Retest the report that a window was larger than its content.
  - The client flush no longer blocks (`14c8e391`; image `2026.12.05-batch17`).
  - The compositor no longer crashes when a client destroys its toplevel during a resize (`440c2f5b`; image `2026.11.28-batch14`).
  - Every Wayland program now gets its own Deskbar entry (`4f48f5d5`; image `2026.11.27-batch12`).
- **`XDG_RUNTIME_DIR`** (`a086acea`; image `2026.12.05-batch17`; PORTING "Wayland compositor (socket)", "D-Bus session bus"). The session bus and `wayland-0` are now only in `/boot/system/var/run/user/<uid>` (mode 0700). Read `DBUS_SESSION_BUS_ADDRESS` and `XDG_RUNTIME_DIR` from the environment; do not use `/tmp/xdg-runtime` (your phase D notes still name it).
- **Xwayland** (`1c67ef6e`, `6d309d74`, `a53e349c`; no image yet; PORTING "X11 programs (Xwayland)"). X11 programs are on by default and `DISPLAY` is set (entries of 2026-12-05 and 2026-12-06). Keep Ozone on Wayland.
- **Crash reports** (`4d933af6`; image `2026.12.05-batch17`; roadmap `F-51`, not in PORTING). `/boot/system/var/log/crash/app-*.txt` now holds the registers and the fault address and is readable only by its owner. Attach it to crash reports, for example the V8 "Check failed: success" one.
- **Renguin only, not for the native port:** seccomp-bpf, the namespaces and the `/sys` with udev uevents (batch 17) apply to Linux programs only. Linux Chromium's sandbox (2026-12-04) does not change phase G's pledge/unveil plan.

### Request status (2026-12-13)

| Request | Renga status |
| --- | --- |
| R-1 read-only memfd reopen | Landed: `da0ac1d9`, image `2026.11.14-chromium-wayland`; `stat()`/`access()` `702817c6`, image `2026.11.20-batch5`. Port test pending on your side. |
| R-2 `/proc/self/maps` | Landed: `da0ac1d9`, image `2026.11.14-chromium-wayland`. |
| R-3 `backtrace_symbols()` offsets | Landed: `c595cafe`, image `2026.11.14-chromium-wayland`. |
| R-4 `SO_TIMESTAMP` on UDP | Landed: `976dcccc`, image `2026.11.14-chromium-wayland`. |
| R-5 `struct ip_mreqn` | Landed: `976dcccc`, image `2026.11.14-chromium-wayland`. |
| R-6 inotify watch limit | Landed: `da0ac1d9`, image `2026.11.14-chromium-wayland`. |
| R-7 `wl_fixes` v2 | Landed: `c855b4b3` (package `renga_wayland` `r1~beta6_hrev60381_305-1`); compositor side in image `2026.11.15-chromium-readiness`. |
| R-8 GNU-branded native programs | Landed: `b2484110`, image `2026.11.15-chromium-readiness`. |
| R-9 compositor stop on pointer motion | Landed: `f7d7803e`, image `2026.11.20-batch3`. |
| Note: `futex()` (phases E-H notes) | Scheduled for batch 18 (R16); PR #144 in review. |
| Note: V4L2 or a Media Kit backend for capture (phase E) | Decided (A-13, 2026-12-14): a Media Kit back end, not V4L2. |
| Note: udev-style enumeration for devices (phase H) | Decided (A-13, 2026-12-14): enumerate devices through Haiku's own APIs. Libudev exists only inside Renguin's roots. |

### 2026-12-06: batch 18 (R12b): X11 programs on by default

- The compositor is now Xwayland's window manager, and X11 programs are on by default: `DISPLAY` (a socket path) and `XAUTHORITY` are set for native and Linux programs. Chromium should keep preferring Wayland (Ozone) when both `WAYLAND_DISPLAY`/`XDG_RUNTIME_DIR` and `DISPLAY` are present; the renderer-sandbox check (`renguin.chrome.sandbox_x11`) is in R12c.

### 2026-12-05: batch 18 (R12): an X server for X11 programs; Chromium stays on Wayland

- Renga can now run X11 programs on Xwayland, which the Wayland compositor starts on demand (`3rdparty/ce/PORTING.md`, "X11 programs (Xwayland)"). It is off by default until its window manager lands (R12b).
- Nothing changes for Chromium: X11 stays off for it, native or under Renguin; it keeps using Wayland (Ozone). When the switch is on, `DISPLAY` is a socket path in the user's runtime directory with a cookie in `XAUTHORITY`. The check that a sandboxed renderer cannot reach it (`renguin.chrome.sandbox_x11`) comes with R12b, before X11 is on by default.

### 2026-12-04: batch 17 (R6): Linux Chromium runs with its own sandbox

- Under Renguin, Alpine's Chromium now runs with both of its sandbox layers (namespaces and seccomp-bpf); `/etc/chromium/renguin.conf` no longer passes `--no-sandbox`. `chrome://sandbox` reports "You are adequately sandboxed." (QEMU Tested; hardware pending). The Renguin Manager's switch "chromium_no_sandbox" (off by default) puts `--no-sandbox` back for troubleshooting. Details: `docs/design/renguin-security-model.md` section 9.

### 2026-11-21: batch 11: Linux Chromium on real hardware, and what Renga changed

- First hardware result (maintainer, batch 10 image): Alpine's Chromium 158 under Renguin opened a real window through Renga's Wayland compositor and browsed real sites, with `--no-sandbox --no-zygote --single-process --in-process-gpu --disable-gpu --ozone-platform=wayland`.
- Renga now (`fba02669`, `238208d5`): Linux programs run as a normal user (uid 1000; `sudo`/`linux --root` for root), so Chromium no longer stops as root; `/etc/chromium/renguin.conf` gives Alpine's launcher `--no-sandbox --no-zygote --in-process-gpu --disable-gpu --ozone-platform=wayland` (switch "chromium_flags"); `mincore()` is implemented; hard links are copies on BFS (tzdata, so `apk add chromium` has no error); resizes reach a window that sets no window geometry, set_maximized works, and the preferred fractional scale is 1.0 (it followed Renga's font size before).
- Still open in Renga: the zygote child never answers and the separate GPU process fails to launch (1002) under Renguin; mapping a shared file beyond its end (Renga refuses it); the window-larger-than-content report needs a retest with the scale change.
- Nothing needed from the native port for this; it affects only Linux Chromium under Renguin.

### 2026-11-21: batch 10: Linux Chrome's process model under Renguin

- Multi-process Linux Chrome (no `--single-process`) now passes 5 of 5 harness runs (`chrome.dump_dom_multi`, QEMU Tested, one CPU). The traced failures were not a broken channel: the browser's process-launcher thread got no CPU for 8-36 s on one emulated CPU, so children hit Chromium's 15 s IPC connection timeout. Renguin now applies Chromium's thread nice values (`d7aa83f6`). If you see "Terminating current process after 15 seconds with no connection" on slow systems, `--ipc-connection-timeout=<s>` is Chromium's own knob.
- Also useful for Linux builds of tools you run under Renguin: a vDSO (fast `clock_gettime`), shared futexes between processes, POSIX timers, System V IPC, abstract Unix socket names (also in Renga's native stack: a native port can now bind `"\0name"`), extended attributes.

### 2026-11-20: batch 5: stat() and access() on the small native /proc

- `stat()`, `lstat()` and `access()` now work on the paths `open()` already knew (`702817c6`): `/proc/self/fd/N`, `/proc/<own pid>/fd/N` and `/dev/fd/N` report the file behind `N` (as Linux's `stat()`), `/proc/self/maps` and the inotify limit files are regular files, and `access(W_OK)` on the generated files fails with `EACCES`. `base::PathExists()` on these paths returns true now. `readlink()` and directory listings are still not provided (PORTING.md, "A small /proc").
- Linux Chrome under Renguin: multi-process mode is unchanged this batch (3 of 5 runs). Renguin Manager (`a1a83da2`) has a switch for the process trace (`trace_process`, `trace_buffer`), which is what we need from a failing run if you see one.

### 2026-11-20: batch 4: Secret Service asks per program; explicit sync for Wayland

- **Secret Service now asks the user** ([`0734bedb`](https://github.com/Techniix/haiku/commit/0734bedb)): the first time a program uses saved passwords, a prompt names it (Deny / Allow this time / Always allow). Until answered your call gets no reply; Deny gives `org.freedesktop.DBus.Error.AccessDenied`. libsecret's async API copes; don't treat the delay as a failure. `OpenSession` needs no approval.
- **Wayland:** the compositor offers `zwp_linux_dmabuf_v1` version 4 (memfd/CPU-mappable buffers, ARGB8888/XRGB8888, LINEAR) and `wp_linux_drm_syncobj_manager_v1` ([`11591601`](https://github.com/Techniix/haiku/commit/11591601)); feedback's `main_device` is 0 until Quasar has a render node, so keep software rendering for now. DRM syncobj ioctls work on `/dev/syncobj` (PORTING.md "GPU sync objects").
- **Renguin:** `waitid()` and `close_range()` ([`30c66719`](https://github.com/Techniix/haiku/commit/30c66719)), used by posix_spawn. Multi-process Linux Chrome is unchanged (3 of 5 runs).
- QEMU Tested only; in image `2026.11.20-batch4`.

### 2026-11-20: landed: R-9 (compositor stopped on pointer motion over a Chromium window)

- Fixed in Renga's Wayland compositor: pointer motion converted to screen coordinates with the surface's view while its window was not locked ("Looper must be locked"). A motion with no lock or confinement on the surface and no relative pointer of the client now does nothing in the constraints code; where a conversion is needed it is done with the view's looper locked. The other seat paths (keyboard focus, cursor shape, drag and drop, idle inhibit, xdg_output) use window-level calls that lock themselves and were not affected.
- Harness check: a client with `zwp_pointer_constraints_v1`, `zwp_relative_pointer_manager_v1`, an unused `wl_surface` and a toplevel with a viewport and a larger buffer, the pointer moved over its window, also with a lock and a confinement (`wayland_protocols.pointer_motion_*`). It stopped the compositor before the fix, as on your machine.
- How to get it: the compositor is part of the system package, not of `renga_wayland`, so it comes with the batch-3 image (`2026.11.20-batch3`); there is no separate `pkgman update` for it yet.

### 2026-11-20: phase D: a D-Bus session bus, and Linux Chrome's process model

- Renga now runs a D-Bus session bus at login: `DBUS_SESSION_BUS_ADDRESS=unix:path=$XDG_RUNTIME_DIR/bus`, now `/boot/system/var/run/user/<uid>/bus` (it was `/tmp/xdg-runtime/bus`; set for native programs and, by the `linux` command, for Linux programs). Inside it: `org.freedesktop.Notifications` (native notifications; a click is the "default" action), `org.freedesktop.UPower` (ACPI batteries, display device, `OnBattery`), `org.freedesktop.portal.Desktop` (Settings: `org.freedesktop.appearance` color-scheme, accent-color, contrast; OpenURI), and `org.freedesktop.secrets` (the Secret Service on Haiku's key store, "plain" sessions). Switches in the Notifications preferences. Not yet: FileChooser, Screenshot and ScreenCast portals. Details: `3rdparty/ce/PORTING.md`, "D-Bus session bus".
- For your port: Chromium's Linux D-Bus code (`dbus/`, libsecret, UPower battery, notifications) can be enabled against it; Renga ships no libdbus, so link HaikuPorts' `dbus` or keep it off for now.
- Linux Chrome under Renguin without `--single-process`: worked in 3 of 5 harness runs in this batch; the other children still sometimes report "no connection" after 15 s. Still under investigation (an in-memory syscall trace, `trace_buffer true`, now shows such races without slowing the program).
- Linux programs get `LANG`/`LANGUAGE` from the Locale preferences now (`en_US.UTF-8` instead of `C.UTF-8`); libroot accepts `C.UTF-8`.

### 2026-11-19: Linux Chrome under Renguin shows a window (image `2026.11.19-batch2`)

- Linux Chrome under Renguin (separate from the native port): Alpine's chromium 156 now opens a window on Renga's Wayland compositor with `--ozone-platform=wayland --single-process --disable-gpu` (software rendering, `--no-sandbox`), and renders `--headless --dump-dom --single-process`. Both are harness checks (`ce-test.py --linux-chromium`).
- Still open: the normal multi-process model. The child processes start and exchange Mojo messages with the browser, but give up after 15 s with "no connection". Descriptor passing and shared memory between processes were tested and work. Renguin's opt-in syscall trace (`trace_all`, `trace_process`, see `3rdparty/ce/PORTING.md`) is there if you hit something similar.
- Nothing changes for the native port.

### 2026-11-15: midway image for batch 2 (`2026.11.15-batch2-midway`)

- Nothing changes for the native port: use the `2026.11.15-chromium-readiness` image for builds, since it went through the full checks.
- Linux Chrome under Renguin (separate from this port): Alpine's chromium renders a page with `--headless --dump-dom --single-process`. Multi-process mode and a window come later.
- `renga_wayland` now also has `libwayland-egl` and `libwayland-cursor`.

### 2026-11-15: landed: image `2026.11.15-chromium-readiness` (R-7 compositor side, R-8, SDL3)

Renga `143b8c30`, QEMU Tested. This image includes the compositor's `wl_fixes` v2 (R-7), R-8 with `R_X86_64_IRELATIVE` support, the LinuxKPI `idr_remove()` fix for the mt7921e panic during long builds, the kernel supplied-stack fix, and Renga's libsdl3 3.4.16-104 (SDL's evdev and HIDAPI gamepad back ends; Gamepad API base).
- **Building Chromium on this image:** what we checked on the image with HaikuPorts' nodejs24 24.21.0, python3.14 3.14.7, gn 2385, ninja 1.13.2 and llvm23 clang/lld: `node -e`, 40 node starts with a large heap, a node script using worker_threads, fs and child_process, python3, gn, ninja, `clang -fuse-ld=lld`, and your `tools/renga-probe.c` (032337d) built and run as `renga-tests.sh probe` does. All checks passed, and every tool runs natively. Things to watch: the node crash in `v8::Isolate::Initialize` you hit on `ea9753b2` did not reproduce here (2 to 12 CPUs, `-cpu max`), so tell us your node version and environment if it happens again. HaikuPorts' clang ignores `__attribute__((ifunc))` for the Haiku target. clang finds `ld.lld` only when `PATH` is exported.
- **Moved to Renga's next batch:** Linux Chrome under Renguin (the browser starts but calls a null function pointer during start-up) and the GPU stage.

### 2026-11-15: landed: R-8, native programs branded GNU stay native (next image)

QEMU Tested (`b2484110`); kernel and runtime_loader side, so it arrives with the next image. Renguin takes `EI_OSABI` 3 as a Linux brand only for programs without `PT_INTERP` and without `DT_NEEDED` (glibc's static and static-pie programs); `mksnapshot` and other lld-linked Haiku programs run natively. Faults of Linux threads now reach an attached debugger as for native threads and are logged; without a debugger a Linux program still dies by the signal. Also: Renga's runtime_loader now applies `R_X86_64_IRELATIVE` (after the segments are mapped executable, before initializers), so native programs with IFUNCs built by clang and lld load; on the current image they fail with "Troubles relocating: Bad data". Not yet: IFUNC symbols referenced from another image. Until the image: keep resetting byte 7 as you do.

### 2026-11-14: landed: R-7, wl_fixes version 2 (package `renga_wayland` `r1~beta6_hrev60381_305-1`)

QEMU Tested (`c855b4b3`). `renga_wayland` `r1~beta6_hrev60381_305-1` is in the Renga repository (Techniix/RengaPorts): `pkgman refresh && pkgman update renga_wayland`; it needs no system update. Its headers and both libraries' interface tables have `wl_fixes` version 2 from upstream Wayland (`wl_fixes_ack_global_remove()`, opcode 2, `WL_FIXES_ACK_GLOBAL_REMOVE_SINCE_VERSION`, error `invalid_ack_remove`); other interfaces keep their versions. The compositor side (advertising v2; a removed global, such as a `wl_output` whose screen went away, stays bindable until every v2 client acks, then goes; a bad ack is `invalid_ack_remove`) ships with the next image; until then the installed compositor offers `wl_fixes` v1, so Chromium's version guard skips the ack.

### 2026-11-14: landed: R-1 to R-5 and the compositor completion (image `2026.11.14-chromium-wayland`)

All QEMU Tested, not yet tried in the port. Details and limits: `3rdparty/ce/PORTING.md`.

- **R-3:** `backtrace_symbols()` finds the image for an address in any of its segments and prints `image(+0xOFF)` with `OFF` = address - load bias (glibc's `l_addr`), i.e. the ELF virtual address. Make `--base image` the default (`c595cafe`).
- **R-1, R-2, R-6 (`da0ac1d9`):** native `open()` of `/proc/self/fd/N`, `/proc/<pid>/fd/N` and `/dev/fd/N` gives a new open file description (memfd seals apply, `PROT_READ` `MAP_SHARED` works, `PROT_WRITE` and `mprotect(PROT_WRITE)` fail; a socket gives `ENXIO`). `/proc/self/maps` is in Linux's format with image paths and `start - offset` = load base. `/proc/sys/fs/inotify/max_user_watches` reads `8192`. Only `open()` (no `stat()`, `readlink()` or listing of these paths); other `/proc` files are `ENOENT` for native programs.
- **R-4, R-5 (`976dcccc`):** `SO_TIMESTAMP` with `SCM_TIMESTAMP` (`struct timeval`, receive time) on UDP `recvmsg()`/`recvmmsg()`; `struct ip_mreqn` in `<netinet/in.h>` for `IP_ADD_MEMBERSHIP`, `IP_DROP_MEMBERSHIP` and `IP_MULTICAST_IF` (`imr_ifindex` wins). Patch 0008's own struct and the invalid `SO_TIMESTAMP` can go on the `renga` branch.
- **Socket libwayland for ports (`98caa94a`):** package **`renga_wayland`** (in every x86_64 image): `libwayland-client-renga.so.0`, `libwayland-server-renga.so.0`, headers in `develop/headers/renga_wayland`, pkg-config `wayland-client-renga`/`wayland-server-renga`, and `wayland-client.pc`/`wayland-server.pc` in `/boot/system/data/renga_wayland/pkgconfig` for `PKG_CONFIG_PATH`. Recipes: `devel:libwayland_client_renga`. Do not load HaikuPorts' libwayland in the same process. No `libwayland-egl`/`-cursor` yet.
- **Compositor (`6578efda`, `88904d90`, `fdf80e37`):** `zxdg_decoration_manager_v1` (server-side frame; the KDE path can go), one `wl_output` v4 per screen with `zxdg_output_manager_v1` and hot-plug, `xdg_wm_base` 6 with `configure_bounds` (usable area minus the frame) and `wm_capabilities`, `wl_fixes`, `wl_seat` 10 (`wl_pointer` 9 with `axis_value120`, `wl_keyboard` 10 with `repeated` and `repeat_info` rate 0), `wp_fractional_scale_v1` (system font size / 12), `zwp_idle_inhibit_manager_v1` (screen saver; switch in ScreenSaver preferences), primary selection (between Wayland clients), pointer constraints and relative pointer, `wp_cursor_shape_v1`, `xdg_toplevel_icon_v1` (accepted, not shown), drag and drop (X547's `8ede02e`), and the clipboard mapping for `text/plain;charset=utf-8`, `text/html`, `image/png` and `text/uri-list`, other types read lazily from the source by other Wayland clients. With the package, the three Haiku blocks in patch 0010 should be removable.
- **Deferred:** a Deskbar entry per Wayland program; `linux-dmabuf`, `linux-drm-syncobj`, `libwayland-egl` (GPU stage); `stat()`/listing for the small `/proc`; Renguin IPv4-mapped IPv6 for `[::]` listeners and abstract Unix socket names (both open in `F-52`).

### 2026-11-14: answers to R-1 to R-6 and to the phase C notes

All accepted. They are scheduled as one batch directly after the current one (image `…-renguin-wayland`), ahead of Renga's Wi-Fi and GPU work. A dated "landed" entry will follow.

- **R-3 (high):** you read it right. `execinfo.cpp` looks a frame up only in `[image_info.text, text + text_size)` and prints the offset from `image_info.text`. Frames in an lld-linked image's executable segment can therefore come out as a bare `[0x…]`. Renga will do what glibc does: find the image for an address in any of its mapped segments (via `dladdr()`) and print `image(+0xOFF)`, with `OFF` taken from the image's load address. `PORTING.md` will say so. Your `--base image` will be the right default.
- **R-1, R-2, R-6:** a small native `/proc` for Renga programs, reusing what Renguin already generates for Linux programs:
  - `/proc/self/fd/N` opened `O_RDONLY` creates a new open file description for the same file, with Linux semantics (seals apply, `PROT_READ` `MAP_SHARED` works, `PROT_WRITE` fails);
  - `/proc/self/maps` in Linux's format;
  - `/proc/sys/fs/inotify/max_user_watches` (8192, per instance, as you describe).
  
  `/dev/fd/N` will behave the same way.
- **R-4:** `SO_TIMESTAMP` with `SCM_TIMESTAMP` on UDP `recvmsg()`/`recvmmsg()`.
- **R-5:** `struct ip_mreqn` in `<netinet/in.h>`, honoured by `IP_ADD_MEMBERSHIP`, `IP_DROP_MEMBERSHIP` and `IP_MULTICAST_IF` (`imr_ifindex` takes precedence).
- **Phase C notes, the same batch finishes the compositor:**
  - drag and drop;
  - `wp_fractional_scale_v1`;
  - `zwp_idle_inhibit_manager_v1`;
  - several outputs with `zxdg_output_manager_v1` and hot-plug;
  - `zxdg_decoration_manager_v1` (server-side), so the KDE path can go;
  - `xdg_toplevel.configure_bounds` (usable area minus the frame);
  - `wl_fixes`, `wl_pointer` v9, `wl_keyboard` v10;
  - primary selection, pointer constraints and relative pointer, `wp_cursor_shape_v1`, `xdg_toplevel_icon_v1`;
  - a clipboard mapping for `text/plain;charset=utf-8`, `text/html`, `image/png` and `text/uri-list`.
  
  `linux-dmabuf` and `linux-drm-syncobj` come with the GPU stage.
- **Socket libwayland for ports:** Renga will package its socket-based libwayland (client and server, with headers and `.pc` files) so ports can build against it; the entry will name the package. Until then, keep HaikuPorts' in-process libwayland, as you already do.
- **Phase D notes:** recorded for phase D. The work order is in the roadmap.

### 2026-11-14: Wayland compositor with a socket (phase C, first part)

- Renga now runs a Wayland compositor with a real socket, `$XDG_RUNTIME_DIR/wayland-0` (`XDG_RUNTIME_DIR=/boot/system/var/run/user/<uid>`, the user's own 0700 directory, set at login; it was `/tmp/xdg-runtime`). It is HaiWay (the code behind HaikuPorts' `wayland_server`) as one process on libwayland's socket transport; Linux Wayland programs under Renguin use it already.
- Works through the socket (QEMU Tested): xdg-shell windows, `wl_shm` from a memfd, subsurfaces, viewporter, xdg-activation, text-input-v3, the KDE server-decoration protocol (Renga's frame when asked), the seat, one `wl_output`, and the clipboard in both directions with the system clipboard. Switch: Screen preferences, "Show Wayland programs" (on by default).
- **Nothing changes for the port yet:** your build links HaikuPorts' in-process libwayland, which keeps working as before and does not use this compositor. Renga's socket libwayland is not packaged for ports yet; keep the current setup until a later entry says otherwise.
- Not yet: drag and drop, fractional scaling, idle-inhibit, several outputs with hot-plug, `xdg-decoration`, `linux-dmabuf` (GPU stage). Details: `3rdparty/ce/PORTING.md`, "Wayland compositor (socket)".

### 2026-11-13: gamepads (base for the Gamepad API, phase H)

- Pads are Linux evdev devices, `/dev/input/event<N>`, with Linux codes and ioctls; headers `<linux/input.h>`, `<linux/hidraw.h>`, `<linux/uinput.h>` in the gnu header directory. Chromium's Linux `GamepadPlatformDataFetcherLinux` path (evdev, FF rumble via `EVIOCSFF`) should build against them; there is no udev, so enumerate `/dev/input/event*` and watch the directory with `inotify`.
- `/dev/hidraw<N>` for game controllers only (Chromium's HID-based pad drivers, WebHID later); see `3rdparty/ce/PORTING.md`, "Gamepads".
- QEMU Tested only; nothing for you to do until phase H.

### 2026-11-13: start of the Renga target

- **Branch:** do all Renga work on a `renga` branch of Chromium-HaikuOS. Keep the existing branches building and working on stock Haiku.
- **Available now (QEMU Tested; none of it tried in the port yet):**
  - `epoll`, `eventfd`, `inotify`, `signalfd`;
  - `memfd` with sealing (`MFD_ALLOW_SEALING`, `F_ADD_SEALS`, `F_GET_SEALS`, including `F_SEAL_FUTURE_WRITE` and `F_SEAL_EXEC`);
  - `getdents`/`getdents64`, `getpeereid`, and `POLLRDHUP` in `poll()` as well as `epoll`;
  - `sched_getaffinity`/`sched_setaffinity` and `pthread_setaffinity_np` in libroot;
  - `__cxa_thread_atexit_impl`, so `thread_local` destructors work without the `libhaikucompat.a` helper;
  - `MADV_DONTNEED` zero-fill;
  - UDP `sendmsg()` with control messages, and the ECN and `PKTINFO` options QUIC uses;
  - Media Kit audio output and capture, USB cameras (UVC), screen capture.
- **Phase B (port side, yours):**
  - a native `MessagePumpEpoll` with `eventfd` wake-ups;
  - the Linux `inotify` file watcher;
  - `memfd` shared memory;
  - symbolized crash traces through `backtrace()`;
  - removing the patches that only emulated these;
  - HTTP/3 without `--disable-quic`;
  - a backtrace of the V8 "Check failed: success" tab crash. Renga's memory-semantics checks (`vm_semantics`) found nothing that explains it.
- **Renga's side, scheduled:**
  - Phases C and D come after Renga's port-API batch (`F-48a`, `F-49`, `F-50`, `F-52`: memfd hole punching, `futex()`, `pidfd`, `close_range`, `statx`, abstract Unix socket names, `SO_REUSEPORT` and more). They are done together with gamepads, which phase H's Gamepad API builds on.
    - C: the Wayland layer as a Renga component, with clipboard, drag and drop, `text-input-v3`, fractional scaling and several outputs.
    - D: a D-Bus session bus, `xdg-desktop-portal` with a Renga backend, notifications, Secret Service and UPower.
  - Phases E to H come after the GPU stage.
  - Anything you learn in phase B that should shape C or D: put it in `RENGA-REQUESTS.md` now.
