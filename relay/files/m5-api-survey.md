# M-5 survey: Linux/BSD system APIs that ports patch out or emulate on Haiku (2026-11-29)

## Sources and method

**Sources:**
- HaikuPorts `f7b9f68`: 1,774 patch files across 3,949 recipes.
- Chromium-HaikuOS `2ced844`: `docs/haikuify-report.md` and `patches/haiku/`.
- OBS-Studio_HaikuOS architecture notes.
- RengaPorts patches (mesa, libsdl2, libsdl3, ffmpeg, haikuwebkit).
- Quasar's mesa-nvk patches.
- Wine's patchset.

**How a count was made:** a count is the number of distinct codebases where the API is used within 12 lines of a Haiku guard, or where a Haiku-native replacement was added. Exclusions and grouping:
- The Gecko family (firefox, floorp, iceweasel, librewolf, tor-browser, waterfox, icedove) counts as one codebase.
- gcc, llvm, swift, nim and yaml_cpp are left out, because their patches port the whole toolchain or OS layer.
- The classification is a heuristic, spot-checked by hand.

**The counts understate real use.** Most ports fall back silently, through configure checks or `#ifdef __linux__`. That is why pidfd, statx, mremap and robust mutexes show 0.

**Overlap with the roadmap:** F-49 (futex) and F-52 (pidfd, close_range, copy_file_range, renameat2, statx, openat2, prctl and others) already cover part of this. Their calls now go into F-69's ranking.

## Ranked list

"Emu" means a shim was added; "out" means the feature is lost.

| # | API | Codebases | Out or emu | Renga ports affected | Renga today | Build on (licence) | Overlap with Renguin |
|---|---|---|---|---|---|---|---|
| 1 | Own executable path, `readlink("/proc/self/exe")` | ~30 shims via `B_APP_IMAGE`, plus 4 via /proc | emu | OBS, Wine, Chromium | `/proc` opens only; no readlink | Renguin `procfs.cpp` (MIT); FreeBSD linprocfs and pseudofs as model (BSD-2) | R3b: one procfs |
| 2 | `gettid()`, `syscall(SYS_gettid)`, `<sys/syscall.h>` | ~24, plus 9 | emu | Chromium/V8, Wine | none | `find_thread`; SYS_* names from musl (MIT) | none |
| 3 | `sysinfo()`, `get_nprocs()`, `/proc/meminfo`, `/proc/cpuinfo` | ~20, plus 8 | emu | OBS, Wine | none | Renguin `sysinfo.cpp` (MIT); musl (MIT) | `/proc` part with R3b |
| 4 | `/proc/<pid>/{stat,status,statm,cmdline,task}`, process lists | ~10, plus ~7 | emu | Chromium, OBS | `/proc/self/maps` only | Renguin `procfs.cpp`; FreeBSD linprocfs | R3b, R4 |
| 5 | Listing `/proc/self/fd` | Gecko and Chromium | out | Chromium | cannot be listed | Renguin `procfs.cpp` | R3b |
| 6 | `sysctl` subset (hw.ncpu, hw.physmem, kern.proc.pathname, kern.boottime, KERN_PROC_PID) | ~15 | mixed | Chromium (3 sites) | none | FreeBSD sysctl names (BSD-3) in libbsd | none |
| 7 | `statfs`/`fstatfs`, `getmntent`/`getmntinfo`, `/proc/mounts` | ~12 | out | Wine | none | musl (MIT); FreeBSD `getmntinfo.c` (BSD-3); Renguin `fsops.cpp` | R3a |
| 8 | `prctl` subset (NAME, PDEATHSIG, DUMPABLE, VMA_ANON_NAME, NO_NEW_PRIVS) | 8, plus ~11 | out / emu | Chromium, Gecko | none (`pthread_setname_np` exists) | Haiku `rename_thread` and area names | R1 |
| 9 | `CLOCK_BOOTTIME`, `CLOCK_MONOTONIC_RAW`, `CLOCK_*_COARSE` | 4, plus Quasar | out | Quasar (Vulkan WSI), Chromium | none | libroot aliases | none |
| 10 | pidfd (`pidfd_open`, `pidfd_send_signal`, `waitid(P_PIDFD)`, `pidfd_getfd`) | 0 (silent fallbacks: GLib, CPython, Rust std) | out | Chromium | none | FreeBSD procdesc as model (BSD-2); Haiku `wait_for_objects` | R4 |
| 11 | Native `futex()`, robust mutexes | 3, plus Mesa | out / emu | Mesa, Wine, Eglantine | Renguin only | Renguin `futex.cpp` (MIT); musl (MIT) | R16 |
| 12 | mmap flags (`MAP_FIXED_NOREPLACE`, `MAP_POPULATE`, `MAP_STACK`, `MAP_NORESERVE`), named mappings | 2, plus Gecko, plus ~8 | emu | Chromium, Gecko | `MAP_NORESERVE` only | Haiku VM's own flags | Renguin `mem.cpp` |
| 13 | `SIOCGIFHWADDR`, `SIOCGIFMTU`, `SIOCGIFFLAGS` (Linux forms) | 5 | out | Wine | none | musl `ifreq` (MIT); Renguin `net.cpp` | reuse only |
| 14 | `IP_RECVERR`/`MSG_ERRQUEUE`, `IP_FREEBIND` | ~11 | out | Chromium, OBS | partly (QUIC set) | none suitable; Haiku's stack | none |
| 15 | `<sys/sysmacros.h>`, `<byteswap.h>`, `<pthread_np.h>`, `<error.h>` | 18 / 6 / 4 / 1 | emu | Chromium | none | musl (MIT); FreeBSD `pthread_np.h` (BSD-2) | none |
| 16 | `RLIMIT_NPROC`/`MEMLOCK`/`RTPRIO`, `RUSAGE_THREAD` | ~4, plus Chromium | out | Chromium | `RLIMIT_AS` only | Haiku resource code | Renguin `prlimit` |
| 17 | `syncfs`, `sync_file_range` | 9 | out | – | `fdatasync` only | trivial | none |
| 18 | `statx` | 0 (silent: Qt 6, Rust std, coreutils) | out | – | Renguin only | Renguin `fsops.cpp` | shared |
| 19 | `openat2`, `renameat2`, `O_TMPFILE`, `O_PATH` | 0-1 | out | Flatpak/bwrap (Renguin) | Renguin `renameat2` | FreeBSD `O_RESOLVE_BENEATH` as model (BSD-2) | R3a |
| 20 | `process_vm_readv`/`writev` | 0 (gdb, crashpad fall back) | out | – | none | Haiku debugger nub; FreeBSD `PT_IO` (BSD-2) | R7 |
| 21 | `mremap(MREMAP_MAYMOVE)` | 0 | out | jemalloc, mimalloc | Renguin can only shrink | NetBSD `uvm_mremap.c` as model (BSD-2) | R20 |

