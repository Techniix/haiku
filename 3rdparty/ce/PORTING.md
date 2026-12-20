# Porting software to Renga

This is the reference for porting applications to Renga, the `ce/main`
branch of
[Techniix/haiku](https://github.com/Techniix/haiku/tree/ce/main). It lists
what Renga provides beyond stock Haiku, how a port picks each feature up, and
what is planned, so ports can use the native APIs instead of carrying
workarounds written for stock Haiku.

It is kept current: every commit that adds or changes a port-visible feature
updates this file in the same commit.

**Base:** upstream Haiku `hrev60381`, plus the commits on `ce/main`.

## Quick reference

| Feature | Header | Link with | Stock Haiku | Status in Renga |
| --- | --- | --- | --- | --- |
| `eventfd()` | `<sys/eventfd.h>` (default path) | libroot (nothing extra; `-lgnu` still links) | Missing | Available |
| `timerfd_create()` / `_settime()` / `_gettime()` | `<sys/timerfd.h>` | `-lgnu` | Missing | Available |
| Process descriptors: `pidfd_open()`, `pidfd_send_signal()`, `pidfd_getfd()`, `pidfd_getpid()`, `waitid(P_PIDFD)`; pidfds in `poll()`/`select()`/epoll | `<sys/pidfd.h>`, `<sys/wait.h>` | libroot (nothing extra) | Missing | Available (see "Process descriptors (pidfd)") |
| `process_vm_readv()`, `process_vm_writev()` | `<sys/uio.h>` | libroot (nothing extra) | Missing | Available (see "Another process's memory (process_vm_readv)") |
| `futex()` with Linux's shape (`FUTEX_WAIT`, `WAKE`, `REQUEUE`, `CMP_REQUEUE`, `WAIT_BITSET`, `WAKE_BITSET`, `FUTEX_PRIVATE_FLAG`) | `<sys/futex.h>` | libroot (nothing extra) | Missing | Available (see "futex()") |
| Robust mutexes: `pthread_mutexattr_setrobust()`/`getrobust()`, `pthread_mutex_consistent()`, `EOWNERDEAD`, `ENOTRECOVERABLE` | `<pthread.h>` | libroot (nothing extra) | Missing | Available (see "Robust mutexes") |
| `memfd_create()`, file sealing (`F_ADD_SEALS`, `F_GET_SEALS`) | `<sys/mman.h>`, `<fcntl.h>` | `-lgnu` | Missing | Available |
| `open("/proc/self/fd/N")` / `open("/dev/fd/N")` (new open file description), `/proc/self/maps`, `/proc/sys/fs/inotify/max_user_watches` | (paths) | (nothing extra) | Missing (no `/proc`) | Available (`open()` only; see "A small /proc") |
| POSIX message queues (`mq_*`) | `<mqueue.h>` | libroot (nothing extra) | Missing | Available |
| `virtio-sound` audio in VMs | (driver) | | Missing | Available (playback and capture) |
| Per-application volume, mute and output device; loopback ("What you hear", one application) as a Media Kit source | (Media Kit nodes and parameters) | libmedia (nothing extra) | Missing | Available |
| Sound cards plugged in and out while the media services run (USB audio): new outputs and inputs, default output fallback and return | (Media Kit, `B_MEDIA_FLAVORS_CHANGED`) | libmedia (nothing extra) | Seen only after a media services restart; no fallback | Available |
| USB Audio Class 1 and 2 devices (headsets, DACs) | (driver `usb_audio`, hmulti) | | UAC1 only, broken at 44.1 kHz on xhci | Available (UAC2 not yet tried on hardware) |
| UVC webcams (YUY2, MJPEG) as Media Kit video sources | (Media Kit, `usb_webcam` add-on) | libmedia (nothing extra) | Missing (UVC class not built) | Available (not yet tried on hardware) |
| Screen, window or region capture (damage-based, timestamped, with the user's permission and an indicator); a capture session with system audio, one application's audio and the microphone, writing a file or feeding the port | `<ScreenCapture.h>`, `<CaptureSession.h>` (private headers) | libbe, libmedia (nothing extra) | Only `BScreen::ReadBitmap()` (whole frames, no damage, no consent) | Available |
| Leaving applications out of a loopback; a "loopback only" output; loopbacks of one process (team); routing a stream to a device by name, kept while it is absent; each stream's team; loopback only by team, not remembered; virtual devices, several inputs at once, ducking, microphone processing (batch 11) | (mixer parameters `renga:loopback_exclude`, `renga:loopback_team`, `renga:routes`, `renga:app_team`, `renga:loopback_only_teams`, `renga:virtual_devices`, `renga:combined_inputs`, `renga:ducking`; multi_audio's `renga:input_processing`; `AudioStreamControl.h`, private header) | libmedia (nothing extra) | Missing | Available |
| Camera mode lists (sizes, rates, encodings); `field_rate` honoured | (parameter `renga:video_modes`) | libmedia (nothing extra) | Missing; UVC always 30 fps | Available (UVC side not yet tried on hardware) |
| A virtual camera fed by one program (OBS's "Start Virtual Camera") | `<VirtualCamera.h>` (private header) | libmedia, `-lgnu`, libnetwork | Missing | Available |
| Screen capture: asynchronous permission request, `B_TIMED_OUT`, frame notification, window visibility flags | `<ScreenCapture.h>` (private header) | libbe (nothing extra) | Missing | Available |
| `SOCK_SEQPACKET` UNIX sockets with `SCM_RIGHTS`; messages of 0 bytes; `MSG_CTRUNC` | `<sys/socket.h>` | libnetwork (nothing extra) | Empty messages lost, a too small control buffer failed `recvmsg()` | Fixed |
| Screen capture without the front buffer: `BScreen::ReadBitmap()` and `BScreenCapture` read main memory; the pointer no longer stutters while recording | (behaviour) | | Front buffer under the exclusive lock (25-30 ms per frame on real GPUs) | Available (F-59; timing not yet measured on hardware) |
| Drag bitmaps in the hardware cursor; optional largest-cursor query for accelerants | `<add-ons/graphics/HardwareCursor.h>` (`B_GET_CURSOR_MAX_SIZE`) | | Drag bitmap not shown with a hardware cursor | Available (F-59; not yet tried on hardware) |
| Passing a file descriptor to app_server; GPU presentation table for accelerants and GPU surfaces for clients (provisional) | `<ServerFdTransfer.h>` (private), `<add-ons/graphics/GpuPresent.h>` (v2), `<add-ons/graphics/GpuSurface.h>` | libbe | Missing | Descriptor passing available; `GpuPresent.h` v2 and `GpuSurface.h` fixed (2026-12-19), `GpuSurface.h` composited with area buffers since GPU step 3a (2026-12-19); driver buffers and scanout in step 3b |
| HDMI/DisplayPort audio | (driver `hda`) | | Missing | Stereo playback on the monitor's connector, named after it (not yet tried on hardware) |
| Low-latency audio: small, fixed `BSoundPlayer` buffers and short sound card periods per application | `<SoundPlayer.h>`; `RENGA_AUDIO_LOW_LATENCY=1` | libmedia (nothing extra) | Missing (10 ms player buffers, 21-43 ms card periods) | Available |
| Encoding and decoding audio and video by codec name (`MediaWriter`, `MediaReader`); VP8, VP9, Opus, Vorbis, AAC, MP3, FLAC encoders; seeking | `<MediaCodec.h>` (private header) | libmedia (nothing extra) | Only `BMediaFile`; no VP8/VP9/Opus encoders; AAC/MP3/Vorbis and float FLAC failed; no codec headers in Matroska/WebM/Ogg; audio seeking wrong | Available |
| Streaming: HLS/DASH playback, UDP/RTP/SRT/RTMP output through FFmpeg's protocols | (`BMediaFile(BUrl)`, `<MediaCodec.h>`, `<CaptureSession.h>`) | libmedia (nothing extra) | HTTP files only | Available (HLS, UDP, RTP, RTMP tested; RTMP only against FFmpeg's own server) |
| Hardware video acceleration interface (VA-API-shaped, inside the Media Kit) | `<VideoAcceleration.h>` (private header) | libmedia (nothing extra) | Missing | Plumbing only: no GPU back end yet. **Not libva**: no `libva` for ports, FFmpeg's `*_vaapi` codecs are not available |
| Sample-rate conversion in the mixer (windowed sinc) and clock-drift correction for a second card | (behaviour) | | Linear interpolation; second cards drift | Available (nothing to do in ports) |
| `pthread_rwlock_t` and other user-level rw locks interrupted by a signal | (behaviour) | | Lost hand-over in `rw_lock`, spinning in `pthread_rwlock` | Fixed |
| `BNetworkAddress` / `getaddrinfo` users resolving a numeric address (`127.0.0.1`) without a network | (behaviour) | | 56 s, then failure | Fixed (in libbnetapi; plain `getaddrinfo()` with `AI_ADDRCONFIG` behaves as before) |
| `epoll_create()`/`_create1()`/`_ctl()`/`_wait()`/`_pwait()`/`_pwait2()` | `<sys/epoll.h>` | `-lgnu` | Missing | Available |
| `inotify_init()`/`_init1()`/`_add_watch()`/`_rm_watch()` | `<sys/inotify.h>` | `-lgnu` | Missing | Available |
| `signalfd()` | `<sys/signalfd.h>` | `-lgnu` | Missing | Available |
| System V shared memory (`shmget`, ...) | `<sys/shm.h>` | libroot (nothing extra) | Missing | Available |
| `getrandom()` | `<sys/random.h>` | `-lgnu` | Missing (`getentropy()` only) | Available |
| `getauxval()` | `<sys/auxv.h>` | `-lgnu` | Missing | Available |
| `backtrace()`, `backtrace_symbols()`, `backtrace_symbols_fd()` | `<execinfo.h>` | `-lgnu` | Missing | Available |
| `copy_file_range()` | `<unistd.h>` | `-lgnu` | Missing | Available |
| `sendmmsg()`, `recvmmsg()` | `<sys/socket.h>` | libnetwork (nothing extra) | Missing | Available |
| `getcontext()`/`setcontext()`/`makecontext()`/`swapcontext()` | `<ucontext.h>` | libroot (nothing extra) | Missing | Available (x86_64) |
| TCP keepalive: `SO_KEEPALIVE` probes, `TCP_KEEPIDLE`/`TCP_KEEPINTVL`/`TCP_KEEPCNT` | `<netinet/tcp.h>` | libnetwork (nothing extra) | Missing (option accepted, no probes sent) | Available |
| `TCP_INFO` (`struct tcp_info`), `TCPS_*` states | `<netinet/tcp.h>`, `<netinet/tcp_fsm.h>` | libnetwork (nothing extra) | Missing | Available |
| Abortive close (`SO_LINGER` with zero timeout) sends a reset | (behaviour) | | Broken: no reset sent, peer never notified | Fixed |
| `__cxa_thread_atexit_impl()` (C++ `thread_local` destructors) | (C++ runtime) | libroot (nothing extra) | Missing | Available |
| `sched_getaffinity()`/`sched_setaffinity()`, `pthread_getaffinity_np()`/`pthread_setaffinity_np()` | `<sched.h>`, `<pthread.h>` (gnu headers) | libroot (nothing extra) | In libgnu, with bugs (see below) | Available in libroot |
| `getdents64()`, `getdents()` (Linux record layouts) | `<dirent.h>` (gnu) | `-lgnu` | Missing | Available |
| `getpeereid()` | `<unistd.h>` (bsd) | `-lbsd` | Missing | Available |
| `POLLRDHUP` (`poll()`), `EPOLLRDHUP` on a peer's half-close | `<poll.h>`, `<sys/epoll.h>` | | Missing; a half-close was reported as `POLLHUP` | Available |
| UDP options for QUIC: `IP_RECVTOS`, `IP_PKTINFO`, `IP_MTU_DISCOVER`, `IPV6_RECVTCLASS`, `IPV6_TCLASS`, `IPV6_DONTFRAG`, `IPV6_MTU_DISCOVER`; `sendmsg()` with `IP_TOS`/`IP_TTL`/`IPV6_TCLASS`/`IPV6_HOPLIMIT`; `MSG_CTRUNC` | `<netinet/in.h>` | libnetwork (nothing extra) | Missing; any `sendmsg()` control message failed with `EOPNOTSUPP` | Available |
| `SO_TIMESTAMP` with `SCM_TIMESTAMP` (`struct timeval`) on `recvmsg()`/`recvmmsg()` | `<sys/socket.h>` | (nothing extra) | Missing | Available |
| `struct ip_mreqn` for `IP_ADD_MEMBERSHIP`, `IP_DROP_MEMBERSHIP`, `IP_MULTICAST_IF` | `<netinet/in.h>` | (nothing extra) | Missing; only `ip_mreq` / `in_addr` | Available |
| `madvise(MADV_DONTNEED)` zero-fill of private memory (V8, PartitionAlloc) | `<sys/mman.h>` | libroot (nothing extra) | Accepted, did nothing | Available |
| virtio-blk disks on x86_64 (boot from them, flush, trim) | (driver) | | Driver not shipped on x86_64 | Available |
| Gamepads as Linux evdev devices (`/dev/input/event*`, FF rumble), virtual devices (`/dev/input/uinput`), raw HID for game controllers (`/dev/hidraw*`) | `<linux/input.h>`, `<linux/uinput.h>`, `<linux/hidraw.h>` (gnu) | (nothing extra) | Missing (BJoystick only, 360 pads read-only) | Available (not yet tried with real pads) |
| `BGamepad`: standard layout, SDL mapping database, rumble, player number, battery, hot-plug | `<Gamepad.h>` | libdevice | Missing | Available |
| Socket libwayland for ports (package `renga_wayland`: `libwayland-client-renga`, `libwayland-server-renga`, headers, `.pc` files) | `<wayland-client.h>` in `develop/headers/renga_wayland` | `pkg-config wayland-client-renga` | Missing | Available (x86_64) |
| A Wayland compositor with a socket (`$XDG_RUNTIME_DIR/wayland-0`, `XDG_RUNTIME_DIR=/boot/system/var/run/user/<uid>`): xdg-shell, wl_shm (memfd), subsurfaces, viewporter, xdg-activation, text-input-v3, server-side decorations (KDE protocol), seat, one wl_output, clipboard both ways with the system clipboard | (Wayland protocol over the socket) | a socket-transport libwayland-client (Linux programs: their own) | HaikuPorts' in-process server only (no socket) | Available (x86_64; switch in Screen preferences, on by default) |

All descriptors below are real file descriptors: they work with `select()`,
`poll()` and `wait_for_objects()`, are inherited by `fork()`, and honour
`O_CLOEXEC`/`FD_CLOEXEC`.

## How ports pick these up

**Headers and library.** The Linux-style APIs live in `libgnu`, with
headers in the `gnu` header directory (`headers/compatibility/gnu` in the
tree, `develop/headers/gnu` when installed). A port that already uses
`libgnu` (for example for `sched_getcpu()` or extended attributes) needs no
build changes. Otherwise add `-lgnu`, and add the `gnu` header directory to
the include path if the toolchain does not search it already.

POSIX message queues are standard POSIX, so they are in `libroot` and
`<mqueue.h>` like any other system header; nothing extra is needed.
`sysconf(_SC_MESSAGE_PASSING)` and `_POSIX_MESSAGE_PASSING` report support.

**Let the build system detect features.** Configure/CMake/Meson checks that
look for these functions on Linux will now find them on Renga. Prefer removing
`__HAIKU__` special cases that force a fallback, over adding Renga-specific
ones. Typical checks: `check_symbol_exists(eventfd "sys/eventfd.h" ...)`,
`AC_CHECK_FUNCS([eventfd timerfd_create memfd_create mq_open])`,
`cc.has_function('memfd_create', prefix: '#include <sys/mman.h>')`.

**Packaging caveat.** A binary that uses any of these will not load on stock
Haiku, because the symbols are missing there. Packages built against Renga
belong in the Renga package repository,
[Techniix/RengaPorts](https://github.com/Techniix/RengaPorts) (recipes and
packages), not in [Techniix/haiku-packages](https://github.com/Techniix/haiku-packages)
or any other repository meant for stock Haiku. If one source tree has to serve
both, keep the fallback path and choose at build time.

On Renga images the Renga repository has a better priority than
HaikuPorts, so a package published there under the same name as a
HaikuPorts package replaces the HaikuPorts one on install and update, even
if HaikuPorts has a newer version. Bump the Renga package when HaikuPorts
updates, or drop it from the repository once upstream has what it needed.

## Feature details

### epoll

`epoll_create()`, `epoll_create1()`, `epoll_ctl()`, `epoll_wait()`,
`epoll_pwait()` and `epoll_pwait2()`, with Linux's names, values and
`struct epoll_event` layout (packed on x86_64, as on Linux), so event loops
written for Linux (libuv and with it Node.js and Electron, libevent,
Chromium's `base/message_loop`, Wine, nginx-style servers) can use their
epoll backend instead of a `poll()` fallback.

- Works with everything that works with `poll()`: sockets (TCP, UDP,
  UNIX), pipes and FIFOs, `eventfd`, `timerfd`, message queues, terminals,
  and other epoll descriptors (nesting). Regular files and directories are
  refused with `EPERM`, as on Linux.
- Level-triggered (default), `EPOLLET` and `EPOLLONESHOT` (re-armed with
  `EPOLL_CTL_MOD`) behave as on Linux. Level-triggered descriptors that
  stay ready are reported round-robin when `maxevents` is smaller than the
  ready set. Every report reflects the descriptor's state at the time of
  the call, not an earlier notification.
- Events: `EPOLLIN`, `EPOLLOUT`, `EPOLLPRI`, `EPOLLRDNORM`, `EPOLLRDBAND`,
  `EPOLLWRNORM`, `EPOLLWRBAND`, `EPOLLRDHUP` (see "Half-close" below);
  `EPOLLERR` and `EPOLLHUP` always. `data` is
  returned exactly as given (`ptr`, `fd`, `u32`, `u64`).
- Registrations belong to the open file description, as on Linux: they
  survive `close()` while a `dup()`ed or inherited descriptor keeps it
  open, and go away with the last one. An epoll descriptor is inherited
  by `fork()` and shared: parent and child see the same registrations.
  `EPOLL_CLOEXEC` and `EPOLL_CLOFORK` (Haiku extension) are supported.
- The epoll descriptor itself is readable to `poll()`/`select()`/another
  epoll exactly when `epoll_wait()` would return something. Loops and
  nesting deeper than Linux allows fail with `ELOOP`.
- Timeouts: -1 waits forever, 0 does not wait, otherwise milliseconds
  (`epoll_pwait2()`: a `timespec`, rounded up to microseconds). A signal
  handler interrupts the wait with `EINTR`, even with `SA_RESTART`, as on
  Linux. `epoll_pwait()` swaps the signal mask atomically like `ppoll()`.
- Error codes follow epoll_ctl(2)/epoll_wait(2): `EBADF`, `EINVAL`
  (not an epoll fd, fd is the epoll fd, bad op, `maxevents` <= 0),
  `EEXIST`, `ENOENT`, `EPERM`, `ELOOP`, `EFAULT`. Unknown event bits are
  ignored, as on Linux.
- **Differences from Linux:**
  - `EPOLLEXCLUSIVE` is accepted on `EPOLL_CTL_ADD` (with Linux's
    restrictions: not with `EPOLLONESHOT`, not on `MOD`, not for epoll
    descriptors) and has no effect: every waiting instance is woken.
    Correct, only less efficient for many processes accepting on one
    socket.
  - `EPOLLWAKEUP` is accepted and ignored; `EPOLLMSG` is never reported.
  - Closing the epoll descriptor while another thread waits on it wakes
    that thread with `EBADF` (Linux keeps it waiting).
  - One call returns at most 1024 events (the rest come with the next).
- Cost: every reported descriptor is re-checked when it is reported (as
  Linux re-polls it); 100 waits over 500 ready eventfds took about 0.5 to
  1 s under QEMU TCG, i.e. about 10-20 µs per reported event there.

Implementation: `src/system/kernel/events/epoll.cpp` (the design comment
there explains why it is built on the select hooks and select_sync like
Haiku's event_queue rather than on the event_queue itself). Pipes now
notify `select()`ors of every write, which edge-triggered epoll needs;
`ppoll()`/`pselect()` restore the caller's signal mask correctly after a
handler (an upstream bug, fixed with this work).

Since: the commit that added `src/system/kernel/events/epoll.cpp`.
Tests: `3rdparty/ce/tests/posix_compat/epoll_test.cpp` (84 checks).

### inotify

`inotify_init()`, `inotify_init1()` (`IN_NONBLOCK`, `IN_CLOEXEC`),
`inotify_add_watch()` and `inotify_rm_watch()`; events are `read()` as
`struct inotify_event` records with Linux's layout (names NUL-padded to a
multiple of 16 bytes, whole records only, `EINVAL` if the buffer cannot hold
the first one, `FIONREAD` for the queued byte count). The descriptor works
with `poll()`, `select()` and `epoll`, is shared across `fork()` and can be
used from several threads. This is what Chromium/Electron's
`FilePathWatcher`, Node's `fs.watch()` (libuv), GIO, Qt's
`QFileSystemWatcher` and file-watching build tools use on Linux.

- Events: `IN_ACCESS`, `IN_MODIFY` (every write, and truncation),
  `IN_ATTRIB` (mode, owner, times, extended attributes), `IN_CLOSE_WRITE`,
  `IN_CLOSE_NOWRITE`, `IN_OPEN`, `IN_CREATE`, `IN_DELETE`, `IN_MOVED_FROM`
  and `IN_MOVED_TO` (one cookie per rename, also across two watched
  directories), `IN_DELETE_SELF`, `IN_MOVE_SELF`, `IN_IGNORED`,
  `IN_Q_OVERFLOW`, `IN_ISDIR`.
- Flags: `IN_ONLYDIR`, `IN_DONT_FOLLOW`, `IN_MASK_ADD`, `IN_MASK_CREATE`,
  `IN_ONESHOT`. Adding a watch for an already watched node returns its
  watch descriptor and replaces (or with `IN_MASK_ADD` extends) its mask.
- Queue: identical consecutive events are merged and at most 16384 events
  are queued, the last place going to one `IN_Q_OVERFLOW` (wd -1), as with
  Linux's defaults. At most 8192 watches per instance (`ENOSPC`).
- Errors as on Linux: `EBADF`, `EINVAL` (not an inotify fd, no events in the
  mask, `IN_MASK_ADD` with `IN_MASK_CREATE`, unknown wd), `ENOENT`,
  `ENOTDIR`, `EEXIST`, `EACCES` (no read permission), `EFAULT`.
- **Differences from Linux:**
  - Names of a watched directory's entries come from a list the watch
    keeps: read when the watch is added (up to 100,000 entries) and kept
    current by create, delete and rename events. An entry renamed through
    a hard link outside the watched directory may keep its old name.
    `IN_ISDIR` on entries removed or moved out is known for entries created
    while watched and for the first 10,000 entries present when the watch
    was added.
  - `IN_DELETE_SELF` comes when the node's last name is removed, even if
    it is still open (Linux waits for the last close).
  - `IN_UNMOUNT` is never reported; `IN_EXCL_UNLINK` has no effect.
  - Memory-mapped writes produce no `IN_MODIFY` (Linux neither).

Implementation: `src/system/kernel/events/inotify.cpp` (design comment at
the top). Name events come from Haiku's node monitoring; reads, writes,
truncation, other stat changes, opens and closes from new hooks in the VFS,
because node monitoring has no such events and file systems rate-limit
their stat notifications. The hooks cost one atomic read while nothing is
watched.

Since: the commit that added `src/system/kernel/events/inotify.cpp`.
Tests: `3rdparty/ce/tests/posix_compat/inotify_test.cpp` (47 checks).

### signalfd

`signalfd(fd, mask, flags)`: block the signals with
`sigprocmask()`/`pthread_sigmask()`, then `read()` them from the descriptor
as 128-byte `struct signalfd_siginfo` records (Linux's layout) instead of
having handlers run. The descriptor works with `poll()`, `select()` and
`epoll`, so an event loop handles `SIGCHLD`, `SIGTERM` and friends with its
other events.

- `fd` -1 creates a descriptor; an existing signalfd gets its mask replaced
  (the call returns it). Flags: `SFD_NONBLOCK`, `SFD_CLOEXEC`, `SFD_CLOFORK`
  (Haiku extension). `SIGKILL` and `SIGSTOP` are silently left out of masks.
- `read()` dequeues pending signals of the mask for the calling thread
  (sent to it or to its process), as `sigwaitinfo()` would, as many as fit
  (`EINVAL` below 128 bytes, `EAGAIN` with `SFD_NONBLOCK`). Realtime
  signals keep their queue order and `sigqueue()` values.
- Readiness is per thread, as on Linux: a signal sent to another thread
  makes the descriptor readable for that thread only. In an epoll set it
  is evaluated for the thread probing the set. `kill()`, `raise()`,
  `pthread_kill()` and `sigqueue()` notify waiters before they return;
  signals sent by the kernel (`SIGCHLD`, timers) a moment later.
- After `fork()` the child reads its own signals through the inherited
  descriptor.
- Filled in: `ssi_signo`, `ssi_code`, `ssi_pid`, `ssi_uid`, `ssi_status`
  (`SIGCHLD` exit status), `ssi_int`/`ssi_ptr` (`sigqueue()` value),
  `ssi_addr`, `ssi_band`, `ssi_errno`.
- **Differences from Linux:**
  - Signal numbers are Haiku's (`SIGCHLD` is 5); use the names.
  - `ssi_utime`, `ssi_stime`, `ssi_fd`, `ssi_tid`, `ssi_overrun`,
    `ssi_trapno`, `ssi_addr_lsb`, `ssi_syscall`, `ssi_call_addr` and
    `ssi_arch` are 0.
  - Inherited Haiku behaviour: a `SIGCHLD` interrupts blocking calls
    (`poll()`, `epoll_wait()`, ...) with `EINTR` even while it is blocked.
    Event loops retry on `EINTR` anyway; the signal itself stays pending
    and is read from the signalfd.

Implementation: `src/system/kernel/events/signalfd.cpp`; reading uses the
kernel's `sigwaitinfo()` code, and `signal.cpp` notifies signalfds when a
signal becomes pending.

Since: the commit that added `src/system/kernel/events/signalfd.cpp`.
Tests: `3rdparty/ce/tests/posix_compat/signalfd_test.cpp` (28 checks).

### thread_local destructors (`__cxa_thread_atexit_impl`)

libroot provides `__cxa_thread_atexit_impl(dtor, object, dso_handle)`, the
C library hook behind the destructors of C++ `thread_local` objects, with
glibc's semantics. libc++abi (LLVM toolchains, Chromium's bundled libc++)
uses it when present, so ports no longer need a helper library or the
pthread-key emulation, which runs nothing for the main thread at `exit()`.

- Destructors are per thread and run in reverse order of registration when
  the thread ends: returning from its function, `pthread_exit()`,
  `exit_thread()`, `spawn_thread()` threads included. They run before the
  thread's `on_exit_thread()` callbacks and pthread key destructors.
- For the thread calling `exit()` (or returning from `main()`) they run
  first, before `atexit()` handlers and static destructors, as the C++
  standard and glibc order them.
- Destructors registered while the destructors run (a destructor touching
  another `thread_local`) run too.
- The library that registered a destructor stays loaded until it has run,
  even if it is `dlclose()`d earlier (glibc does the same with a counter in
  its link map; Renga takes a runtime_loader reference to the image).
- **Differences from glibc:**
  - Haiku's own `libstdc++` (gcc_syslibs) was built without the hook and
    keeps its own emulation until HaikuPorts rebuilds it against Renga;
    g++-built programs still work, with the emulation's behaviour.
  - Add-ons loaded with `load_add_on()` cannot be pinned (the runtime_loader
    finds only libraries by name); their destructors run unpinned.
  - Allocation failure returns -1 (glibc aborts); the C++ runtimes then
    call `std::terminate()`.

Implementation: `src/system/libroot/posix/stdlib/thread_atexit.cpp`.

Since: the commit that added that file. Tests:
`3rdparty/ce/tests/posix_compat/thread_atexit_test.cpp` (9 checks).

### CPU affinity

`sched_getaffinity()`, `sched_setaffinity()`, `pthread_getaffinity_np()`
and `pthread_setaffinity_np()` with glibc's interface (`cpu_set_t`, the
`CPU_*()` macros), declared in the gnu headers' `<sched.h>` and
`<pthread.h>` (compile with `_GNU_SOURCE` or `_DEFAULT_SOURCE` and the gnu
header directory). They moved from libgnu to libroot, so no library has to
be linked for them; drop linker tricks that pulled libgnu in for these.
Binaries linked against libgnu before keep working, since the runtime
loader resolves their references in libroot.

- `sched_*()` take a thread ID (0: the calling thread; a process ID names
  its main thread, Haiku's team ID being the main thread's ID) and return
  -1 with `errno` set: `ESRCH`, `EINVAL` (empty mask, buffer smaller than
  the kernel's mask), `EFAULT` (NULL), `EPERM` (another user's thread).
  The `pthread_*()` versions return the error number.
- The mask is inherited, as on Linux: by threads a thread creates, by the
  child of `fork()`, and by programs it starts.
- A thread whose new mask excludes the CPU it runs on moves at once when
  it set the mask itself, otherwise at its next reschedule (within its
  current time slice).
- Fixed on the way (stock Haiku): `sched_*()` returned negative error
  codes instead of -1/`errno`; setting the mask of another thread that was
  not running panicked the kernel; `pthread_*()` with the main thread's
  `pthread_t`, called from another thread, acted on the calling thread;
  masks were never inherited.

Implementation: `src/system/libroot/posix/sched_affinity.cpp`, inheritance
in `thread_create_thread()` (`src/system/kernel/thread.cpp`).

Since: the commit that moved that file to libroot. Tests:
`3rdparty/ce/tests/posix_compat/affinity_test.cpp` (15 checks).

### getdents64, getdents

`getdents64(fd, buffer, length)` (as in glibc 2.30) and `getdents()` fill
the buffer with directory entries in the record layouts of the Linux system
calls: `struct linux_dirent64` (`d_ino`, `d_off`, `d_reclen`, `d_type`,
`d_name`) and `struct linux_dirent` (type in the last byte of the record),
8-byte aligned, as many as fit; 0 at the end. Code that called
`syscall(SYS_getdents64, ...)` on Linux calls the function instead.

- Errors: `EINVAL` (not even one record fits), `EBADF`, `ENOTDIR`,
  `EFAULT`.
- `d_type` is filled in (from `fstatat()` without following links), with
  Linux's values (4 directory, 8 regular file, 10 symbolic link, 1 FIFO,
  12 socket, 2 and 6 devices).
- A descriptor from `open(dir, O_RDONLY | O_DIRECTORY)` works: on first use
  it is replaced (same number, same close-on-exec flag) by a directory
  descriptor, as libroot's `fdopendir()` does.
- **Differences from Linux:**
  - `d_off` is not a seek position (Haiku directories cannot be positioned
    with `lseek()`); it is non-zero and increasing within one buffer.
  - The `DT_*` names are not defined: Haiku's `struct dirent` has no
    `d_type`, and code often reads `#ifdef DT_DIR` as "it has". Use the
    numbers, or define the names in the port.

Implementation: `src/libs/gnu/getdents.cpp`.

Since: the commit that added that file. Tests:
`3rdparty/ce/tests/posix_compat/getdents_test.cpp` (13 checks).

### getpeereid

`getpeereid(fd, &uid, &gid)` (the BSDs, macOS), in libbsd and the bsd
`<unistd.h>`: the effective user and group IDs of the peer of a connected
UNIX stream socket, recorded at `connect()`/`listen()`, from the same data
as `SO_PEERCRED`. Errors as on FreeBSD: `ENOTCONN` (unconnected or
listening socket), `EINVAL` (datagram or non-UNIX socket), `ENOTSOCK`,
`EBADF`.

Implementation: `src/libs/bsd/getpeereid.c`. Since: the commit that added
it. Tests: `socket_ext_test.cpp`.

### Half-close: POLLRDHUP and EPOLLRDHUP

A peer's `shutdown(SHUT_WR)` (or close) on a TCP or UNIX stream socket is
reported as `POLLIN | POLLRDHUP` by `poll()` and `EPOLLIN | EPOLLRDHUP` by
epoll, as on Linux, also while received data is still queued; `POLLHUP`
only once both directions are shut (the peer closed a UNIX socket, or the
peer's and our own `SHUT_WR`), and for TCP, as on Linux, not while the
connection is in CLOSE-WAIT. A blocked `poll()`/`epoll_wait()` is woken by
it. `POLLRDHUP` is 0x2000 (Linux's value; also `EPOLLRDHUP`), and is only
reported when asked for. Pipes, files and datagram sockets never report it.

Stock Haiku reported a half-close as `POLLHUP` (the descriptor looked
disconnected while the socket could still send) and had no `POLLRDHUP`.
Code that treated `POLLHUP` as "peer finished sending" on Haiku should test
`POLLRDHUP` or `read()` returning 0 instead.

Implementation: a new select event `B_SELECT_READ_DISCONNECTED`
(`headers/os/drivers/Select.h`), reported by the socket layer
(`src/add-ons/kernel/network/stack/net_socket.cpp`) from the TCP FIN and
UNIX shutdown notifications, and mapped by `poll()` and epoll.

Since: the commit that added `B_SELECT_READ_DISCONNECTED`. Tests:
`3rdparty/ce/tests/posix_compat/socket_ext_test.cpp` (35 checks, with
`getpeereid()`).

### UDP socket options for QUIC

What QUIC stacks (Chromium's, quiche, ngtcp2, msquic) set up on their UDP
sockets now works, so HTTP/3 needs no `--disable-quic`:

- ECN: `IP_TOS` / `IPV6_TCLASS` (socket option, the codepoint for every
  datagram), per-datagram `IP_TOS` (int or byte) / `IPV6_TCLASS` (int) and
  `IP_TTL` / `IPV6_HOPLIMIT` control messages in `sendmsg()`, and
  `IP_RECVTOS` / `IPV6_RECVTCLASS` to receive the codepoint in `recvmsg()`:
  IPv4 as an `IP_RECVTOS` message with one byte (the BSD and macOS form;
  Linux sends type `IP_TOS`), IPv6 as an `IPV6_TCLASS` message with an int
  (RFC 3542, as everywhere).
- Packet info: `IP_PKTINFO` (Linux's `struct in_pktinfo`: interface index,
  local address, destination) and `IPV6_RECVPKTINFO` (`struct in6_pktinfo`).
  `IP_RECVDSTADDR` works as before.
- "Do not fragment": `IP_DONTFRAG` and the new `IPV6_DONTFRAG`, or Linux's
  `IP_MTU_DISCOVER` / `IPV6_MTU_DISCOVER` with `IP_PMTUDISC_DO`/`_PROBE`
  (on) or `_DONT`/`_WANT` (off). A datagram above the route MTU then fails
  with `EMSGSIZE`.
- `SO_RCVBUF`/`SO_SNDBUF` of a megabyte and more are kept.
- Receive times (Chromium R-4, since the 2026-11-14 batch):
  `setsockopt(SOL_SOCKET, SO_TIMESTAMP, 1)` adds an `SCM_TIMESTAMP`
  message (level `SOL_SOCKET`, a `struct timeval` of real time, as Linux
  and FreeBSD) to every datagram `recvmsg()` and `recvmmsg()` return, after
  the IP-level messages. The time is taken when the IP layer (IPv4 or
  IPv6) receives the packet. If it does not fit in the control buffer the
  datagram comes with `MSG_CTRUNC`. Any socket with IP below it gets it
  (UDP, raw); TCP ignores it. FreeBSD's `SO_TS_CLOCK`, `SO_BINTIME` and
  Linux's `SO_TIMESTAMPNS`/`SO_TIMESTAMPING` are not provided. Under
  Renguin, Linux's `SO_TIMESTAMP` maps to it.
- Multicast with an interface index (Chromium R-5): `struct ip_mreqn`
  (`imr_multiaddr`, `imr_address`, `imr_ifindex`) is accepted, by its
  size, by `IP_ADD_MEMBERSHIP` and `IP_DROP_MEMBERSHIP`, and
  `IP_MULTICAST_IF` takes an `in_addr`, an `ip_mreq` or an `ip_mreqn`, as
  on Linux. A non-zero `imr_ifindex` takes precedence over `imr_address`;
  an unknown index fails with `ENODEV`. `IP_MULTICAST_IF` by index uses
  the interface's first IPv4 address, which `getsockopt()` then returns.
- `recvmsg()` with a control buffer too small for all messages delivers the
  datagram with `MSG_CTRUNC` (and the messages that fit); before it failed
  with `ENOMEM` for IPv6. An unknown control message in `sendmsg()` fails
  with `EINVAL`, as on Linux.
- **Differences from Linux:**
  - Option numbers are Haiku's (use the names); code testing
    `#ifdef __linux__` for these should test the option names instead.
  - There is no path MTU discovery: `IP_PMTUDISC_WANT` behaves as `DONT`
    and `PROBE` as `DO`; getsockopt reports only `DO` or `DONT`.
    `IP_MTU`/`IPV6_MTU` (reading the path MTU) are not provided.
  - `IP_PKTINFO` and `IPV6_PKTINFO` in `sendmsg()` (choosing the source
    address per datagram) are refused with `EINVAL`.
  - IPv6 datagrams larger than the MTU without "don't fragment" are sent
    as fragments, but Haiku's IPv6 fragment reassembly does not deliver
    them (inherited; see the roadmap's `F-43` notes). QUIC never sends such
    datagrams.
- Fixed on the way (stock Haiku): every `sendmsg()` with control data on a
  UDP socket failed with `EOPNOTSUPP` (UDP had no hook for it); UDP passed
  its own protocol object to the IP layer's receive-option code, which read
  its flags from the wrong structure (spurious or missing control
  messages); `IPV6_RECVHOPLIMIT` always reported 64; the IPv6 send path
  put the traffic class into the wrong header bits (latent, as nothing
  could set it before); and a
  packet with an IPv6 fragment header could make the receive thread loop
  forever (wrong extension header lengths), which stopped all loopback
  traffic.

Implementation: `src/add-ons/kernel/network/protocols/ipv4/ipv4.cpp`,
`ipv6/ipv6.cpp`, `udp/udp.cpp`; the received TOS/traffic class and hop
limit travel with the buffer (`net_buffer::traffic_class`, `hop_limit`),
`MSG_CTRUNC` through `NET_BUFFER_CONTROL_TRUNCATED` (`net_socket.cpp`).

Since: the commit that added `IP_RECVTOS` to `<netinet/in.h>`. Tests:
`3rdparty/ce/tests/posix_compat/quic_udp_test.cpp` (32 checks).

### Memory semantics for V8 and PartitionAlloc

What V8 and PartitionAlloc (Chromium, Node.js, Electron) expect from the
virtual memory system, as Linux provides it:

- `madvise(MADV_DONTNEED)` on private memory now works as on Linux: the
  pages are freed, and the next access sees zeros (anonymous memory) or the
  file's contents (private file mappings), also for memory shared
  copy-on-write with a `fork()`ed child (the child keeps its copy) and in
  mappings split by `mprotect()` or `mmap(MAP_FIXED)`. Shared mappings keep
  their contents, as on Linux. Stock Haiku accepted the call and did
  nothing, so PartitionAlloc's decommit/recommit handed out pages that
  were not zero.
- Already working, and now tested: `PROT_NONE` reservations up to a
  terabyte (V8's sandbox) commit no memory; `mprotect()` of sub-ranges
  commits only those pages and the rest still faults; read-write/read-
  execute toggling; `mmap(MAP_FIXED, PROT_NONE)` over committed pages at
  the same address (V8's `DecommitPages()`), which frees them;
  `munmap()` of sub-ranges; `MADV_FREE` (frees at once; the contents read
  as zero or as before, both allowed).
- None of the calls V8 checks with `CHECK(success)` (reserve, commit,
  decommit, discard, release, permission changes) failed in the test, so
  the Chromium port's V8 "Check failed: success" tab crash is not
  explained by them alone; it needs a backtrace from the port.
- **Differences from Linux:** `MADV_DONTNEED` leaves memory untouched in
  the rare cases where another area maps the same pages (`clone_area()`)
  or for device memory. Pages shared with a `fork()`ed child cost a new
  zeroed page each (Linux maps its shared zero page).

Implementation: `dontneed_area_range()` in `src/system/kernel/vm/vm.cpp`.

Since: the commit that added `dontneed_area_range()`. Tests:
`3rdparty/ce/tests/posix_compat/vm_semantics_test.cpp` (20 checks).

### eventfd

A 64-bit counter as a file descriptor, for wakeups between threads and
processes. The Linux and FreeBSD semantics are matched: counter mode and
`EFD_SEMAPHORE`, `EFD_NONBLOCK`, `EFD_CLOEXEC` (plus `EFD_CLOFORK`, a Haiku
extension), 8-byte reads and writes, `EAGAIN` on overflow or empty counter,
and readability and writability reported to `poll()`.

Use it wherever a port emulates a wakeup with a pipe or socketpair on Haiku:
event-loop wakeups (glib's `GWakeup`, libuv async handles), thread pools,
and cross-process signalling.

Since: commit `dba8f621`. Tests: `3rdparty/ce/tests/posix_compat/eventfd_test.cpp`.

### Process descriptors (pidfd)

A file descriptor that refers to one process, as Linux's `<sys/pidfd.h>`
(glibc 2.36+) offers; Rust's standard library, GLib, Chromium and Electron
use it to wait for and signal children without pid races. The same kernel
object serves Linux programs in Renguin.

- `pidfd_open(pid, flags)`: flags 0 or `PIDFD_NONBLOCK`; the descriptor is
  always close-on-exec. A thread ID that is no team's is `EINVAL`.
- Readable (`poll()`, `select()`, epoll) once the process has exited, before
  and after it has been waited for; `read()`/`write()` are `EINVAL`.
- `waitid(P_PIDFD, fd, &info, options)` waits for it when it is a child
  (`ECHILD` otherwise); on a `PIDFD_NONBLOCK` descriptor a child that has
  not changed state is `EAGAIN`.
- `pidfd_send_signal(fd, sig, info, 0)`: `ESRCH` once the process has
  exited, never another process. With a `siginfo_t`, another process may
  only be sent `SI_QUEUE` or a negative code (`EPERM`).
- `pidfd_getfd(fd, targetfd, 0)`: a close-on-exec copy of another process's
  descriptor (shared open file description); root, or the same user as all
  of the target's IDs; never the kernel team's.
- `pidfd_getpid(fd)`: the process ID. **Differs from Linux:** it still
  returns the ID after the process has been waited for (Linux: `ESRCH`).
- Not offered: Linux 6.9's `PIDFD_THREAD` and `PIDFD_SIGNAL_*` flags
  (`EINVAL`), `POLLHUP` after the wait. Declared unless strict POSIX is
  asked for (`_POSIX_C_SOURCE` without `_DEFAULT_SOURCE` or `_GNU_SOURCE`).

Since: batch 17 (R4, roadmap `F-69`). Tests:
`3rdparty/ce/tests/posix_compat/pidfd_test.cpp`; Linux programs:
`3rdparty/ce/tests/renguin/linux/libc-pidfd.c`.

### futex()

A fast user-space lock primitive with Linux's shape and semantics
(`futex(2)`), for ports written against Linux: Mesa, Wine and others wait on
32-bit words with it. OpenBSD's `futex()` is a subset of the same call; a
port written for it works unchanged. The kernel's futexes are shared with
Linux programs in Renguin: a native and a Linux process can wait for and wake
each other on one word in shared memory.

- `futex(uaddr, op, val, timeout, uaddr2, val3)` returns what Linux's call
  returns (the number woken, or woken and moved; 0 for a wait that was woken)
  or -1 with `errno`.
- `FUTEX_WAIT` (relative timeout), `FUTEX_WAIT_BITSET` (absolute, on
  `CLOCK_MONOTONIC`, or `CLOCK_REALTIME` with `FUTEX_CLOCK_REALTIME`),
  `FUTEX_WAKE`, `FUTEX_WAKE_BITSET`, `FUTEX_REQUEUE` and `FUTEX_CMP_REQUEUE`
  (the number to move goes in `timeout`, as in Linux), each also with
  `FUTEX_PRIVATE_FLAG`.
- Private futexes are keyed by the process and the address; shared ones in
  shared memory (`MAP_SHARED` mappings, files, `clone_area()`d and System V
  memory) by the memory and the offset, so they work across `fork()` and
  between processes.
- An area becomes shared memory when it is first `clone_area()`d. A shared
  (non-private) wait already queued on a word in it before that is keyed the
  old way and misses later wakes until it times out or is interrupted:
  clone an area before threads wait on it, or create it shared
  (`B_CLONEABLE_AREA` and a clone, or `mmap(MAP_SHARED)`). A clone that is
  refused leaves the area as it was.
- Errors as Linux's: `EAGAIN` (the word changed), `ETIMEDOUT`, `EINTR`,
  `EINVAL` (misaligned, bitset 0, bad timeout), `EFAULT`.
- Not offered: `FUTEX_WAKE_OP`, the PI operations and `futex_waitv()` for
  native programs (`ENOSYS`); a Linux-style `syscall(SYS_futex)` comes with
  `<sys/syscall.h>` (batch 19). Declared unless strict POSIX is asked for.

Since: batch 18 (R16 PR 3, roadmap `F-27`). Tests:
`3rdparty/ce/tests/posix_compat/futex_test.cpp`.

### Robust mutexes

POSIX.1-2008 robust mutexes: when the owner of a mutex with
`PTHREAD_MUTEX_ROBUST` dies holding it, the next locker gets `EOWNERDEAD`
and owns it; `pthread_mutex_consistent()` makes it usable again, and
unlocking it without that makes it `ENOTRECOVERABLE`. Process-shared robust
mutexes in shared memory survive the death of the owning process (by
`exit()`, a crash or `SIGKILL`).

- `pthread_mutexattr_setrobust()`/`getrobust()` with `PTHREAD_MUTEX_STALLED`
  (the default) or `PTHREAD_MUTEX_ROBUST`; all mutex types and
  `PTHREAD_PROCESS_SHARED` combine with it; condition variables work with
  it (a wait may return `EOWNERDEAD`).
- The owner may die by returning from its thread, `pthread_exit()`,
  `kill_thread()`, a fatal signal or its team's exit; the kernel releases
  its robust mutexes in every case.
- `exec()` releases the calling thread's robust mutexes too, as in Linux.
- A thread holds at most 64 robust mutexes at once; one more is `EAGAIN`.
- The lock word holds 30 bits of the owner's thread ID (as Linux's
  `FUTEX_TID_MASK`); thread and team IDs wrap below `0x40000000` for this.
- Mutexes without the attribute are unchanged (Haiku's protocol;
  `struct _pthread_mutex` keeps its size and layout).

Since: batch 18 (R16 PR 3, roadmap `F-27`); the lock protocol is adapted from
musl. Tests: `3rdparty/ce/tests/posix_compat/robust_mutex_test.cpp`.

### Another process's memory (process_vm_readv)

Linux's `process_vm_readv()` and `process_vm_writev()` (glibc 2.15+): copy
between this process's memory and another's in one call, without stopping
it. Debuggers, profilers, crash reporters and sandboxes (Chromium's
crashpad, Firefox's minidump writer, `perf`-style tools) use them. The same
kernel code serves Linux programs in Renguin (their `ptrace()` too).

- `process_vm_readv(pid, local, liovcnt, remote, riovcnt, 0)` and
  `process_vm_writev(...)`: the bytes transferred. A transfer stops at the
  first remote vector that cannot be transferred whole; it is an error only
  when nothing was transferred (`EFAULT` for an unmapped address on either
  side).
- `EINVAL` for flags other than 0 and for more than `IOV_MAX` (1024)
  vectors on either side; nothing to transfer is 0 before the process is
  looked up; `ESRCH` for no such process (a thread ID names its process).
- Who may: root, or the same user as all of the target's real, effective
  and saved IDs (Haiku's rule for who may debug whom); never the kernel
  team (`EPERM`).
- A write never reaches a read-only page (`EFAULT`), and no call reaches
  the address range the kernel keeps for itself in a process (Renguin's
  scratch window).
- Declared in `<sys/uio.h>` unless strict POSIX is asked for
  (`_POSIX_C_SOURCE` without `_DEFAULT_SOURCE` or `_GNU_SOURCE`).

Since: batch 17 (R7, roadmap `F-69`). Tests:
`3rdparty/ce/tests/posix_compat/process_vm_test.cpp`; Linux programs:
`3rdparty/ce/tests/renguin/linux/libc-ptrace.c` (part `process_vm`).

### timerfd

Timers delivered through a file descriptor, so an event loop can wait for
timers and I/O in one `poll()`.

- Clocks: `CLOCK_MONOTONIC` and `CLOCK_REALTIME`. Absolute `CLOCK_REALTIME`
  timers follow changes of the system time.
- Flags: `TFD_NONBLOCK`, `TFD_CLOEXEC`, `TFD_CLOFORK` (Haiku extension),
  `TFD_TIMER_ABSTIME`.
- `read()` returns the number of expirations since the last read. Periodic
  timers count every elapsed period, even when nobody read for a while.
- **Not supported:** `TFD_TIMER_CANCEL_ON_SET` fails with `EINVAL`, so
  callers fall back to their own clock-change handling.
- `write()` fails with `EINVAL`, as on Linux.

Since: commits `626dd266`, `b1d575c2`. Tests: `timerfd_test.cpp`.

### memfd_create

An anonymous, memory-backed file: size it with `ftruncate()`, `mmap()` it
`MAP_SHARED`, pass it to another process over a UNIX socket
(`SCM_RIGHTS`) or by `fork()`. It disappears when the last descriptor and
mapping are gone. This is the shared-memory pattern of Wayland (`wl_shm`
pools), Chromium/Electron IPC, Mesa and PipeWire.

- Flags: `MFD_CLOEXEC`, `MFD_ALLOW_SEALING`, `MFD_NOEXEC_SEAL` (sealable,
  starts with `F_SEAL_EXEC`), `MFD_EXEC` (accepted; the file is never
  executable). `MFD_HUGETLB` fails with `EINVAL`.
- File sealing, as on Linux: `fcntl(fd, F_ADD_SEALS, seals)` and
  `fcntl(fd, F_GET_SEALS)` (`<fcntl.h>`), shared by every descriptor and
  process using the file:
  - `F_SEAL_SHRINK`, `F_SEAL_GROW`: `ftruncate()` to a smaller/larger size,
    `write()` past the end and `posix_fallocate()` past the end fail with
    `EPERM`;
  - `F_SEAL_WRITE`: `write()` and new writable `MAP_SHARED` mappings fail
    with `EPERM`; adding it fails with `EBUSY` while a writable shared
    mapping exists; existing read-only shared mappings cannot be made
    writable with `mprotect()`; `MAP_PRIVATE` copies stay allowed;
  - `F_SEAL_FUTURE_WRITE`: like `F_SEAL_WRITE`, but mappings that are
    already writable keep working;
  - `F_SEAL_EXEC`: `chmod()` cannot change the execute bits;
  - `F_SEAL_SEAL`: no more seals (`EPERM`). Without `MFD_ALLOW_SEALING`
    the file starts with it, as on Linux.
  - Errors: `EINVAL` for unknown seals and for files that are not memfds
    (as for Linux file systems without sealing), `EPERM` for a read-only
    descriptor.
- **Differences from Linux:** the seal values and `F_ADD_SEALS`/
  `F_GET_SEALS` command numbers are Haiku's (`fcntl()` commands are bits
  here); use the names. A `write()` racing an `ftruncate()` on a file with
  size seals may see the size before the other call completes (Linux
  holds the inode lock across both); the seals cannot be bypassed.
- Names are for debugging only; up to 249 bytes, any characters.

Implementation: `src/libs/gnu/memfd.cpp`; sealing in the kernel
(`src/system/kernel/fs/vfs.cpp`, "file seals", and `_vm_map_file()` in
`src/system/kernel/vm/vm.cpp`).

Since: commit `e671e003`; sealing since the commit that added
`F_ADD_SEALS` to `<fcntl.h>`. Tests: `memfd_test.cpp` (sealing: 19
checks).

### A small /proc

Since the 2026-11-14 batch (Chromium R-1, R-2, R-6), native programs can
`open()` a few Linux `/proc` paths. There is no `/proc` directory or file
system: the kernel answers these absolute paths in `open()`/`openat()`
(also through `fopen()`), and only for native teams (Linux programs under
Renguin have Renguin's full `/proc`).

- `/proc/self/fd/N`, `/proc/<own pid>/fd/N` and `/dev/fd/N`: as on Linux,
  a **new open file description** for the file behind descriptor `N`, with
  the access mode and flags asked for (`O_CLOEXEC`, `O_APPEND`, ...), its
  own position, the same node. The file's permissions decide, not `N`'s
  mode. Seals stay with the file, so on a memfd opened again `O_RDONLY`,
  `mmap(PROT_READ, MAP_SHARED)` works and sees writes made through the
  other descriptor, while `mmap(PROT_WRITE, MAP_SHARED)` fails with
  `EACCES` and a later `mprotect(PROT_WRITE)` with `EPERM`; `O_TRUNC` on a
  file sealed against shrinking or writing fails with `EPERM`. A closed
  `N` gives `ENOENT`; sockets and other objects without a file give
  `ENXIO`. Directories can be reopened read-only. Chromium's
  `CreateAnonymousRegion()` can use its Linux path unchanged; `/dev/fd/N`
  works the same.
- `/proc/self/maps` (and `/proc/<own pid>/maps`): Linux's format, one line
  per area: `start-end perms offset dev inode path`. Areas of an image show
  its path, device and inode; `offset` is the area's address minus the
  image's load bias, so `start - offset` is the load base symbolizers
  expect. Other areas show their Haiku area name. `perms` always ends in
  `p` (Haiku areas do not record shared/private).
- `/proc/sys/fs/inotify/max_user_watches` (`8192`) and
  `max_queued_events` (`16384`): Renga's limits are per inotify instance,
  Linux's per user; with one instance per process the numbers agree.
- Read-only: writing fails with `EACCES`. Other `/proc` paths give
  `ENOENT` for native programs.
- `stat()`, `lstat()` and `access()` of these paths (since batch 5): the
  stat of `/proc/self/fd/N` and `/dev/fd/N` is that of the file behind
  `N` (as Linux's `stat()`, which follows the fd link; `lstat()` gives the
  same, there being no link to report); `/proc/self/maps` and the inotify
  files are regular files; `access(W_OK)` on the generated files fails
  with `EACCES`.
- **Not provided:** `readlink()` and directory listings of these paths
  (`/proc/self/fd` cannot be listed; use `close_range()` or `getrlimit()`
  to close descriptors), relative paths from `/`.
- Linux programs under Renguin: `/proc/self/fd/N` now also reopens the
  file (before, a duplicate sharing position and mode); descriptors that
  cannot be reopened are still duplicated. Renguin's `/proc/<pid>/maps`
  shows image paths too.

Since: the 2026-11-14 batch. Tests: `proc_test.cpp` (every image).

### POSIX message queues

`mq_open()`, `mq_send()`, `mq_timedsend()`, `mq_receive()`,
`mq_timedreceive()`, `mq_getattr()`, `mq_setattr()`, `mq_notify()`,
`mq_close()`, `mq_unlink()`, as specified by POSIX.1-2017.

- A `mqd_t` is a file descriptor (as on Linux and FreeBSD): `poll()` reports
  `POLLIN` while messages are queued and `POLLOUT` while there is room.
  Descriptors are closed on `exec()`, as POSIX requires.
- Names are `"/name"` (one leading slash, no other slashes). Owner, group
  and mode are checked on open; only the owner or root may `mq_unlink()`.
- Messages come out highest priority first, oldest first within a priority.
  `MQ_PRIO_MAX` is 32768.
- Defaults when `attr` is `NULL`: 10 messages of 8192 bytes (as Linux).
  Limits: 1024 messages, 1 MiB per message, 64 MiB per queue, 1024 queues.
- `mq_notify()` supports `SIGEV_SIGNAL` (with `si_code == SI_MESGQ`),
  `SIGEV_THREAD` and `SIGEV_NONE`. Blocking calls are restarted after
  `SA_RESTART` handlers and fail with `EINTR` otherwise, as on Linux.

Since: commit `06fb0d25`. Tests: `mqueue_test.cpp`.

### System V shared memory

`shmget()`, `shmat()`, `shmdt()`, `shmctl()` (`IPC_STAT`, `IPC_SET`,
`IPC_RMID`), as specified by POSIX.1-2017, in libroot.

- `shm_nattch` is exact: it counts every process with the segment
  attached, including children that inherited it by `fork()`, and drops
  when a process exits or `exec()`s without calling `shmdt()`. PostgreSQL's
  check for a running server relies on this.
- Attached segments are shared across `fork()` and dropped on `exec()`.
  `SHM_RDONLY` attaches are really read-only (writes fault).
- `IPC_RMID` removes the identifier at once; attached processes keep using
  the memory, which is freed after the last detach.
- Memory is allocated lazily: an untouched segment costs nothing.
- `SHMLBA` is 4096; `SHM_RND` rounds an attach address down to it.
- Limits: 4096 segments, each up to half of physical memory, all together
  up to the size of physical memory. Linux-only commands (`IPC_INFO`,
  `SHM_INFO`, `SHM_LOCK`) fail with `EINVAL`.

Since: commit `c6cbef2e`. Tests:
`shm_test.cpp`.

### libc additions

- `getrandom()`: the kernel generator `getentropy()` uses, without its
  256-byte limit (up to 32 MiB per call, as Linux). Haiku's generator is
  seeded before any program runs, so it never blocks and the `GRND_*`
  flags change nothing.
- `getauxval()`: Haiku has no auxiliary vector, so the values are derived
  from the process and program image: `AT_PHDR`/`AT_PHENT`/`AT_PHNUM`/
  `AT_ENTRY` (from the program's ELF header), `AT_BASE` (runtime loader),
  `AT_PAGESZ`, `AT_HWCAP` (x86: CPUID 1 EDX, as Linux), `AT_HWCAP2` (0),
  `AT_RANDOM` (16 bytes per process), `AT_EXECFN`, `AT_PLATFORM`,
  `AT_CLKTCK`, `AT_UID`/`AT_EUID`/`AT_GID`/`AT_EGID`, `AT_SECURE`,
  `AT_MINSIGSTKSZ`. Others (including `AT_SYSINFO_EHDR`: no vDSO) return 0
  with `ENOENT`, as glibc does.
- `backtrace()` and friends: frames come from the unwind tables, so code
  built without frame pointers works. A frame is only named after a
  function it lies inside (dynamic symbol and its size); frames in static
  functions print as `image(+0xoffset)`, resolvable with `addr2line`,
  instead of the misleading nearest-symbol names glibc can print.
  `backtrace_symbols_fd()` does not allocate (usable in crash handlers).
  Offsets follow glibc (since the 2026-11-14 batch): an address belongs to
  an image if it lies in any of its mapped segments (read-only, executable
  or data, in any order, so lld's leading read-only segment is covered),
  and `OFF` in `image(+0xOFF)` is the address minus the image's load bias
  (`l_addr`: where the segment with file offset 0 was mapped, minus its
  `p_vaddr`). `OFF` is therefore the ELF virtual address, which
  `addr2line -e image` and `llvm-symbolizer` take directly (the
  "image" base, not the executable segment's start). For a shared object or
  PIE linked at 0 this is the offset from the image's first byte;
  `image_info.text` is the lowest address of all the image's read-only
  regions, which for such images is the load address. An address in no
  image prints as `[0x...]`.
- `copy_file_range()`: user-space copy through a buffer; works across file
  systems; `EINVAL` for flags, non-regular files and overlapping ranges in
  one file, `EBADF` for an `O_APPEND` output.
- `sendmmsg()`/`recvmmsg()`: in libnetwork, as loops over
  `sendmsg()`/`recvmsg()` with Linux's error and `MSG_WAITFORONE`/timeout
  semantics. Correct, not yet faster than single calls.

Since: commit `9fef005a`. Tests:
`libc_ext_test.cpp`, `execinfo_test.cpp` (glibc offsets, lld-style
layout with a non-zero image base).

### User contexts (`<ucontext.h>`)

`getcontext()`, `setcontext()`, `makecontext()` and `swapcontext()`, the
basis of coroutine code (QEMU's coroutine backend, libtask, older
green-thread runtimes). In libroot; x86_64 for now (other architectures
need their own small assembly file).

- A context holds the callee-saved registers, stack and instruction
  pointers, the x87 control word and MXCSR (so rounding modes are per
  context), and the signal mask. Switching costs one `sigprocmask()`
  syscall, as with glibc.
- `makecontext()` passes any number of arguments the ABI way (six in
  registers, the rest on the stack) and reads them as 64-bit values, so
  pointer arguments work as with glibc. Stacks are 16-byte aligned.
- Returning from a `makecontext()` function resumes `uc_link`; with a
  NULL `uc_link` the process exits with status 0 (glibc's behaviour).
- `<sys/ucontext.h>` exists for code that includes it.

Since: commit `e3e8cb3b`. Tests:
`ucontext_test.cpp`.

### TCP keepalive

`SO_KEEPALIVE` now does what it does elsewhere: an idle connection is
probed, and one whose peer has gone away fails with `ETIMEDOUT` instead
of staying open forever. The per-socket tunables are there too.

- `TCP_KEEPIDLE` (seconds idle before the first probe, default 7200),
  `TCP_KEEPINTVL` (seconds between probes, default 75) and `TCP_KEEPCNT`
  (unanswered probes before giving up, default 9), set with
  `setsockopt(fd, IPPROTO_TCP, ...)`. Ranges as on Linux: 1..32767 s and
  1..127 probes, `EINVAL` otherwise.
- The numeric values are FreeBSD's (0x100, 0x200, 0x400), not Linux's
  (4, 5, 6; Linux's 4 is Haiku's `TCP_NOPUSH`). Code that uses the names,
  as libcurl, libuv, OpenSSH and most others do, needs nothing. Code
  guarded by `#ifdef __linux__` around these options should test for
  `#ifdef TCP_KEEPIDLE` instead; that is also the upstream-friendly fix.
  macOS's `TCP_KEEPALIVE` (idle time) is not provided; use
  `TCP_KEEPIDLE`.
- Accepted sockets inherit `SO_KEEPALIVE` and the three values from the
  listening socket.
- When the peer stops answering, blocked `recv()`/`read()` calls return
  `ETIMEDOUT`, `SO_ERROR` reports it, and later writes fail.
- Changing idle or interval on a connected socket takes effect at once.

Stock Haiku accepts `SO_KEEPALIVE` but never sends a probe and has no
`TCP_KEEP*` options, so ports often disabled keepalive or patched it
out; those patches can be dropped.

Since: commit `9c6d9157`. Tests:
`tcp_keepalive_test.cpp`.

### TCP_INFO

`getsockopt(fd, IPPROTO_TCP, TCP_INFO, &info, &length)` fills a
`struct tcp_info` for any TCP socket.

- The layout is FreeBSD's. Its first part, up to `tcpi_rcv_space`, matches
  Linux byte for byte, so code reading `tcpi_rtt`, `tcpi_rttvar`,
  `tcpi_snd_mss`, `tcpi_rcv_mss`, `tcpi_snd_cwnd`, `tcpi_snd_ssthresh`,
  `tcpi_rcv_space` or `tcpi_last_data_recv` works unchanged.
- Units are FreeBSD's: microseconds for times, bytes for windows. The one
  difference that matters for Linux code: `tcpi_snd_cwnd` is in bytes, not
  segments (divide by `tcpi_snd_mss`). `tcpi_last_data_recv` is
  microseconds (Linux: milliseconds).
- `tcpi_state` is a BSD `TCPS_*` value from `<netinet/tcp_fsm.h>`
  (`TCPS_ESTABLISHED` is 4), not Linux's `TCP_ESTABLISHED` (1). Compare
  against the `TCPS_*` names, as FreeBSD ports already do.
- Filled in: state, options and window scales, RTO, MSS both ways, RTT and
  variation, congestion window, slow start threshold, receive space, peer
  window, `tcpi_snd_nxt`/`tcpi_rcv_nxt`. Retransmission counters and the
  other `__tcpi_*` fields read as zero.
- Like on Linux and FreeBSD, a shorter buffer gets the start of the
  structure. `TCP_INFO` is 0x20 (FreeBSD's number); code guarded by
  `#ifdef __linux__` should test `#ifdef TCP_INFO` instead.

Since: commit `dcb5350b`. Tests: `tcp_info_test.cpp`.

### Abortive close

`close()` with `SO_LINGER` set to `{1, 0}` now sends a reset, as everywhere
else: the peer's blocked `recv()` returns `ECONNRESET` at once and its
writes fail. Stock Haiku sent nothing, leaving the peer connected to a
socket that no longer existed. Workarounds in ports (timeouts added only
for Haiku, say) can go.

Since: commit `efd6464a`. Tests: `tcp_close_test.cpp`.

### virtio-blk disks

Renga ships the `virtio_block` driver on x86_64 (stock Haiku only does on
ARM and RISC-V), so VMs using virtio-blk disks (the default in
virt-manager/libvirt and Proxmox) see them and can boot from them. The
driver flushes the host cache on `fsync()`/`B_FLUSH_DRIVE_CACHE` and passes
trims through (DISCARD, or WRITE ZEROES with unmap), so `fstrim` gives
space back to sparse or thin images. Not a porting API, but useful when a
port's CI or test VM uses virtio-blk.

Since: commit `5b068a5e`. Tests: `vblk_test.cpp`.

### virtio-sound

Audio output and input in virtual machines (QEMU `-device
virtio-sound-pci`) through the standard Media Kit path: the card is an
hmulti device (`/dev/audio/hmulti/virtio_sound/<n>`), so the multi_audio
media add-on offers it as an output and as a physical input, and recording
apps (SoundRecorder, a port's Media Kit capture code) record from it like
from an HDA card. Stereo, 44.1 or 48 kHz, 16-bit (32-bit or float only if
the host device lacks 16-bit). The input always runs at the output's rate;
a client that asks for another input rate gets the output rate, as
`B_MULTI_GET_GLOBAL_FORMAT` reports. QEMU only feeds the input from audio
backends that have one (PulseAudio, PipeWire, ALSA, SDL, ...); with the
`wav` or `none` backends the input stays silent and playback is not
affected.

For porters writing their own hmulti client (rare; use the Media Kit):
capture rides on `B_MULTI_BUFFER_EXCHANGE`, which stays paced by playback.
`record_buffer_cycle` is the record buffer just filled, or -1 if none
finished since the last exchange; read it before the next exchange, which
gives it back to the device. A client must keep playing (silence is fine)
to record.

Since: commits `658d1756`, `fbbb290a` (playback); capture in the commit that
changed this paragraph. Tests: `vsnd_test.cpp`.

### Per-application audio, routing and loopback

The system mixer keeps every application's stream apart (PipeWire and
PulseAudio call them sink inputs): each has its own volume, mute and output
device, remembered per application signature across application and media
service restarts. Recording "what you hear", or one application, is an
ordinary Media Kit source. Nothing changed in the public API; ports use
plain Media Kit calls:

- **Capture of the system's sound (OBS, Sunshine, screen recorders).** The
  mixer add-on has a second flavor, "What you hear (loopback)"
  (`B_BUFFER_PRODUCER | B_PHYSICAL_INPUT`, `B_FLAVOR_IS_GLOBAL`). Find it
  with `BMediaRoster::GetDormantNodes()` (kinds `B_PHYSICAL_INPUT`),
  instantiate it with `InstantiateDormantNode(info, &node,
  B_FLAVOR_IS_GLOBAL)`, and connect to its output like to a sound card's
  input (`BMediaRecorder::Connect(node, &output, &format)`). Each instance
  is independent. It records every stream before the master volume, so a
  recording does not depend on the speaker volume; its preferred format is
  16-bit stereo at the mixer's rate, but it converts to any raw audio format
  and rate asked for (float, 32/16/8-bit; 1-8 channels; 4-384 kHz).
- **Capture of one application.** Set the loopback's text parameter 2
  (`B_TEXT_PARAMETER`, hidden, named `renga:loopback_signature`) to the
  application's signature; an empty string records everything again. The
  discrete parameter 1 offers the same choice by name for generic GUIs.
  The selection survives the application quitting and starting again.
- **Per-stream controls.** Each stream is a group in the system mixer's
  parameter web, as before, with a `B_MUTE` and a `B_GAIN` parameter, and
  two additions: a hidden null parameter of kind `renga:app_signature`
  named after the application's signature, and a `B_OUTPUT_MUX` discrete
  parameter "Output" (0: the default output, n: the n-th output device).
  The stream's mixer input id is the parameters' `id >> 16`.
  `headers/private/media/AudioStreamControl.h` wraps this (header-only, no
  ABI) for Renga's own tools; ports may copy it.
- **Gain values are not plain decibels.** As in upstream Haiku, the mixer's
  "dB" bend the scale for even-feeling sliders (exponent 1.8 below 0 dB and
  1.4 above, over -60 to +18): -12 on the slider is about -3.3 dB. Code
  that needs a precise attenuation should invert that curve
  (`mixer_gain()` in `3rdparty/ce/tests/media/media_test.cpp`).
- **Output devices** keep their flavor names; identical cards now get
  " 2", " 3", ... so that each can be chosen (two virtio cards: "Virtio
  Sound", "Virtio Sound 2"). A stream routed to a device that is not
  available plays on the default output until the device is there again.
- **Recording gain.** Sound card inputs (multi_audio) have a software
  "Recording gain" parameter (`B_GAIN`, -40 to +20 dB, real decibels, id
  `0x52474e01`), for cards without a gain control of their own.
- **Recording from a sound card nothing plays on works.**
  `BMediaRecorder::Start()` now also starts a source that is its own time
  source (every sound card); upstream only started its time source, so
  such a recording got no data. The mixer no longer stops the default
  sound card while something records from its input.

- **Leaving applications out (OBS's own monitoring).** A loopback's
  hidden text parameter of kind `renga:loopback_exclude` (id 4,
  "Excluded applications", at most 4 KiB) lists signatures, one per line,
  whose streams it does not record; empty: none. It applies to "every
  stream" and to a one-application loopback alike, and is read back
  normalized. `AudioStreamControl::SetLoopbackExclusions(node, list)`.
  Find the parameter by kind, not by id (the request proposed id 3,
  which the sinks' `renga:clock_drift` already has).
- **One process rather than one application.** Kind
  `renga:loopback_team` (id 5): a team id in decimal; above 0 the
  loopback records only that team's streams (the signature selection is
  then not looked at; exclusions still apply). "" or "0": by signature.
  For helper processes of one executable (OBS's browser sources).
  `AudioStreamControl::SetLoopbackTeam(node, team)`.
- **Heard by recorders only.** A stream routed to "None (loopback only)"
  (the "Output" parameter's item after the devices, value <device count>
  + 1; route name `RENGA_LOOPBACK_ONLY_ROUTE`, "renga:loopback-only")
  plays on no card and is left out of "every stream" loopbacks, but is
  recorded by loopbacks that select its application or team.
  `AudioStreamControl::SetLoopbackOnly(id, true)`.
- **Each stream's team.** A stream's group has a hidden null parameter
  of kind `renga:app_team` named after the team it comes from, in
  decimal (none for streams of media add-ons): `AudioStream::team`,
  `AudioStreamControl::FindStream(team)`. With it a loopback by team
  (`renga:loopback_team`) can be chosen for exactly the process that
  plays, without matching signatures or names. (F-58 batch 2, O-17.)
- **Loopback only for now, by team.** The system mixer's hidden text
  parameter of kind `renga:loopback_only_teams` lists teams whose streams
  are loopback only (as "None (loopback only)" above) without anything
  being remembered: write "<team> 1" to add a team, "<team> 0" to remove
  it; reading gives the teams, one per line. Set it before the team's
  stream starts and not even its first buffer reaches a card (the mixer
  applies it while the connection is made); streams already playing
  switch at once. Nothing is saved: the streams' remembered "Output"
  choice is left alone, the team is forgotten when it quits, and the
  application's next process plays as its settings say. A choice the
  user makes in a stream's "Output" menu (or a route set by name) wins
  for that stream. `AudioStreamControl::SetTeamLoopbackOnly(team, on)`
  (`B_BAD_VALUE` for a team that does not run; call `Update()` first),
  `GetLoopbackOnlyTeams()`; such a stream reads `loopbackOnly` and
  `transientLoopbackOnly` true, and its "Output" menu shows "None
  (loopback only)". For a program's own helper processes (OBS's browser
  sources): with the team of each stream known (above), there is no need
  for a second application signature to keep their sound off the
  speakers. (F-58 batch 2, O-18.)
- **Virtual devices, ducking, several inputs, microphone processing**
  (batch 11; `AudioStreamControl.h` documents each format). A stream
  routed to `renga:virtual:<name>` (`AudioStreamControl::VirtualRoute()`)
  plays on no sound card and is left out of "What you hear"; a loopback
  started for the "signature" `renga:virtual:<name>` records exactly the
  streams routed there (a PulseAudio null sink and its monitor). The
  names users created: the mixer's `renga:virtual_devices` text
  (`GetVirtualDevices()`). `renga:combined_inputs` ("<virtual>\t<input
  device>" lines) connects sound card inputs into the mixer routed to a
  virtual device, so that one loopback records several microphones mixed
  (open: the connection is made, but the recordings do not reach the mix
  yet; not in the Audio preferences until they do);
  `renga:ducking` ("on", "amount", "trigger <signature>" lines) lowers
  every other stream while a trigger application is heard. A sound
  card's multi_audio node has `renga:input_processing` ("mute", "gate",
  "agc", "highpass"), applied to what it records, kept per device;
  push-to-talk and the mute key set "mute" on every input. For OBS-style
  programs: record a virtual device to get a submix without the
  speakers hearing it.
- **Routes by device name.** The system mixer's hidden text parameter of
  kind `renga:routes` lists "<input id> <device name>" per stream;
  writing one such line routes that stream to the device of that flavor
  name, present or not ("<input id> " is the default output again). The
  stream plays on the default output while the device is absent and
  moves there when it appears (hot-plug), and the route is remembered per
  signature. `AudioStreamControl::SetRoute(id, name)`. The "Output" menus
  show such a route as "<name> (not available)".
- **Linux programs: one application each (batch 19, R10 part 1).**
  `pulse_server` (below, "Sound for Linux programs") plays all Linux
  programs from one team, so the mixer would see one application. Its
  streams carry their program instead: each sound player is named
  `pulse:<binary>/<name>` (`headers/private/media/PulseStreamIdentity.h`,
  `parse_pulse_stream_name()`), and the mixer, only for producers whose
  team has the signature `application/x-vnd.Renga-PulseServer` and runs
  `/boot/system/servers/pulse_server` (the signature alone can be declared
  by any program), gives the
  stream the signature `application/x-vnd.Renga-linux-<binary>` and the
  name `<name>` (libpulse's `application.process.binary` and
  `application.name`). A native program cannot claim an identity this
  way: the name means nothing for any other team. Volume, mute and output
  are remembered per signature as for native applications; the stream's
  `renga:app_team` is the server's team, so loopbacks by team see all
  Linux programs at once (by signature, one at a time). Media
  preferences' application volumes group streams by team and signature.

Since: the commits that added `MixerTap` to the mixer add-on; exclusions,
teams, loopback only and routes by name in F-58 (`d97f5a34`,
`805d2929`, `34526255`); streams' teams and loopback only by team in F-58
batch 2. Tests: `media_test.cpp`, `media_routing_test.cpp`
(renga-* images).

### Sound cards and cameras that come and go

The media services follow devices plugged in and out (USB audio today);
nothing to restart, and nothing changed in the public API:

- **Device lists.** Watch `B_MEDIA_FLAVORS_CHANGED`
  (`BMediaRoster::StartWatching(messenger, B_MEDIA_FLAVORS_CHANGED)`) and
  query again with `GetDormantNodes()`/`GetLiveNodes()`. A new sound card
  gets its flavor and node within about two seconds of being plugged in.
  Flavor IDs of a device are stable while it is plugged in but not across
  plug-ins or boots: remember devices by flavor name (identical devices are
  numbered, "QEMU USB Audio 2"), as the Media preferences and the mixer's
  routes do.
- **Default output.** When the default output is unplugged, the default
  falls back to another card and the system mixer follows; when the
  user's device comes back it is the default again. A stream routed to a
  device (see above) plays on the default output meanwhile and returns by
  itself. Playing through the system mixer (`BSoundPlayer`, SDL, cubeb
  later) needs no code for this.
- **Direct users of a sound card node** (applications that connect to the
  card instead of the mixer) see their connection end when it is
  unplugged; reconnect on `B_MEDIA_FLAVORS_CHANGED` or
  `B_MEDIA_NODE_DELETED`.
- **USB audio** devices (Audio Class 1 and 2) are ordinary hmulti cards
  (`/dev/audio/hmulti/usb/<n>`) with their volume and mute as mix
  controls. Rates are what the device offers; 44.1 and 48 kHz, 16 and 24
  bits are the usual ones.
- **Cameras.** UVC webcams are video producers of the `usb_webcam` add-on
  (`B_BUFFER_PRODUCER`, raw video output, `B_RGB32`). List cameras with
  `GetDormantNodes()` for kind `B_BUFFER_PRODUCER` and a raw video output
  format, as CodyCam's Camera menu does; `GetVideoInput()` gives the
  default. YUY2 cameras are converted, MJPEG ones decoded. Every image
  also has "Demo Video Producer" (`video_producer_demo`), a synthetic
  source useful for testing a port without a camera.
  `CodyCam --camera <name>` previews a given source.
- **Camera modes.** A camera node's hidden read-only text parameter of
  kind `renga:video_modes` lists what it can send, one line per size and
  encoding: `<width>x<height> <YUY2|MJPEG> <fps>,<fps>,...`, fastest
  first ("640x480 YUY2 30,15,5"). The output is always `B_RGB32`; the
  encoding says what crosses the bus. Ask for a rate with the
  connection's `field_rate`: the camera's nearest interval is used and
  put into the connected format (0: the camera's default). The demo
  producer has the same parameter. (`ab6f163f`; the UVC side needs a
  real camera to be fully tested.)
- **Virtual camera.** "Virtual Camera" (`virtual_camera` add-on, every
  image) is a camera other applications open like any other (CodyCam's
  Camera menu, the Media preferences' video input), fed by one program:
  `BPrivate::VirtualCameraFeeder` in `headers/private/media/
  VirtualCamera.h` (header-only; link `-lgnu` for `memfd_create()` and
  libnetwork). `Connect(width, height, fieldRate, slots = 3)`, then
  `WriteFrame(bits, bytesPerRow, time)` per `B_RGB32` frame,
  `Disconnect()`. Frames travel in a memfd shared with the camera node
  (the descriptor goes over a local `SOCK_SEQPACKET` socket); the node
  scales them to the size its consumer connected with. A second feeder
  gets `B_BUSY`; without one the camera sends dark grey. Its hidden text
  parameter `renga:virtual_camera` says who feeds it ("<team>
  <w>x<h> <received> <sent>": the feeder's team, the fed size, frames
  received from the feeder and buffers sent to the consumer; or "none").
  (`d6f1bc7b`)
  F-58 batch 2 (O-20): `WriteFrame(bits, bytesPerRow, time, timeout)`
  waits at most `timeout` for the node to take frames: 0 does not wait
  (`B_WOULD_BLOCK` when the node has not read the previous frames),
  another value returns `B_TIMED_OUT` when it is up, `B_INFINITE_TIMEOUT`
  waits as long as it takes (as the three-argument `WriteFrame()` always
  did and still does). A frame that could not be announced is dropped
  before it is copied; the feed stays connected. `Disconnect()` never
  waits for the node (it shuts the socket down first), also when
  media_addon_server stopped reading. `ConnectTo(path, ...)` connects to
  a node on another socket (the tests use it).
- **HDMI/DisplayPort audio**: a display audio codec (Intel, AMD, NVIDIA
  graphics) is a sound card named after the monitor ("HDMI: <monitor>",
  "DisplayPort: <monitor>"), playing stereo LPCM in the rates and sample
  sizes the monitor's ELD lists. One monitor per codec at a time;
  multichannel layouts later. Not yet tried on hardware (QEMU has no HDMI
  codec); the syslog says which connector plays ("hda: display audio on
  pin").

Since: the commits that added the device watcher to the multi_audio
add-on (hot-plug), UAC2 to `usb_audio`, and `UVCPayload.cpp` to
`usb_webcam`. Tests: `media_usb_test.cpp`, `media_video_test.cpp`
(renga-* images), `usb_audio`, `uvc` (every image).

### Screen capture and capture sessions

For screen recorders, streaming hosts and screen sharing (OBS, Sunshine,
Chromium's screen sharing through the portal once `F-43` phase D exists).
The concepts follow PipeWire's and the xdg-desktop-portal ScreenCast
interface: the user consents per application, a source is the screen, a
window or a region, frames carry damage and timestamps, audio comes from
the mixer's loopback.

- **`BPrivate::BScreenCapture`** (`headers/private/interface/ScreenCapture.h`,
  libbe). `StartScreen()`, `StartWindow(serverToken)` (the token of
  `get_window_info()`/`get_window_order()`, `headers/private/interface/
  WindowInfo.h`) or `StartRegion(rect)`, with `SCREEN_CAPTURE_INCLUDE_CURSOR`
  and, for windows, `SCREEN_CAPTURE_WINDOW_BORDER`. Then call
  `NextFrame(bitmap, &changed, &damage, &time)` at your frame rate with
  `B_RGB32` bitmaps of `Frame()`'s size: app_server copies only what changed
  since that bitmap was last filled (from the back buffer in main memory,
  see "Reading the screen" below), so an idle screen costs one round trip.
  `damage` is what changed since the previous frame (frame coordinates),
  `time` the `system_time()` of the copy. It never blocks; use two or more
  bitmaps for double buffering. Status codes: `B_NOT_ALLOWED` (the user
  said no, or did not answer within the timeout), `B_CANCELED` (the user
  stopped the capture from the indicator or the preferences),
  `B_ENTRY_NOT_FOUND` (the window is gone).
- **Permission.** The first `Start...()` of an application (by signature)
  shows the Screen recording prompt and waits for the answer (default
  timeout 2 minutes; pass your own). "Remember my decision" stores it;
  otherwise it holds until the application quits. When the timeout passes
  without an answer, `Start...()` returns `B_TIMED_OUT` (a "no" stays
  `B_NOT_ALLOWED`); the prompt stays up, and a later request joins it.
  The wait does not hold the application's app_server link (it did, up
  to the whole timeout, before F-58 `b92ace62`).
- **Asking without blocking.** `BScreenCapture::RequestPermission(
  BMessenger target, uint32 sources = SCREEN_CAPTURE_ANY_MASK)` (static)
  returns at once; the answer arrives at `target` as a
  `SCREEN_CAPTURE_PERMISSION_ANSWER` ('ScPa') message with "status"
  (`B_OK`, `B_NOT_ALLOWED`, or `B_CANCELED` when the prompt was closed
  unanswered), "request" and "sources". A known answer is sent at once.
  Then `Start...()` starts without asking. An answer belongs to the
  request it was given for (F-58 batch 2, O-16): after a "no" that was
  not remembered ("Don't allow" without "Remember my decision", or the
  prompt closed) has been delivered, the application's next
  `RequestPermission()` or `Start...()` shows the prompt again instead of
  being told "no" at once, so a "Try again" button needs one click. A
  `Start...()` that is waiting when the user answers still gets that
  answer; a "yes" without "remember" holds until the application quits,
  as before. The Screen recording
  preferences (`/boot/system/preferences/ScreenRecording`) list the
  decisions and the running captures; `ScreenRecording --set <signature>
  allow|deny|ask` and `--list` do the same from scripts. While any capture
  runs, a floating indicator with a Stop button is on screen. Haiku has no
  sandbox: this is the user's consent and a visible indicator for the
  normal capture path, not a security boundary (`BScreen::ReadBitmap()`
  still works).
- **`BPrivate::CaptureSession`** (`headers/private/media/CaptureSession.h`,
  libmedia). One object combines the video above, sampled at a steady
  frame rate, with the system mix (`systemAudio`), one application's
  streams (`audioApplication` = its signature, through the phase-1
  loopback) and the default audio input (`microphone`), all on
  `system_time()`. Give it a `Listener` to get `VideoFrame(bitmap, damage,
  time)` and `AudioData(int16 stereo 48 kHz, frames, time)` on its thread
  (a port's own encoder or network sender), and/or an `entry_ref` to write
  a file through the Media Kit's encoders. Today that is the FFmpeg
  plug-in: Matroska with MPEG-4 video and 16-bit PCM audio by default
  (`CheckEncoders()` says what is available; `fileFormat`, `videoCodec`,
  `audioCodec` take other short names). Phase 4 brings better codecs.
- **`BPrivate::ScreenCaptureNode`** (same header): the capture as a Media
  Kit node, a `B_BUFFER_PRODUCER` of `B_RGB32` raw video at the frame rate,
  each buffer's `start_time` the performance time the frame was taken.
  Register it with `BMediaRoster::RegisterNode()`, connect its output, start
  it.
- **Limits.** Window capture copies the window's area of the screen:
  without a compositor (`F-33`) a window on top of it shows in the
  capture; `NextFrame()`'s flags say when that happens (below). The video file has a constant frame rate; when the
  encoder is slower than real time the session repeats frames to keep
  audio and video in step. Multi-monitor capture waits for `F-38`.

- **Waiting for frames (F-58, `23d36b26`).** `SetFrameNotification(sem_id)` (a
  semaphore of your team): app_server releases it once when the source's
  area changes after a frame was taken, when the session stops, and at
  once if a change is already waiting; taking a frame re-arms it; -1 ends
  it. `WaitForFrame(timeout)` does the same with a semaphore of its own
  (`B_OK`: call `NextFrame()`; `B_TIMED_OUT`). A recorder can sleep
  instead of polling at its frame rate.
- **Window visibility (F-58, `23d36b26`).** `NextFrame(bitmap, &changed, &damage,
  &time, &flags)`: for window sources `SCREEN_CAPTURE_FRAME_HIDDEN`
  (hidden or minimized), `_OTHER_WORKSPACE`, `_COVERED` (partly),
  `_FULLY_COVERED` (with `_COVERED`); `SCREEN_CAPTURE_FRAME_NOT_VISIBLE`
  is the mask for "the frame does not show the window" (pause or show a
  placeholder). Region and screen sources report 0.

- **Reading the screen (F-59, `a22d9aba`).** `BScreen::ReadBitmap()` and
  `BScreenCapture` frames are copied from the back buffer in main memory,
  not from the front buffer (write-combined video memory, about 25-30 ms
  per 2560x1080 frame on a current NVIDIA card). Only what exists only in
  the front buffer is read from it: the visible area of a connected
  `BDirectWindow` and of a `BWindowScreen`, or the whole screen while a
  team holds the direct screen lock. Windows in the middle of an update
  (between `BeginUpdate()` and `EndUpdate()`) are captured from their
  last complete frame, never half drawn. `BScreenCapture` copies under
  the drawing engine's shared lock, so the pointer and drawing go on
  while a recorder captures; `ReadBitmap()` keeps the exclusive lock (an
  exact one-shot screenshot), now only for a copy from main memory.
  `ReadBitmap(bitmap, false)` no longer contains a software cursor;
  with `true` the cursor (and a drag bitmap) is drawn into the copy once,
  whether the cursor is in hardware or software. A moving hardware
  cursor is reported as damage, so captures that include the cursor
  update with it. Limitation: a software cursor over a direct window is
  part of that window's front-buffer pixels. Nothing to change in ports.
- **File size in the indicator (F-59, `00fae122`).**
  `BScreenCapture::SetOutputSize(int64 bytes)` (static, add-only) tells
  app_server how large the calling team's recording is so far; the
  recording indicator shows it next to the time recorded ("Show the time
  recorded", "Show the size of the recording" in the Screen recording
  preferences). Optional: call it every few hundred milliseconds while
  writing; without it the indicator shows the time only.

Since: the commits that added `ScreenCaptureManager` to app_server,
`CaptureSession.cpp` to libmedia and recording to Screenshot. Tests:
`screen_capture_test.cpp` (renga-* images), `screen_read_test.cpp` (every
image).

### Hide from capture and streamer mode

Batch 5 (streaming). A window can stay on screen but be blank (plain grey)
in every capture, recording and screenshot: every screen read goes through
app_server's `ScreenReader::Read()`, which fills such windows' visible
area, so recorders need no code for it.

- **Your own secret windows** (password managers, key dialogs):
  `BPrivate::BScreenCapture::SetWindowHidden(window, true)`
  (`headers/private/interface/ScreenCapture.h`). Only for the caller's
  windows; honoured while the user's "Hide from capture" switch is on (the
  default).
- **The user's rules** are in `~/config/settings/Renga/capture_privacy`
  (`headers/private/shared/capture_privacy.h`): `enabled`, `app
  <signature>`, `window <signature>\t<title>`. The Screen recording
  preferences edit them; do not write the file from a port.
- **Streamer mode** (`headers/private/shared/streamer_mode.h`, file
  `~/config/settings/Renga/streamer_mode`): one switch, off by default,
  with parts: notifications show only the application's name, notifications
  held until it ends, marked windows kept hidden. A streaming application
  may read it (for example to hide its own previews of chat) but should not
  turn it on by itself; `ScreenRecording --streamer-mode on|off` is there
  for a user's hotkey or script.

### Low-latency audio

For games, emulators and music programs (roadmap `F-31`; the Eglantine
port asked for it). The design is PipeWire's "quantum": the sound card
runs with the smallest period a running low-latency stream needs.

- **Per application, by the user:** Media preferences > Audio settings >
  Applications, "Low latency" next to the program's volume (remembered by
  signature, like volume and output). The card's period changes at once;
  the program's buffer length when it next starts playing.
- **From the program or its launcher:** `RENGA_AUDIO_LOW_LATENCY=1` in the
  environment switches it on for that program (and saves it, as the
  checkbox would).
- **What it changes:** the default output plays 256-frame periods (5.3 ms
  at 48 kHz) instead of its driver's default (1024 frames for
  `virtio_sound`, 2048 for `hda`); `BSoundPlayer` with the buffer size left
  open (`media_raw_audio_format::wildcard.buffer_size`) uses one such
  period. A program that sets `buffer_size` (SDL does) keeps its own;
  set it to 256 frames' worth for the lowest latency. Every callback has
  the buffer's length, for the whole connection.
- **Measured** in the QEMU harness from the callback to the card's
  playout as the Media Kit schedules it: about 50-55 ms normally, 16-19 ms
  in low-latency mode. Real hardware (hda, USB) is not measured yet.
- A sound card's page in the Media preferences has "Buffer size"
  (Automatic or 128 to 4096 frames); a fixed size wins over the requests.
- Streams routed to another device than the default output do not change
  that device's period.

Since: the commit that added `headers/private/media/LowLatencyAudio.h`.
Tests: `sound_latency_test.cpp` (renga-* images).

### Encoding and decoding

`BPrivate::MediaWriter` and `BPrivate::MediaReader`
(`headers/private/media/MediaCodec.h`, libmedia; roadmap `F-31` phase 4)
put `BMediaFile`, `BMediaTrack`, format negotiation and codec lookup
behind a few calls. Codecs and containers are named as the FFmpeg plug-in
names them (`MediaWriter::ListCodecs()` lists them):

    BPrivate::MediaWriter writer;
    writer.Open("/boot/home/clip.webm", "webm");
    int32 video, audio;
    writer.AddVideoTrack("vp9", 640, 480, 30, &video);
    writer.AddAudioTrack("opus", 48000, 2, &audio, true);  // float samples
    writer.Start();
    writer.WriteVideoFrame(video, bitmap->Bits(), bitmap->BytesPerRow());
    writer.WriteAudio(audio, samples, frames);
    writer.Finish();

    BPrivate::MediaReader reader;
    reader.Open("/boot/home/clip.webm");     // or an http(s) URL
    int32 track = reader.FindTrack(B_MEDIA_RAW_VIDEO);
    reader.ReadVideoFrame(track, bits, bytesPerRow, &time);  // B_RGB32
    reader.ReadAudio(reader.FindTrack(B_MEDIA_RAW_AUDIO), floats, max,
        &frames, &time);                     // interleaved float

- Tested, each decoded again and with a seek to 1 s: WebM with VP9 or VP8
  and Opus, Ogg Opus and Vorbis, Matroska with MPEG-4 and FLAC (16-bit
  and float input), MP4 with MPEG-4 and AAC, MP3, FLV with Sorenson Spark
  (`flv1`) and AAC; AV1, HEVC, H.264 and the rest decode as before (dav1d
  and FFmpeg's decoders). No H.264/HEVC/AV1 encoders in the build's FFmpeg
  6.1.5 (no libx264, libx265, libaom).
- Encoders get real-time settings (libvpx: realtime, no look-ahead), so
  they suit recorders and streams; they are not tuned for offline quality.
- Hardware encoders and decoders come behind the same API (see "Video
  acceleration" below); nothing changes for callers.

Since: the commit that added `headers/private/media/MediaCodec.h`; float
input for FLAC/Vorbis/AAC/MP3, MP4/MP3 files and audio seeking since
`96463230`.
Tests: `media_codec_test.cpp`, and Screenshot's WebM recording in
`screen_capture_test.cpp`.

### Streaming

The FFmpeg plug-in opens some URLs with FFmpeg's own protocols (roadmap
`F-31` phase 4, `src/add-ons/media/plugins/ffmpeg/FFmpegURLIO.h`):

- **Playing:** `BMediaFile(BUrl)`, `MediaReader::Open(url)`, MediaPlayer's
  "Open URL" and command line take HLS and DASH playlists over http(s)
  (`.m3u8`, `.mpd`), and `rtp://`, `udp://`, `srt://`, `rtmp://` sources.
  Plain http(s) files still go through the HTTP streamer. A live UDP/RTP
  source with several tracks does not work through `MediaReader` yet (the
  plug-in opens one connection per track).
- **Sending:** `MediaWriter::Open(url, container)` and
  `CaptureOptions::streamURL` write MPEG-TS to `udp://`, `rtp://` (RTP
  payload type 33) or `srt://`, and FLV to `rtmp://` (container `flv`,
  video `flv1` (Sorenson Spark), audio `aac`; since `96463230`, tested
  against FFmpeg's RTMP protocol in listen mode, not yet against real
  servers).
- Screenshot's recorder has "Stream to:" (MPEG-TS with MPEG-4 video and
  Opus audio) and `--stream <url>`.

- Plain http(s) files (the HTTP streamer) work without a network too:
  `BNetworkAddress` resolves numeric hosts at once since `9731ba84`. An MP4
  with its index at the end does not open over HTTP (the streamer reads
  front to back); serve "faststart" MP4s.
- WebPositive plays `<video>`/`<audio>` through the same path (HaikuWebKit
  uses `BMediaFile(BUrl)`), so pages get these codecs; its own sound
  output has gaps in HaikuWebKit 1.10.0 (roadmap `F-57`).

Since: the commit that added `FFmpegURLIO.h`. Tests:
`media_stream_test.cpp` (HLS from a local HTTP server, UDP and RTP to a
local socket, RTMP to an in-guest FFmpeg server, Screenshot streaming,
MediaPlayer), `media_html5_test.cpp` (HTTP files, WebPositive).

### Video acceleration

`headers/private/media/VideoAcceleration.h` (libmedia; roadmap `F-31`
phase 5, `446221a6`) is the interface hardware video back ends implement
for the Media Kit. It is shaped after VA-API (devices with profile and
entry-point capabilities, decoder and encoder contexts, NV12/P010
surfaces) so that GPU drivers map onto it, but it is **internal to the
Media Kit and not libva**:

- Ports get no `libva`; FFmpeg's `*_vaapi` encoders and VA-API hwaccels
  are not available to them, and a port's own VA-API code finds nothing.
  Use `MediaWriter`/`MediaReader` or `BMediaFile`: acceleration, when a
  back end exists, happens inside the FFmpeg plug-in.
- There is no GPU back end yet (NVDEC/NVENC and Mesa video come with the
  GPU stage). The only back end, "software", implements the interface with
  FFmpeg in software and is carried by harness images only.
- Choice: `~/config/settings/system/video_acceleration` (`backend <name>`
  or `backend off`), overridden by `RENGA_VIDEO_ACCELERATION`; by default
  only hardware back ends are used. `BMediaTrack::GetCodecInfo()` ends in
  "(accelerated: <name>)" when one is.

Tests: `media_hwvideo_test.cpp`.

### Mixer resampling and clock drift

Nothing to do in ports; for reference when measuring audio:

- Streams whose rate differs from the card's are converted with a
  windowed-sinc resampler by default (`99463e1f`; about -75 dB THD+N at
  1.1 kHz from 44.1 to 48 kHz, against -35 dB with the old linear
  interpolation). Equal rates are copied unchanged. The choice is in the
  Audio preferences (Output, advanced, "Resampling").
- A stream routed to a card other than the default output is resampled to
  that card's own clock (`0d10d162`), so two cards from separate crystals
  neither run dry nor build up delay. In QEMU the second virtio card runs
  0.5-0.8 % slow, so recordings of it show tones that much higher.

### User-level rw locks and signals

Since `c3afd0b7`, a thread waiting in `pthread_rwlock_rdlock()`/`_wrlock()`
(or in libroot's internal `rw_lock`, or `RWLockManager`) that is
interrupted by a signal, including an ignored SIGCHLD, keeps waiting and
gets the lock when it is handed over. Before, `rw_lock` could lose the
hand-over (the lock stayed held for ever; app_server hung this way) and
`pthread_rwlock` spun until it got the lock. No change for callers.
Tests: `user_locks_test.cpp`.

### Ctrl is the shortcut key

Renga uses the Windows/Linux convention: Ctrl+C copies, Ctrl+V pastes,
Alt+Tab switches windows. BeOS and Haiku use Alt. Nothing changed in the API:
Renga's default keymap puts `B_COMMAND_KEY` on the Ctrl keys and
`B_CONTROL_KEY` on the Alt keys, as Haiku's own "Windows/Linux mode" always
did. Users can switch back in Keymap preferences ("Shortcut key: Ctrl / Alt").

For ports:

- Use `B_COMMAND_KEY` for shortcuts (`AddShortcut()`, `BMenuItem`), as on
  Haiku. Do not map a toolkit's "Ctrl" to `B_CONTROL_KEY` for shortcuts:
  that is the Alt key in Renga's default and the Ctrl key in Haiku mode.
  Toolkits that translate Haiku's modifiers (SDL, Qt, GTK backends) should
  translate `B_COMMAND_KEY` to their "Ctrl"/"Primary" modifier.
- Do not decide by physical key codes (0x5c, 0x5d) which key is which; read
  the modifier bits, or `get_key_map()` if a port must show key names.
- Programs that need raw Ctrl+letter control characters (terminal emulators,
  editors running in one) get `B_COMMAND_KEY` for Ctrl in Renga's default.
  Terminal handles this (Ctrl+letter sends the control character,
  Ctrl+Shift+letter runs the shortcut); a port of another terminal should
  do the same when `left_command_key` is 0x5c, see
  `headers/private/shared/ShortcutKeyStyle.h`.

Since: the commit that added `headers/private/shared/ShortcutKeyStyle.h`.
Tests: `shortcut_keys_test.cpp`.

### SOCK_SEQPACKET UNIX sockets

`socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds)` and bound
`SOCK_SEQPACKET` listeners (`bind()`, `listen()`, `connect()`,
`accept()`) keep message boundaries and carry descriptors with
`SCM_RIGHTS` as on Linux; an IPC can drop its own framing. Fixed in F-58
(they affected `SOCK_DGRAM` UNIX sockets too):

- A message of 0 bytes is a message: `recv()` returns 0 for it, and it
  can carry descriptors. (It was not queued at all; the receiver blocked
  or got `EWOULDBLOCK`.) `poll()` reports it readable; `FIONREAD` then
  says 1. As on Linux, `recv()` returning 0 is also the end of the
  connection; tell them apart with `MSG_PEEK` or by not sending empty
  messages.
- A control buffer too small for the descriptors is not an error: the
  message is delivered with `MSG_CTRUNC` and **no** descriptors (they
  are closed; Linux delivers those that fit). Before, `recvmsg()` failed
  and the message was lost.
- A datagram queue holds at most 4096 messages.
- A message larger than the receiver's whole buffer (its `SO_RCVBUF`,
  at most 128 KiB; 64 KiB for `SOCK_DGRAM`) fails with `EMSGSIZE` at
  once, blocking or not, as on Linux; so does a sender waiting for room
  when the receiver shrinks its buffer below the message. Before, such a
  send waited forever (F-58 batch 2, O-19). A message that fits but has
  no room yet still waits (`EAGAIN` with `MSG_DONTWAIT`).

Since: `fcac2cd7`; `EMSGSIZE` in F-58 batch 2. Tests: `seqpacket_test.cpp` (every image).

### Passing descriptors to app_server; GPU presentation (for drivers)

For the GPU stage (F-47) and accelerant authors (Quasar's R-1); not
something ports call today.

- **`BPrivate::app_server_send_fd(int fd, int32* token)`**
  (`headers/private/app/ServerFdTransfer.h`, libbe) hands a descriptor to
  app_server over a local `SOCK_SEQPACKET` socket
  (`/boot/system/var/run/app_server/fd`) with `SCM_RIGHTS` and returns a
  token that app_server messages name it by. Only the sending team's
  ServerApp can take it, once; untaken ones are closed when the team goes
  or after 60 s. The caller keeps its own descriptor.
- **`<add-ons/graphics/GpuPresent.h>`** (public, installed with the
  development headers): the vendor-neutral accelerant table Quasar
  proposed, unchanged in its names and layout, plus `gpu_rect` and
  `B_GPU_PRESENT_VERSION` (1). Feature code `B_GPU_PRESENT_HOOKS`
  (0x52474100) for `get_accelerant_hook()`. **Provisional**: app_server
  does not call it yet, and it may change once the open points are
  settled on hardware; every change bumps the version, which the
  accelerant reports in the table.

Since: `744fa9b4`. Tests: `appserver_fd_test.cpp` (every image).

- **Version 2** (2026-12-19, `docs/design/gpu-stack.md` "Decisions as
  agreed"), add-only: sync object acquire and release points per flip
  (`B_GPU_PRESENT_SYNCOBJ`), release, discard (`B_GPU_FLIP_MAILBOX`),
  copy-complete and device-lost events, and `copy_buffer()`, the GPU copy
  into a linear `B_GPU_BUFFER_AREA` buffer that app_server composites. A
  version 1 accelerant keeps working: app_server reads version 2 fields
  and hooks only from a table of version 2 or higher.
- **`<add-ons/graphics/GpuSurface.h>`** (public, provisional): the client
  half, for Mesa's Renga WSI platform (decision 2): `gpu_surface_create()`
  for a `BView`, buffer import, present (present id, damage, sync object
  points, `wait_fd`) and an event descriptor (shown, discarded, released,
  resized, lost). The structures start with their size. In libbe.
  - **Step 3a (composited, any display):** buffers are `B_GPU_BUFFER_AREA`,
    linear `B_RGB32`/`B_RGBA32`, in a `B_CLONEABLE_AREA` of the caller's
    own team; app_server maps them read-only and draws the current one as
    the view's content (scaled to the view; damage honoured at 1:1), so the
    view should not draw itself. Each present gets `PRESENTED` (mode
    `COMPOSITED`, when its window update reached the screen) or
    `DISCARDED`, then `RELEASED`, with the release point signalled. Calls
    may come from any thread without the window's lock (not two at once on
    one surface). `B_GPU_BUFFER_FD` answers `B_NOT_SUPPORTED` until step
    3b. libbe waits for `wait_fd` and the acquire point before sending a
    present.
  - **Step 3b (scanout):** where the accelerant has `GpuPresent` v2
    (virtio-gpu so far), a surface whose view is the whole screen, with
    nothing over it, one output and no cursor drawn by app_server, is
    flipped without a copy: `PRESENTED` with mode `FLIPPED`, and
    `B_GPU_SURFACE_FLIP` in `gpu_surface_info::flags` while it can be. Any
    window over it, or the cursor shown, puts it back to composition at
    once. Hide the cursor in a full-screen program to get scanout.
  - **Step 3c (scanout per output):** with several outputs side by side,
    a surface whose view covers exactly one output (a window the size of
    that output, at its place in the screen) is flipped on that output
    alone; windows on the other outputs leave it so. An output that is a
    mirror, or is mirrored, is never flipped. `gpu_surface_info::output`
    is still the screen's ID.

Tests: `gpu_interfaces_test` (every image: version 1 offsets kept, C
compilation, surface creation), `gpu_surface_test` (every image: step 3a
end to end).

### GPU render nodes (for drivers, and Linux programs under Renguin)

GPU item step 2 (2026-12-19, `docs/design/gpu-stack.md` "Render nodes for Linux programs"):

- **Drivers** publish their render node as devfs `dri/renderD<128+N>` (FreeBSD drm-kmod's names), and
  forward the requests `is_syncobj_ioctl()` accepts to the syncobj module with one `syncobj_file` per open
  descriptor. NVIDIA's nodes keep Quasar's names: `nvidiactl`, `nvidia-modeset`, `graphics/nvidia<N>`.
- **Linux programs** under Renguin see the same `/dev/dri` paths, `/dev/nvidia<N>` for
  `/dev/graphics/nvidia<N>`, and Linux's device numbers in `stat()`: 226 and `128+N` for render nodes, 195
  for NVIDIA's (`nvidiactl` 255, `nvidia-modeset` 254). DRM requests (`'d'`) pass through unchanged only on
  a render node's descriptor, NVIDIA's (`'F'`) only on NVIDIA's; elsewhere they fail with `ENOTTY`.
- Kernel: `devfs_get_device_name()` and `devfs_get_fd_device_name()` (private `<fs/devfs.h>`) name a devfs
  character device by node or descriptor.
- Harness images carry `renga_drm_test`, a render node without a GPU at `/dev/dri/renderD191` (version,
  capabilities, sync objects).
- **`/sys`** (step 2b): `class/drm/renderD<N>`, `dev/char/226:<N>` and `bus/pci/devices/<slot>` lead to
  `devices/pci0000:00/<slot>/drm/renderD<N>` (`dev`, `uevent`, `device`, `subsystem`), and the PCI function
  has `vendor`, `device`, `subsystem_vendor`, `subsystem_device`, `revision`, `class` and `uevent`
  (`PCI_SLOT_NAME`, `PCI_ID`, `MODALIAS`), as `drmGetDevices2()` and Mesa's loader read them. Renguin finds
  the PCI function by the node's `DRM_IOCTL_GET_UNIQUE` bus id (`"pci:0000:01:00.0"`), which render nodes
  answer for that reason; a node without one is shown under `devices/virtual/drm`. PCI functions are listed
  flat under `pci0000:00`, without bridges.
- **Confined sandboxes** (step 2c; security model 6.2 "Devices"): a Linux program in a mount namespace
  of its own (bubblewrap, Flatpak, pressure-vessel) opens only `null`, `zero`, `full`, `random`,
  `urandom`, `tty`, `ptmx` and the ptys of its own devpts mount, plus the classes the Renguin Manager
  allows: gamepads (`input/event<N>`, `joystick/`), sound (`audio/`, `midi/`), render and NVIDIA nodes
  (on by default), video capture (off). Everything else is `EACCES`, decided by the node's devfs name.
  Settings: `sandbox_gamepad`, `sandbox_sound`, `sandbox_dri`, `sandbox_video` in the kernel's `renguin`
  settings, read at every exec. Other confined programs (seccomp, `no_new_privs`) are refused only
  memory, disks, network devices, uinput, keyboards and mice. Unconfined programs keep all of `/dev`.
  A program or ELF interpreter must be a regular file (`EACCES`).

Tests: `renguin.libc-drm`, `renguin.sandbox_dri_switch` (every image).

### GPU sync objects and sync_file (`/dev/syncobj`, for drivers)

Renga's `generic/syncobj/v1` kernel module implements Linux's DRM sync objects (`DRM_IOCTL_SYNCOBJ_*`: binary and timeline, handle/fd export, sync_file import and export, wait with `WAIT_ALL`, `WAIT_FOR_SUBMIT` and `WAIT_AVAILABLE`, reset, signal, query, transfer, `SYNCOBJ_EVENTFD`) and `sync_file` descriptors (`poll()`, `SYNC_IOC_MERGE`, `SYNC_IOC_FILE_INFO`), with Linux's layouts and ioctl numbers.

- Programs: `<drm/drm_syncobj.h>` and `<linux/sync_file.h>` (gnu compatibility headers). Open `/dev/syncobj`; handles belong to that descriptor. Time-outs are absolute `CLOCK_MONOTONIC` nanoseconds; a time-out fails with `ETIME`. `/dev/syncobj` also offers Linux's `sw_sync` CPU timeline (`SW_SYNC_IOC_CREATE_FENCE`, `SW_SYNC_IOC_INC`) for tests.
- GPU drivers: `<syncobj_module.h>`. A render node forwards the requests `is_syncobj_ioctl()` accepts to `ioctl()`, with one `syncobj_file` per open descriptor; `create_fence()`, `signal_fence()`, `find_fence()` and `replace_fence()` connect submissions to sync objects.
- Driver fences (2026-12-19, module `generic/syncobj/v2`, the v1 table plus two functions): `create_driver_fence()` makes a fence that keeps an owner and `syncobj_driver_data` (a GPU semaphore's address and value), and `get_driver_fence_data()` gives them back for a fence a client asks to wait on, looking through a timeline point once its earlier points have signalled. A driver then waits on the GPU, not a CPU thread (gpu-stack decision 4). Test: `syncobj.driver_fence`, through the test-only `RENGA_SYNCOBJ_IOC_DRIVER_DATA` request on `/dev/syncobj`, whose `sw_sync` fences are a test driver's.
- Linux programs under Renguin: the same requests pass through unchanged.

### Hardware cursor during drags (for drivers)

While something is dragged, app_server gives the accelerant the pointer and the drag
bitmap composited into one `B_RGBA32` image through the existing
`set_cursor_bitmap()` hook (hot spot moved accordingly), so the drag
follows the hardware pointer; the image is larger than a plain pointer
(up to the drag bitmap's size plus the cursor). An accelerant that
refuses the size returns an error, and only then does app_server draw
the cursor in software for that drag. Accelerants should accept large
ARGB images where the hardware allows (NVIDIA: up to 256x256).
Optional, add-only: `<add-ons/graphics/HardwareCursor.h>` defines the
feature code `B_GET_CURSOR_MAX_SIZE` (0x52474101) for
`get_accelerant_hook()`, `status_t get_cursor_max_size(color_space,
uint16* maxWidth, uint16* maxHeight)`; an accelerant that exports it
must accept every size up to the limit, and app_server then never
offers a larger image. The Input preferences' "Show dragged items with
the hardware pointer" turns the compositing off (software cursor
during drags).

Since: `aa1cd0da`. Tests: `hw_cursor_test.cpp` (every image, with a
stand-in hardware cursor in test images only).

### Development files and cross builds

Renga's `haiku_devel` package is built from Renga's tree, with all of
Renga's headers (the `gnu` directory's Linux APIs, `<sys/eventfd.h>` in
the default path, `<Gamepad.h>`, `<add-ons/graphics/GpuPresent.h>`,
`<add-ons/graphics/HardwareCursor.h>`, and the private capture and virtual
camera headers) and libraries. It `PROVIDES renga_devel = <version>`, and
the `haiku` system package `PROVIDES renga = <version>` (the system's
revision, e.g. `r1~beta6_hrev60381_251`). A recipe that needs Renga's APIs
declares `BUILD_REQUIRES="renga_devel"` and `REQUIRES="renga"`.

Renga images carry `haiku_devel`, gcc and binutils active, so porters can
build at once; the Installer's "Lean install" check box (command line:
`--lean yes`) leaves them out of an installed system. The Renga package
repository (Techniix/RengaPorts, priority 1; Haiku's and HaikuPorts'
repositories get 2 on Renga images) carries Renga's `haiku` and
`haiku_devel` builds, so `pkgman install haiku_devel` gets the development
files that match the running system.

IFUNCs (x86_64, since the R-8 fix): Renga's runtime_loader applies
`R_X86_64_IRELATIVE` relocations, after the image's segments have their
final protection and before any initializer, so programs and libraries
built with clang and lld (or other toolchains) that use
`__attribute__((ifunc))` or libraries with IFUNCs load. Haiku's GCC still
rejects the attribute. Such programs may carry `EI_OSABI` 3
(`ELFOSABI_GNU`); Renguin takes that byte as a Linux brand only for
programs without `PT_INTERP` and without `DT_NEEDED` (static Linux
programs), so they run natively. Cross-image references to IFUNC symbols
(an IFUNC exported by one library and called from another) are not
resolved through the resolver yet.

Which programs Renguin runs (batch 20, A-17): a program with a Linux
interpreter (`ld-linux*`, `ld-musl-*`); a program without shared
libraries that says it is Linux (`EI_OSABI` 3, or a GNU ABI note saying
Linux, as glibc's static programs have); and a fully static, unmarked
`ET_EXEC` program (no `PT_INTERP`, no `PT_DYNAMIC`, `EI_OSABI` 0), such as
a static musl or Go program, wherever it is started from, Terminal and
Tracker included. Haiku's own programs always have `PT_DYNAMIC`
(libroot.so), so they never match. An unmarked static-pie program has
`PT_DYNAMIC` and needs a brand (`EI_OSABI` 3, as FreeBSD's `brandelf -t
Linux` sets it).

Diagnosing Linux programs under Renguin (2026-11-19): faults of Linux
threads are logged with the faulting address, image or mapped file plus
offset, and up to 8 callers (syslog, "foreign ABI fault"). An opt-in
system call trace is set in `~/config/settings/kernel/drivers/renguin`:
`trace_errors "<pattern>"` (failing calls), `trace_all "<pattern>"`
(every call of the first matching process, with entry lines) or
`trace_process "<pattern>"` (clone/fork/execve/wait4 and descriptor
passing of every matching process). The pattern is matched against the
program's command line; a leading `^` anchors it. It is read at every
exec of a Linux program; delete the file to turn it off. With
`trace_buffer true` as well, the lines (with a millisecond time stamp) are
kept in memory and written to the syslog when the traced process ends, so
the trace does not slow the program down and hide races.

Locale for Linux programs (batch 3): the `linux` command sets `LANG`,
`LANGUAGE` and the formatting `LC_*` from the Locale preferences in Linux
form (`en_US.UTF-8`, `de_DE.UTF-8`; never `C.UTF-8`), and libroot accepts
`C.UTF-8`, `C.utf8` and `POSIX.UTF-8` (the POSIX rules with UTF-8).

Cross builds (HaikuPorter's cross mode, the cross-tools): build the sysroot
package from Renga's tree, `jam -q haiku_cross_devel_sysroot_x86_64.hpkg`
in `generated.x86_64` (it lands in
`objects/haiku/x86_64/packaging/packages/`), and point the cross build at
it like at upstream's (HaikuPorter: put it in the packages directory the
cross build uses, or extract it into the sysroot with `package extract -C
<sysroot>/boot/system`). It holds the same Renga headers and libraries as
`haiku_devel`.

Native builds without Renga hardware (relay M-28, Quasar's R-22): a port
that builds natively (meson or cmake run on Renga, `getarch`, its own
build-time tools) can build in a Renga VM under QEMU+KVM on the Linux host,
driven over SSH with `tools/renga/renga-buildvm` (the build VM of
`docs/claude/build-and-release.md`). Give each port its own VM directory
and port, so it never touches the RengaPorts build VM:

```sh
# a renga-raw image of ce/main with room for build dependencies
cd generated.x86_64 && jam -q -sHAIKU_IMAGE_SIZE=8000 @renga-raw && cd ..
export RENGA_BUILDVM_DIR=$HOME/<port>/buildvm/vm SSH_PORT=2223 MEMORY=8G CPUS=6
tools/renga/renga-buildvm prepare generated.x86_64/renga.image
tools/renga/renga-buildvm start     # a first boot boots twice (sshd)
tools/renga/renga-buildvm setup     # /Ports: 120 GB data volume, swap
tools/renga/renga-buildvm stop && tools/renga/renga-buildvm start
tools/renga/renga-buildvm ssh 'echo n | pkgman install meson ninja cmake'   # read the plan
```

The default 1.4 GB image has about 650 MB free, too little for LLVM and
Mesa's build tools; an 8 GB image leaves about 5 GB after them. Build in
`/Ports`, not on the system volume. Check `pkgman`'s plan before applying
it and refuse one that replaces the `haiku` package; HaikuPorts may
upgrade a few libraries beyond the image's (zstd, sqlite and xz_utils
did in December 2026), which matters only for a library a port links
against. A Mesa or NVK build needs, beyond the compilers in the image:
`meson ninja cmake make git pkgconfig flex bison glslang spirv_tools
spirv_tools_devel spirv_headers vulkan_headers libelf_devel cbindgen
bindgen wayland_protocols mako_python3.14 pyyaml_python3.14
packaging_python3.14 llvm21 llvm21_clang llvm21_openmp zlib_devel
zstd_devel libxml2_devel` (LLVM 21 matches the image's `llvm21_libs`;
LLVM's CMake files name `libomp`, zlib, zstd and libxml2). Copy the source
in with `tar | renga-buildvm ssh 'tar --no-same-owner -x'` (git refuses a
checkout owned by another user; the guest user is `baron`, uid 0) or clone
it in the guest. Open: a blobless partial clone (`--filter=blob:none`)
hangs in the guest's git once it fetches missing objects (seen with
llvm-project's sparse checkout); clone such trees on the host and copy
them in. Start long builds detached (`nohup ... </dev/null >log 2>&1 &`;
Haiku's sshd keeps the session open while they run, so cut the client
off) and fetch the results with `renga-buildvm get`. A Wayland client
built there must link Renga's `libwayland-client-renga` (see "Wayland
compositor" below): HaikuPorts' `wayland_devel`, needed for
`wayland-scanner`, also installs a `wayland-client.pc`, and meson's
`-Dpkg_config_path` replaces `PKG_CONFIG_PATH`, so put
`/boot/system/data/renga_wayland/pkgconfig` first in that option and check
the result with `readelf -d`. The VM is QEMU: build there, test what
needs no hardware, and report results as QEMU Tested.

Open: in the harness, gcc started as plain `gcc` (found along `PATH`,
even with `/boot/system/bin` first) does not find `cc1`; started by its
full path, `/boot/system/bin/gcc`, it does. Whether a Terminal's `gcc`
works is on the maintainer's hardware list; until then scripts can call it
by path.

### Gamepads (evdev, uinput, hidraw, BGamepad)

Roadmap F-42. Every game controller is a Linux evdev device,
`/dev/input/event<N>`, with Linux button and axis codes, so SDL's Linux
joystick back end, Chromium's gamepad code and libevdev work with little or
no change. Headers: `<linux/input.h>`, `<linux/input-event-codes.h>`,
`<linux/uinput.h>`, `<linux/hidraw.h>`, `<linux/ioctl.h>` in the `gnu`
header directory; nothing to link.

- **Drivers.** `xinput` (Xbox 360 wired and wireless, Xbox One/Series GIP,
  and third-party pads speaking those protocols, such as the 8BitDo
  Ultimate 2C in X-input mode) uses xpad's names, codes and quirks;
  `usb_hid` maps HID joysticks and gamepads the way Linux's hid-input does.
  SDL builds the same GUID from them as on Linux, so the SDL mapping
  database's Linux entries apply.
- **evdev.** `EVIOCGVERSION`, `EVIOCGID`, `EVIOCGNAME`/`PHYS`/`UNIQ`,
  `EVIOCGPROP`, `EVIOCGBIT`, `EVIOCGKEY`, `EVIOCGABS`, `EVIOCGRAB`,
  `EVIOCSFF`/`EVIOCRMFF`/`EVIOCGEFFECTS`; `read()` gives whole packets,
  `SYN_DROPPED` when a reader falls behind (512 events), `poll()`/`epoll`
  work; an unplugged pad answers `ENODEV`. Force feedback is memoryless:
  `FF_RUMBLE` (and `FF_PERIODIC`/`FF_CONSTANT` played as rumble), replay
  length and delay, `FF_GAIN`. Not supported: `EVIOCSABS`, `EVIOCREVOKE`,
  `EVIOCGMASK`/`EVIOCSMASK`, key remapping ioctls.
- **Renga additions** (read-only for programs): `EVIOC_RENGA_GPLAYER` (the
  pad's player number, 1-8, shown on its LEDs), `EVIOC_RENGA_GBATTERY`
  (`struct renga_input_battery`). The Gamepads preferences set the player
  number with `EVIOC_RENGA_SPLAYER`.
- **Hot-plug.** Nodes appear and disappear in `/dev/input`: `inotify`
  (SDL without udev) and node monitoring both see them; `BGamepad`'s
  `StartWatching()` sends `B_GAMEPAD_ADDED`/`B_GAMEPAD_REMOVED`. There is
  no udev and no sysfs: build SDL with its inotify/scan fallback.
- **uinput.** `/dev/input/uinput` (not `/dev/uinput`) makes virtual
  devices (`UI_SET_*BIT`, `UI_DEV_SETUP`, `UI_ABS_SETUP`, the old
  `uinput_user_dev` write, `UI_DEV_CREATE`/`DESTROY`, `UI_GET_SYSNAME`
  gives `input<N>` for `event<N>`). Force feedback uploads are answered by
  the system: the program reads `EV_FF` play/stop events and can ask for
  the combined strength with `UI_RENGA_GET_RUMBLE`; `UI_BEGIN_FF_UPLOAD`
  requests never come. A device goes away when its program closes the
  node.
- **hidraw.** `/dev/hidraw<N>` for game controllers only (never keyboards,
  mice or tablets), while "Raw controller access" is on in the Gamepads
  preferences (default on; it applies to pads connected after a change).
  `read()` returns one report (report ID first when numbered), `write()`
  sends an output report (first byte the report ID, 0 if none);
  `HIDIOCGRDESCSIZE`, `HIDIOCGRDESC`, `HIDIOCGRAWINFO`, `HIDIOCGRAWNAME`,
  `HIDIOCGRAWPHYS`, `HIDIOCGRAWUNIQ`, `HIDIOCS/GFEATURE`,
  `HIDIOCS/GINPUT`, `HIDIOCS/GOUTPUT`; `poll()` works. Enumerate by
  scanning `/dev` for `hidraw<N>` (there is no libudev or sysfs);
  `HIDIOCGRAWPHYS` reads `usb-<device>/input<interface>` like on Linux.
- **SDL3** (2026-11-14): Renga's `libsdl3` (RengaPorts, 3.4.16-104, soname
  `libSDL3.so.0`, part of the renga-* images) replaces HaikuPorts' and
  uses SDL's Linux evdev back end (inotify hot-plug) and HIDAPI on hidraw
  (Switch Pro Controller gyro and rumble, DualSense), so
  `SDL_GetGamepads()` lists the pads with database mappings. Game ports:
  depend on the system SDL3 (`REQUIRES` `lib:libSDL3` or
  `libsdl3 >= 3.4.0`) and do not bundle a copy; a bundled or static SDL
  has only the BJoystick back end and sees no gamepads. The BJoystick back
  end is still inside, off unless `SDL_JOYSTICK_HAIKU=1`. SDL2 programs
  still use HaikuPorts' libsdl2 (BJoystick); sdl2-compat over SDL3 is not
  in Renga yet. (RengaPorts builds of packages HaikuPorts also has keep
  the version and use revisions from 100 up, so `pkgman update` replaces
  an installed HaikuPorts build; see the RengaPorts README.)
- `<linux/joystick.h>` (2026-11-14) has the classic `js` API's
  definitions so Linux code that supports both compiles; Renga has no
  `/dev/input/js*` nodes.
- **Gamepads as keyboard and mouse** (batch 11, the Gamepads preferences'
  Mapping tab, off by default): the `<input>gamepad_keys` input_server
  add-on reads the pads' evdev nodes without grabbing them and sends key
  and pointer events (marked `be:gamepad_mapping` in key messages). A
  game that reads the pad directly still sees it; while mapping is on it
  also gets the mapped keys, so players switch it off (or use a profile
  per application) for such games. Guide and start held 3 s switch it off.
- **BJoystick** keeps working: XInput pads also get
  `/dev/joystick/gamepad/<N>`; HID pads keep their `joystick/usb` node.
- **BGamepad** (`<Gamepad.h>`, libdevice): the standard layout (SDL's
  button and axis names), SDL-format mappings from the shipped community
  database (`/boot/system/data/gamepad/gamecontrollerdb.txt`), the user's
  file (`~/config/settings/Gamepads/mappings`) and `AddMapping()`; rumble,
  player number, battery, hot-plug messages. Pads not in the database that
  report the standard Linux gamepad codes get a default mapping.
- **C++ callers**: Haiku's C++ `ioctl()` takes a pointer as its third
  argument, so integer arguments (`UI_SET_EVBIT`, `EVIOCGRAB`,
  `EVIOCRMFF`) need a cast: `ioctl(fd, EVIOCGRAB, (void*)(addr_t)1)`. C
  code compiles unchanged.

### Wayland compositor (socket)

Renga runs a Wayland compositor, `/boot/system/servers/wayland_compositor`
(roadmap F-43 phase C), started by launch_daemon in the desktop session.
It is HaiWay (X547's Wayland server over the Haiku API, the code behind
HaikuPorts' `wayland_server`) run as one process with a real Wayland socket
on libwayland's own Unix socket transport, so any Wayland client can
connect: Linux programs under Renguin with their own libwayland-client,
and native programs linked against a socket-transport libwayland-client.

- Socket: `$XDG_RUNTIME_DIR/wayland-0`. `SetupEnvironment` sets
  `XDG_RUNTIME_DIR=/boot/system/var/run/user/<uid>`, the user's own
  directory, mode 0700 (until fix/xdg-runtime-private it was
  `/tmp/xdg-runtime`, in the shared `/tmp`); `WAYLAND_DISPLAY` is not set
  (libwayland's default is `wayland-0`). Linux programs get the same path
  from the `linux` command. A port should take the directory from
  `XDG_RUNTIME_DIR`, never a fixed path.
- Globals: `wl_compositor`, `wl_subcompositor`, `wl_shm` (ARGB8888,
  XRGB8888; the pool's descriptor, a memfd for example, is mapped into an
  area and shown through a `BBitmap` without a copy), `wp_viewporter`,
  `wl_output`, `wl_seat`, `wl_data_device_manager` (version 3),
  `zwp_text_input_manager_v3` (Haiku input methods), `xdg_wm_base`,
  `xdg_activation_v1`, `org_kde_kwin_server_decoration_manager` (see
  below), and since
  the 2026-11-14 batch (core protocol XML from Wayland 1.24, the others
  from wayland-protocols 1.45):
  - `zwp_linux_dmabuf_v1` version 4 (2026-11-20): buffers whose descriptor
    the compositor can map (memfds today, CPU-mappable GPU buffers once
    Quasar's import exists), ARGB8888/XRGB8888, one plane, modifiers
    LINEAR and INVALID; version 4 feedback with a format table and an
    8-byte `main_device` of 0 (no DRM device yet).
  - `wp_linux_drm_syncobj_manager_v1` version 1 (2026-11-20): timelines are
    DRM syncobj descriptors (`/dev/syncobj`, see "GPU sync objects"); a
    commit waits for its acquire point without blocking the compositor,
    release points are signalled once the buffer is off screen.
    linux-dmabuf buffers only (`unsupported_buffer` for `wl_shm`).
  - `zxdg_decoration_manager_v1` version 1: a toplevel with a decoration
    object gets server-side mode (Renga's frame) by default and after
    `unset_mode`; `set_mode(client_side)` is answered with server-side
    while Renguin's switch "server_frames" is on (default; Renguin
    Manager) and honoured when it is off. The switch applies to
    xdg-decoration only. The compositor advertises version 1 although
    the 1.49 XML describes version 2. A second decoration object for
    one toplevel is `already_constructed`, posted on the manager.
  - `org_kde_kwin_server_decoration_manager` version 1, the interface GTK 3
    uses, from Renga's own MIT description
    (`src/libs/wayland/protocols/renga-server-decoration.xml`, decision
    A-10; KDE's LGPL file was removed under A-9): `default_mode` Server;
    a decoration object puts the surface in Server mode; `request_mode`
    Server, Client or None is applied and answered with `mode` (Client
    and None: no frame); unknown values are ignored. The
    "server_frames" switch affects xdg-decoration only: here the
    client's request is followed, because GTK 3 asks for Client for
    header bar windows, which it draws itself. On a toplevel with both
    protocols xdg-decoration decides, and `mode` reports its result.
  - Without an object of either protocol a toplevel has no frame and
    draws its own.
  - `wl_output` version 4, **one per screen** (name `RENGA-<n>`), with
    `zxdg_output_manager_v1` version 3 (logical position and size).
    Screens are checked every 2 s: added and removed screens add and
    remove globals, a changed mode is sent to bound outputs.
    `wl_surface.enter` is sent when a window is shown.
  - `xdg_wm_base` version 6: `configure_bounds` (the usable area of the
    window's screen without Deskbar, minus Renga's frame when the window
    has one) before each configure, `wm_capabilities` (maximize,
    fullscreen, minimize; `set_minimized` works).
  - `wl_fixes` version 2 (`destroy_registry`; `ack_global_remove`: a
    removed global, such as a wl_output whose screen went away, stays
    bindable until every client with wl_fixes v2 acknowledged it; clients
    without it get a 2 s grace; a bad acknowledgement is
    `invalid_ack_remove`).
  - `wl_seat` version 10: `wl_pointer` 9 (`axis_value120` replaces
    `axis_discrete` from version 8, `axis_relative_direction`),
    `wl_keyboard` 10: Haiku's own key repeat arrives as the key state
    `repeated`, with `repeat_info` rate 0; older keyboards get Haiku's
    repeat rate and delay and no repeated presses. A NULL cursor surface
    hides the pointer.
  - `wp_fractional_scale_manager_v1`: `preferred_scale` is Renga's UI
    scale, the system font size / 12 (120 = 1.0, at least 1.0).
  - `zwp_idle_inhibit_manager_v1`: while an inhibitor exists the screen
    saver does not start (ScreenSaver preferences, "Programs may keep the
    screensaver from starting", on by default). Unlike Linux compositors,
    visibility of the surface is not checked.
  - `zwp_primary_selection_device_manager_v1`: between Wayland clients
    only (Haiku has no primary selection).
  - `zwp_pointer_constraints_v1` and `zwp_relative_pointer_manager_v1`:
    lock and confine while the window is active (deactivating the window
    always releases it; persistent locks come back), relative motion
    with every motion; the region argument is ignored (whole surface).
  - `wp_cursor_shape_manager_v1`: shapes map to Haiku's system cursors.
  - `xdg_toplevel_icon_manager_v1`: accepted; icons are not shown yet.
- Every `xdg_toplevel` is a native window; popups are native windows too.
- Clipboard: a client's selection goes to the system clipboard in the
  mapped formats, which are read when it is set: `text/plain;charset=utf-8`
  (as `text/plain`), `text/html`, `image/png` (also as a bitmap for Haiku
  programs), `text/uri-list` (as `refs` too). Other Wayland clients are
  offered every type the source offers, and read it from the source
  directly (lazily, as on Linux) while it owns the selection. System
  clipboard changes reach every client as a new offer with
  `text/plain;charset=utf-8`, `text/plain`, `text/uri-list` for refs, and
  `image/png` for bitmaps. The source is no longer cancelled by its own
  clipboard commit.
- Drag and drop (X547's implementation, `8ede02e`): from Wayland clients
  to Haiku programs (Tracker gets files through `text/uri-list` and
  `B_COPY_TARGET`) and from Haiku programs into Wayland clients.
- Native ports: HaikuPorts' `wayland` package is X547's in-process build;
  ports linked against it keep working as before and do not use this
  compositor.
- **Package `renga_wayland`** (since the 2026-11-14 batch, in every x86_64
  image): Renga's socket-transport libwayland for ports.
  - Libraries: `lib/libwayland-client-renga.so.0` and
    `lib/libwayland-server-renga.so.0` (version 1.21.90, X547's fork built
    with the socket transport). Their own names, so the package installs
    next to HaikuPorts' `wayland`; a process must load one or the other,
    never both (the symbols are the same). The core protocol is Wayland
    1.24's, with `wl_fixes` at version 2 from upstream Wayland's later
    release (`wl_fixes_ack_global_remove()`,
    `WL_FIXES_ACK_GLOBAL_REMOVE_SINCE_VERSION`; libwayland-server adds
    `wl_global_get_name()`).
  - Updates: the package also comes from the Renga repository, and it
    requires only `renga`, so `pkgman update renga_wayland` brings a newer
    build to an installed system without a system update.
  - Headers: `develop/headers/renga_wayland/` (`wayland-client.h`,
    `wayland-client-core.h`, `wayland-client-protocol.h`, the server
    counterparts, `wayland-util.h`, `wayland-version.h`). Compile with
    `-DWL_RENGA_SOCKETS` (the `.pc` files add it): it selects the socket
    declarations in `wayland-server-core.h`.
  - pkg-config: `wayland-client-renga` and `wayland-server-renga`; and,
    under the usual names `wayland-client` / `wayland-server`, in
    `/boot/system/data/renga_wayland/pkgconfig`: put that directory first
    in `PKG_CONFIG_PATH` to build a port that asks for `wayland-client`
    against Renga's library without other changes.
  - Protocol code: generate it with any `wayland-scanner` (HaikuPorts'
    `wayland_scanner`, or a port's own); generated code does not depend on
    the transport. The core protocol XML is in
    `/boot/system/data/renga_wayland/protocols/wayland.xml`.
    `wayland-protocols` XML files are not in the package.
  - Not included: `libwayland-cursor`, `libwayland-egl` (GPU stage).
  - `devel:libwayland_client_renga`, `devel:libwayland_server_renga` and
    `lib:` provides, for recipes.
- The switch: Screen preferences, "Show Wayland programs" (or `Screen
  --wayland on|off`); setting `~/config/settings/Renga/wayland`.
- Not yet: GPU-backed buffers (`linux-dmabuf` v4 and `linux-drm-syncobj`
  are offered since 2026-11-20, see above; drivers come with the GPU
  stage); a Deskbar
  entry per Wayland program (the windows belong to the compositor, a
  background application; toplevel icons are kept for it); per-screen
  scale factors (Haiku has one).
- x86_64 only (the build replaces libffi with a direct x86-64 call).

### X11 programs (Xwayland)

Batch 18 (R12, R12b): X11 programs run on Xwayland, X.Org's X server as a
Wayland client, from RengaPorts' `xwayland` package. The Wayland compositor
starts it on demand, ends with it, and is its window manager.

- **On by default** (since R12b). Screen preferences, "Run X11 programs",
  or `Screen --xwayland on|off`, writes `xwayland true` or `xwayland false`
  in `~/config/settings/Renga/wayland` (only a choice the user made is
  written); it takes effect at the next login (the compositor reads it
  when it starts).
- **Socket:** `$XDG_RUNTIME_DIR/X0`, mode 0600, display 0. One server per
  user. No `/tmp/.X11-unix` socket, no abstract name, no TCP.
- **Environment:** unless the switch is off, `SetupEnvironment` (native
  programs) and the `linux` command (Linux programs) set
  `DISPLAY=$XDG_RUNTIME_DIR/X0` (the socket-path form, which libxcb 1.17
  takes) and `XAUTHORITY=$XDG_RUNTIME_DIR/Xauthority`. A port must take
  `DISPLAY` as it comes; it is not of the form `:0`.
- **Authorisation:** a FamilyWild MIT-MAGIC-COOKIE-1 entry for display 0 in
  `$XAUTHORITY`, new at every compositor start and kept across
  Xwayland's restarts (so a client that read it just before Xwayland's
  idle exit still gets in). A client without it is refused.
- **Start:** the compositor listens; the first connection starts
  `Xwayland :0 -rootless -terminate 10 -listenfd <fd> -auth <file>
  -nolisten tcp` with its own Wayland connection (`WAYLAND_SOCKET`). It ends
  10 s after its last client. At most 3 starts a minute; beyond that,
  connections are refused until the oldest of the three is a minute old (a
  system log line).
- **The server:** Xwayland 24.1.15, vendor "Renga". MIT-SHM on (Renga's
  System V shared memory); no GLX, glamor, DRI3 or XDMCP. Keymaps from
  HaikuPorts' `xkeyboard_config`, compiled into the runtime directory.
- **Native X11 ports:** HaikuPorts' xlibe (`lib:libX11` over the Haiku API)
  stays as it is; a port that wants the real X server links HaikuPorts'
  libxcb and uses `DISPLAY`. Moving ports off xlibe is out of scope.
- **Window manager** (R12b; wlroots' XWM ported into the compositor,
  `src/servers/wayland/xwm`): every X window is redirected (Composite) and
  paired with its Wayland surface through `xwayland_shell_v1` (only
  Xwayland may bind it) or `WL_SURFACE_ID`.
  - Normal windows get Renga's frame with their `_NET_WM_NAME` (or
    `WM_NAME`) as title; moving or resizing the Renga window configures
    the X window, so X root coordinates are screen coordinates.
  - Undecorated windows (Motif hints; docks, splash screens, menus by
    window type) get no frame. Override-redirect windows (menus, tooltips)
    are placed where the client says, kept on the screen, float only over
    the compositor's own windows (hidden while a native program is active),
    and never take the focus (X keeps the keyboard with their parent).
    Size hints are clamped to 32767.
  - `WM_TRANSIENT_FOR` windows float above their parent; modal ones block
    it. The close button sends `WM_DELETE_WINDOW`. Activating a Renga
    window focuses and raises its X window. `_NET_WM_STATE` fullscreen,
    maximised and hidden (minimised) are done with the Renga window.
- **Clipboard:** X `CLIPBOARD` and the Haiku clipboard, text only
  (`UTF8_STRING`, `TEXT`, `text/plain`), and only for the client of the
  focused X window (judged by the window it names, so not a boundary
  between X clients; see the security model): when it takes `CLIPBOARD`
  (the user copied), its text
  goes to the Haiku clipboard (at most 16 MiB; a larger transfer is
  cancelled); the Haiku clipboard is offered to X and read only when that
  client pastes. Unfinished pastes: at most 4 per client and 16 in all,
  each ended after 10 s. `PRIMARY` and X drag and drop are not bridged.
- **HiDPI:** X pixels are logical pixels, as for Wayland clients: Renga's
  display scale for Xwayland's client (the Renguin display scale, or the
  font size when that follows it) enlarges X windows; positions and sizes
  are scaled both ways.
- **Not yet:** Flatpak's `--socket=x11` (Flatpak reads only `:N`
  displays; R12c), X cursors from X clients (Renga's cursor shows), GLX.

### Sound for Linux programs (Pulse protocol)

Roadmap R10 part 1 (batch 19, relay M-21). **Experimental, not yet tested
(tests in batch 20).** `pulse_server`, a system server started at login
(`data/launch/user_pulse_server`), speaks the PulseAudio native protocol on
`unix:$XDG_RUNTIME_DIR/pulse/native`
(`/boot/system/var/run/user/<uid>/pulse/native`). The `linux` command sets
`PULSE_SERVER` to it for every Linux program (also those Deskbar, the
Renguin Manager and Flatpak start, which go through `linux`), and writes
`autospawn = no` into the Linux root's
`/etc/pulse/client.conf.d/50-renga.conf` where libpulse is installed.

- **What it does:** playback only, through the Media Kit (one sound
  player per stream; the system mixer converts the rate). One sink,
  `renga` (the system mixer's default output); no sources: recording
  (`CREATE_RECORD_STREAM`) is refused with `PA_ERR_ACCESS` until Renga's
  permission prompt. Formats s16le, s24le, s24-32le, s32le, float32le and
  u8, 1-8 channels. No shared memory or memfd: audio comes inline in the
  socket. Commands outside the subset in `docs/design/linux-audio.md` are
  answered with `PA_ERR_NOTSUPPORTED` at once.
- **Volume:** `pa_context_set_sink_input_volume()` and `_mute()` set the
  stream's own volume (applied by the server), on top of the
  per-application volume the user sets in Media preferences.
- **Switch:** `linux_audio` in `~/config/settings/Renguin/settings` (the
  Renguin Manager's "Sound for Linux programs"), on by default. Off, the
  server is not started at login and refuses new connections; libpulse
  then fails at once ("Connection refused") and the program plays
  nothing, as when the server is missing or crashed.
- **Ports:** a native port of a libpulse program can use the same server
  with `PULSE_SERVER=unix:$XDG_RUNTIME_DIR/pulse/native`; the Media Kit
  remains the native interface.

### D-Bus session bus

Roadmap F-43 phase D (batch 3). `session_bus`, a system server started at
login (`data/launch/user_session_bus`), is a D-Bus message bus on
`unix:path=$XDG_RUNTIME_DIR/bus` (`/boot/system/var/run/user/<uid>/bus`;
`/tmp/xdg-runtime/bus` before fix/xdg-runtime-private);
`DBUS_SESSION_BUS_ADDRESS` is set for
native programs (SetupEnvironment) and Linux programs (the `linux`
command).

- The bus: EXTERNAL authentication (peer credentials), Unix descriptor
  passing, the `org.freedesktop.DBus` methods (Hello, RequestName and the
  other name calls, AddMatch/RemoveMatch with type, sender, interface,
  member, path, path_namespace, destination and arg0, the connection
  credential calls), NameOwnerChanged, routing of calls, replies and
  signals. No activation (`.service` files).
- Services inside it (a client may take a name over with RequestName's
  replace flag):
  - `org.freedesktop.Notifications`: native notifications; a click is
    ActionInvoked "default"; markup is shown as text.
  - `org.freedesktop.UPower`: ACPI batteries, `DisplayDevice`,
    `OnBattery`.
  - `org.freedesktop.portal.Desktop`: Settings
    (`org.freedesktop.appearance`: color-scheme, accent-color, contrast)
    and OpenURI. No FileChooser, Screenshot or ScreenCast yet.
  - `org.freedesktop.secrets`: the Secret Service on Haiku's key store
    (keyring "Secret Service"), one always-unlocked collection `login`
    (alias `default`), "plain" sessions only.
- Switches: Notifications preferences, "Desktop services for Linux and
  ported programs (D-Bus)" and "Show their notifications"
  (`~/config/settings/Renga/dbus`).
- No libdbus is shipped: ports link HaikuPorts' `dbus` or their own
  client code.

### Drivers in non-packaged

A copy of a system driver in `/boot/system/non-packaged/add-ons/kernel`
(or the user's `~/config/non-packaged/add-ons/kernel`) that is **older**
than the system's copy no longer replaces it: the system copy loads and
the kernel log says so (`devfs: "<path>" is older than the system's
copy "<path>"; using the system's ...`). A newer copy, or a driver the system does not have, loads as
before, so testing a driver build in non-packaged still works; remove
stale copies when a driver moves into the system package (the in-tree
`mt7921e`). A panic inside a driver's hooks names the driver and hook in
the crash report (`driver: <path> (<hook>)`) and in System logs.
Since: `975c0eff`.

### Drivers that can be chosen (driver choice)

Renga lets the user pick which driver runs a device: the default, or
another installed driver (Control Panel, "Devices and drivers"; the
`drivers` command; `docs/user/drivers.md`). The kernel decides when a
driver reserves a PCI device, from the user's policy file. A driver joins
in up to four steps:

1. **Declare itself.** Export a `driver_choice_info` named
   `driver_choice` (`headers/private/kernel/driver_choice_info.h`):

   ```c
   #include <driver_choice_info.h>

   driver_choice_info driver_choice = {
       DRIVER_CHOICE_INFO_VERSION,
       "linuxkpi",     /* "native", "linuxkpi" or "ported" */
       "0.5",          /* the driver's own version */
       false           /* true: an alternative, claims nothing unless chosen */
   };
   ```

   A driver without it is native, has the system's version and is a
   default. Declare `alternative = true` for a second driver for hardware
   that already has a default, so that it stays off until a user chooses
   it. Glue macros for FreeBSD and OpenBSD drivers are planned; until then
   declare it directly (as `mt7921e`'s `glue.c` does).
2. **Reserve the device first.** A legacy PCI driver calls
   `pci->reserve_device()` for a device before touching it and gives up
   the device when that fails (`B_NOT_ALLOWED`: another driver is chosen,
   the device is switched off, or it is not this driver's to take).
   New-style (device manager) drivers need nothing here. USB drivers
   need nothing either: the USB stack asks before it offers a device
   (`device_added`), with the interface the driver matched through and
   the port path (`usb 08e6 4433 [interface <n>] at 3.5` in the policy).
   A USB driver registered without support descriptors takes every
   device and is outside driver choice.
3. **Ship a manifest** whose `name` is the binary's name: LinuxKPI
   drivers in `data/system/data/linuxkpi/drivers/`, others in
   `data/system/data/drivers/`. Besides `device` lines (what it supports)
   it may set `kind`, `note` (one line shown when choosing) and
   `test_status`. Manifests are for people and tools; the kernel never
   reads them.
4. **Publish under the class directory** the manifest names (`publish
   net/<name>`), so a switch can find and re-probe it.

A switch unloads the old driver and probes the new one: release the
device completely when unloaded. A driver that panics twice within seven
days while running a device is switched off for that device.
Since: batch 20 (`batch/20-driver-choice`).

## Planned (do not work around these yet)

If a port needs one of these, note it rather than writing a Haiku-specific
workaround: they are on the roadmap and a workaround would have to be
removed again.

- `TFD_TIMER_CANCEL_ON_SET`.
- VA-API for ports (a Haiku `libva` with drivers, so FFmpeg's `*_vaapi`
  codecs and Chromium's VA-API code work): with the GPU stage (roadmap
  `F-31` phase 5, `F-35`). Until then build ports without VA-API and use
  software codecs or the Media Kit.
- A cubeb back end for the Media Kit: in RengaPorts (`media-libs/cubeb`,
  output only), not yet built or tried; until it is published, use SDL's
  or `BSoundPlayer` directly.
- Releasing memory inside a memfd: `fallocate(fd, FALLOC_FL_PUNCH_HOLE |
  FALLOC_FL_KEEP_SIZE, ...)` and `madvise(MADV_REMOVE)` (roadmap `F-48`
  part a). Until then keep the `memset` fallback.
- Huge pages for user mappings: `madvise(MADV_HUGEPAGE)` and transparent
  huge pages (`F-48` part b). Until then leave the call out; nothing to
  emulate.
- `futex()` (`FUTEX_WAIT`, `FUTEX_WAKE`, private and shared) in libgnu
  (`F-49`). Until then keep the condition-variable or semaphore fallback.
  libstdc++'s `std::atomic::wait` and Mesa's waits benefit only after their
  RengaPorts builds are updated.
- Game mode: a library compatible with Feral's gamemode client API
  (`gamemode_client.h`, `gamemode_request_start()`/`_end()`/
  `gamemode_query_status()`), backed by a native Renga service and switched
  in the Control Panel (`F-50`). Keep the existing gamemode calls of Linux
  code paths; they will work unchanged once the library ships.
- Linux/POSIX API batch 2 (roadmap `F-52`): `close_range()`,
  `copy_file_range()`,
  `renameat2()` (`RENAME_NOREPLACE`, `RENAME_EXCHANGE`), `statx()`,
  `O_TMPFILE`, `openat2()` with `RESOLVE_*`, the common `prctl()` subset,
  abstract Unix socket names, `SCM_CREDENTIALS`/`SO_PASSCRED`,
  `SO_REUSEPORT`, complete POSIX AIO, and possibly a Linux-style xattr API
  over BFS attributes. Until then keep the existing fallbacks.
- Zero-copy GPU presentation and a Haiku Vulkan surface that takes a
  `BWindow`/`BView` (`F-47`, needs the NVIDIA driver work): keep the
  current VideoStreamsWsi presentation until then.
- Linux driver support through LinuxKPI, and Linux binary compatibility
  through Renguin: both build on the APIs above.

## For assistants working on ports

When helping port software to Haiku and the target is Renga:

1. Read this file from `ce/main` first; it is the source of truth for what
   exists. For the porting workflow (Haiku or Renga port, native
   integration, building, testing, packaging), read the briefing in
   RengaPorts:
   [docs/PORTING-TO-RENGA.md](https://github.com/Techniix/RengaPorts/blob/main/docs/PORTING-TO-RENGA.md).
2. Prefer the native API listed here over Haiku-specific fallbacks in the
   upstream project, and remove `__HAIKU__` special cases that only exist
   because the API was missing.
3. For anything under "Planned", leave a short note in the port instead of
   a workaround.
4. Remember the packaging caveat: Renga builds go to RengaPorts.