## Long tail

**Not ranked:**
- **sendfile, splice, tee:** 3 ports.
- **SCHED_IDLE/BATCH:** 7 ports.
- **OSS soundcard:** 5 ports, including Wine.
- **Small libc gaps:** wordexp, utmpx, shadow, POSIX AIO.
- **Wine-native gaps:** GS base, mcontext CS/FS/EFLAGS, SIGIO. These overlap Renguin's `arch_prctl` and R13.
- **Belong to other items:** DRM/GBM is the GPU item; udev and `/sys` are R8.

**Stale patches:** these APIs already exist in Haiku, so the patches for them could simply go:
- malloc_trim and mallinfo;
- getifaddrs;
- accept4, pipe2, dup3 and SOCK_CLOEXEC;
- flock;
- posix_fadvise;
- SO_REUSEPORT;
- FIONREAD;
- clock_nanosleep.

## Patches Renga's existing APIs already make unnecessary

About 60 patches in total.

| Renga API | Ports whose patch it makes unnecessary |
|---|---|
| SysV shm | 14 |
| backtrace | 14 |
| ucontext | 9 |
| CPU affinity | 7 |
| TCP keepalive | 6 |
| inotify | 4 |
| getrandom | ~5 |
| epoll, timerfd, eventfd and memfd | ~5 (the `epoll_shim` recipe becomes unnecessary) |
| getauxval | 2 |

Chromium-HaikuOS still carries stubs for nine things Renga now provides: epoll, eventfd, inotify, getauxval, backtrace, getdents, POLLRDHUP, QUIC `sendmsg` and TCP keepalive. Removing these patches is a RengaPorts and partner-note pass, behind Renga feature checks.
