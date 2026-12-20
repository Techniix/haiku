# Renguin: Linux system call coverage

What the renguin personality (`src/add-ons/kernel/personalities/renguin`)
does with each x86-64 Linux system call, as of 2026-11-21 (batch 10;
counts and `chroot` corrected 2026-11-28; `seccomp` added 2026-11-29; `unshare` and `setns` added
2026-11-29, batch 17 R2; `pivot_root` added 2026-12-03, R3b; the pidfd calls added 2026-12-04,
R4; `sethostname`, `setdomainname` 2026-12-04, R4 PR B). The numbers and names are
those of `abi/linux_syscall_names.h` (FreeBSD's `syscalls.master`,
350 named entries, up to `map_shadow_stack`); the table comes from the dispatch in
`syscall.cpp`. Roadmap F-27 keeps the plan; the harness's `renguin` suite
tests what is listed as implemented (3rdparty/ce/README.md).

- **Implemented** (277): handled, mostly on Haiku's own calls with Linux
  structures, flags and errno values translated; event and memory
  descriptors (epoll, eventfd, timerfd, signalfd, inotify, memfd with
  seals) are Renga's own implementations (`fds.cpp`); sockets are Haiku's
  network stack (`net.cpp`), with a read-only NETLINK_ROUTE. Batch 10:
  POSIX timers on Haiku's user timers (`timers.cpp`), System V shared
  memory, semaphores and message queues on Haiku's XSI IPC (`ipc.cpp`,
  shared with native programs), extended attributes on Haiku's file
  attributes (`xattr.cpp`). Batch 19 (R19): POSIX message queues on Renga's
  native ones (`mqueue.cpp`), and the calls listed at the end of the
  section.
- **Stubbed** (7): accepted without effect, or refused with a fixed error
  that Linux programs handle (in brackets).
- **Refused on purpose** (66, batch 19, R19): the errno a Linux kernel gives
  an unprivileged program, or one built without the feature; no syslog
  line. Listed below with their errno.
- **Missing** (0): since R19 every one of the 350 calls has a case in
  `syscall.cpp`'s dispatch (counted from the source); a number outside the
  table is still -ENOSYS, logged once per program in the syslog
  ("unimplemented Linux syscall").

As of 2026-12-14 (batch 19, R19; recounted from the dispatch: the table
above had fallen behind R4-R16, which implemented `ptrace`,
`process_vm_readv`/`writev` and `futex_waitv` without moving them here).

## Implemented

`0 read`, `1 write`, `2 open`, `3 close`, `4 stat`, `5 fstat`, `6 lstat`
`7 poll`, `8 lseek`, `9 mmap`, `10 mprotect`, `11 munmap`, `12 brk`
`13 rt_sigaction`, `14 rt_sigprocmask`, `15 rt_sigreturn`, `16 ioctl`
`17 pread64`, `18 pwrite64`, `19 readv`, `20 writev`, `21 access`
`22 pipe`, `23 select`, `24 sched_yield`, `25 mremap`, `26 msync`
`27 mincore` (all pages of a mapping reported resident; batch 11), `28 madvise`, `32 dup`, `33 dup2`, `34 pause`, `35 nanosleep`
`36 getitimer`, `37 alarm`, `38 setitimer`, `39 getpid`, `40 sendfile`
`41 socket`, `42 connect`, `43 accept`, `44 sendto`, `45 recvfrom`
`46 sendmsg`, `47 recvmsg`, `48 shutdown`, `49 bind`, `50 listen`
`51 getsockname`, `52 getpeername`, `53 socketpair`, `54 setsockopt`
`55 getsockopt`, `56 clone` (R2: `CLONE_NEWUSER`), `57 fork`, `58 vfork`, `59 execve`, `60 exit`
`61 wait4`, `62 kill`, `63 uname`, `72 fcntl`, `73 flock`, `74 fsync`
`75 fdatasync`, `76 truncate`, `77 ftruncate`, `79 getcwd`, `80 chdir`
`81 fchdir`, `82 rename`, `83 mkdir`, `84 rmdir`, `85 creat`, `86 link`
`87 unlink`, `88 symlink`, `89 readlink`, `90 chmod`, `91 fchmod`
`92 chown`, `93 fchown`, `94 lchown`, `95 umask`, `96 gettimeofday`
`97 getrlimit`, `98 getrusage`, `99 sysinfo`, `100 times`, `102 getuid`
`104 getgid`, `105 setuid`, `106 setgid`, `107 geteuid`, `108 getegid`
`109 setpgid`, `110 getppid`, `111 getpgrp`, `112 setsid`, `113 setreuid`
`114 setregid`, `115 getgroups`, `116 setgroups`, `117 setresuid`
`118 getresuid`, `119 setresgid`, `120 getresgid`, `121 getpgid`
`122 setfsuid`, `123 setfsgid`, `124 getsid`, `125 capget` and `126 capset`
(batch 16: none for a normal user, all for root; R2: inside a user namespace
the sets are kept as Linux keeps them), `127 rt_sigpending`
`128 rt_sigtimedwait`, `129 rt_sigqueueinfo`, `130 rt_sigsuspend`
`131 sigaltstack`, `132 utime`, `133 mknod`, `135 personality`
`137 statfs`, `138 fstatfs`, `140 getpriority`, `141 setpriority`
`142 sched_setparam`, `143 sched_getparam`, `144 sched_setscheduler`
`145 sched_getscheduler`, `146 sched_get_priority_max`
`147 sched_get_priority_min`, `148 sched_rr_get_interval`, `157 prctl`
(batch 17: `PR_SET/GET_NO_NEW_PRIVS`, `PR_SET/GET_SECCOMP`; R2: `PR_CAPBSET_READ/DROP`,
`PR_GET/SET_SECUREBITS`)
`158 arch_prctl`, `160 setrlimit`, `162 sync`, `186 gettid`
`187 readahead`, `200 tkill`, `201 time`, `202 futex`
`203 sched_setaffinity`, `204 sched_getaffinity`, `213 epoll_create`
`217 getdents64`, `218 set_tid_address`, `221 fadvise64`
`228 clock_gettime`, `229 clock_getres`, `230 clock_nanosleep`
`231 exit_group`, `232 epoll_wait`, `233 epoll_ctl`, `234 tgkill`
`235 utimes`, `253 inotify_init`, `254 inotify_add_watch`
`255 inotify_rm_watch`, `257 openat`, `258 mkdirat`, `259 mknodat`
`260 fchownat`, `261 futimesat`, `262 newfstatat`, `263 unlinkat`
`264 renameat`, `265 linkat`, `266 symlinkat`, `267 readlinkat`
`268 fchmodat`, `269 faccessat`, `270 pselect6`, `271 ppoll`
`272 unshare` (R2: `CLONE_NEWUSER`; R3a: `CLONE_NEWNS`; the other kinds `EINVAL` until R4)
`273 set_robust_list`, `274 get_robust_list`, `277 sync_file_range`
`280 utimensat`, `281 epoll_pwait`, `282 signalfd`, `283 timerfd_create`
`284 eventfd`, `285 fallocate`, `286 timerfd_settime`
`287 timerfd_gettime`, `288 accept4`, `289 signalfd4`, `290 eventfd2`
`291 epoll_create1`, `292 dup3`, `293 pipe2`, `294 inotify_init1`
`295 preadv`, `296 pwritev`, `297 rt_tgsigqueueinfo`, `299 recvmmsg`
`302 prlimit64`, `306 syncfs`, `307 sendmmsg`, `308 setns` (R2: user
namespaces; R3a: mount namespaces), `309 getcpu`
`316 renameat2`, `317 seccomp` (batch 17: strict mode R1a,
filter mode R1b, `TSYNC` R1c), `318 getrandom`, `319 memfd_create`, `324 membarrier`
`327 preadv2`
`247 waitid`, `328 pwritev2`, `332 statx`, `435 clone3` (R2: `CLONE_NEWUSER`),
`436 close_range`, `439 faccessat2`
`441 epoll_pwait2`, `452 fchmodat2`
`29 shmget`, `30 shmat`, `31 shmctl`, `64 semget`, `65 semop`
`66 semctl`, `67 shmdt`, `68 msgget`, `69 msgsnd`, `70 msgrcv`
`71 msgctl`, `220 semtimedop`, `222 timer_create`, `223 timer_settime`
`224 timer_gettime`, `225 timer_getoverrun`, `226 timer_delete`
`188 setxattr`, `189 lsetxattr`, `190 fsetxattr`, `191 getxattr`
`192 lgetxattr`, `193 fgetxattr`, `194 listxattr`, `195 llistxattr`
`196 flistxattr`, `197 removexattr`, `198 lremovexattr`
`199 fremovexattr`
`161 chroot` (batch 14: a per-team root, kept on fork and exec; no
privilege check in the first user namespace, see `docs/design/flatpak-and-steam-under-renguin.md`;
R3b: inside a user namespace `CAP_SYS_CHROOT`, inside a mount namespace a root position by vnode)
`165 mount`, `166 umount2`, `437 openat2` (R3a: binds and bind remounts inside a mount namespace,
see below; `openat2()` with every `RESOLVE_*` flag but `RESOLVE_CACHED`, which is `EAGAIN`;
R3b: `tmpfs`, `proc`, `devpts`, `mqueue`, `MS_MOVE`)
`155 pivot_root` (R3b: inside a mount namespace)
`303 name_to_handle_at` (`EOPNOTSUPP`), `304 open_by_handle_at` (`EPERM`; R3a)
`424 pidfd_send_signal`, `434 pidfd_open`, `438 pidfd_getfd` (R4, on the kernel's pidfd object
shared with native programs; also `waitid(P_PIDFD)` and `CLONE_PIDFD`); `unshare`, `clone` and
`setns` with `CLONE_NEWPID` (R4: PID namespaces, security model sections 4.4 and 4.5)
`170 sethostname`, `171 setdomainname` (R4 PR B: the caller's UTS namespace; `EPERM` in the
first); `unshare`, `clone` and `setns` with `CLONE_NEWUTS`, `CLONE_NEWIPC`, `CLONE_NEWNET`,
`CLONE_NEWCGROUP` (R4 PR B)

Batch 19 (R19) and calls implemented earlier but listed only now:
`101 ptrace`, `310 process_vm_readv`, `311 process_vm_writev` (R7, `ptrace.cpp`), `449 futex_waitv`
(R16), `78 getdents` (struct linux_dirent, from getdents64's records), `240 mq_open`,
`241 mq_unlink`, `242 mq_timedsend`, `243 mq_timedreceive`, `244 mq_notify` (no `SIGEV_THREAD`:
glibc's netlink cookie), `245 mq_getsetattr` (`mqueue.cpp`), `322 execveat` (no `AT_EMPTY_PATH`
with an empty path: ENOSYS, Haiku cannot exec a descriptor), `314 sched_setattr`,
`315 sched_getattr` (SCHED_OTHER with nice; real-time and deadline EPERM), `275 splice`,
`278 vmsplice` (by copying, `fsops.cpp`), `159 adjtimex`, `305 clock_adjtime` (read-only:
an unsynchronised clock; changes EPERM), `251 ioprio_set`, `252 ioprio_get` (best effort 4;
real time EPERM), `329 pkey_mprotect` (key -1 only, as on a CPU without protection keys;
`coverage.cpp`)

## Stubbed

`149 mlock (0)`, `150 munlock (0)`, `151 mlockall (0)`
`152 munlockall (0)`, `325 mlock2 (0)`
`326 copy_file_range (ENOSYS)`, `334 rseq (ENOSYS)`

## Refused on purpose

EPERM (privileged operations on the machine; Renguin never grants them):
`175 init_module`, `313 finit_module`, `176 delete_module`, `246 kexec_load`,
`320 kexec_file_load`, `167 swapon`, `168 swapoff`, `169 reboot`, `172 iopl`, `173 ioperm`,
`163 acct`, `153 vhangup`, `164 settimeofday`, `227 clock_settime`; `103 syslog` (except
SYSLOG_ACTION_CLOSE and OPEN, which succeed: Linux's dmesg_restrict)

ENOSYS (Linux built without the feature; their users fall back): Linux AIO `206 io_setup`,
`207 io_destroy`, `208 io_getevents`, `209 io_submit`, `210 io_cancel`, `333 io_pgetevents`;
`425 io_uring_setup`, `426 io_uring_enter`, `427 io_uring_register`; kernel keys `248 add_key`,
`249 request_key`, `250 keyctl`; `321 bpf`, `298 perf_event_open`, `300 fanotify_init`,
`301 fanotify_mark`, `323 userfaultfd`; NUMA `237 mbind`, `238 set_mempolicy`,
`239 get_mempolicy`, `256 migrate_pages`, `279 move_pages`, `450 set_mempolicy_home_node`; the
mount API `428 open_tree`, `429 move_mount`, `430 fsopen`, `431 fsconfig`, `432 fsmount`,
`433 fspick`, `442 mount_setattr` (util-linux falls back to `mount`); Landlock `444`, `445`,
`446`; `447 memfd_secret`, `179 quotactl`, `443 quotactl_fd`, `453 map_shadow_stack`,
`451 cachestat`, `312 kcmp`, `440 process_madvise`, `448 process_mrelease`; removed or
obsolete `156 sysctl`, `139 sysfs`, `136 ustat`, `212 lookup_dcookie`, `216 remap_file_pages`;
`154 modify_ldt` on x86-64 (CONFIG_MODIFY_LDT_SYSCALL=n; i386's is implemented, R13b);
`276 tee` between two pipes (Haiku's pipes cannot be read without consuming; EINVAL otherwise)

Others: `330 pkey_alloc` ENOSPC and `331 pkey_free` EINVAL (no protection keys);
`219 restart_syscall` EINTR (Renguin restarts interrupted calls in the kernel, so there is never
a restart block to continue)

The measure (R19): `renguin_ltp.subset` runs a pinned subset of LTP's system call tests (379
programs, the first two of each implemented call; 3rdparty/ce/README.md): 205 pass, 72 fail and
101 are skipped (TCONF) as of 2026-12-14; the failures and LTP's reasons are in
`3rdparty/ce/tests/renguin/root/ltp-known-failures.txt`, the next work list. Candidates to move from
"refused" to "implemented" when a program needs them: `io_uring` (only with F-52), `userfaultfd` (CRIU,
some JITs), `kcmp` (systemd, CRIU), `tee` (pipe peeking in Haiku's FIFOs).

## Beyond system calls

- **User namespaces** (batch 17, R2, `userns.cpp`; security model sections 4.1 and 4.2):
  `unshare(CLONE_NEWUSER)`, `clone()`/`clone3()` with it, `setns()` through
  `/proc/<pid>/ns/user`; `/proc/<pid>/uid_map`, `gid_map` and `setgroups` with Linux's write rules
  (one write, the opener's credentials, 340 lines, the unprivileged single line, `setgroups`
  "deny"); IDs through the maps everywhere they cross (getuid & co., stat, `/proc` status,
  `SO_PEERCRED`, `SCM_CREDENTIALS`, `si_uid`, chown and setuid & co., which refuse unmapped IDs);
  capabilities inside kept as Linux keeps them and recomputed at exec, with the bounding set and
  the secure bits; set-uid bits ignored under `no_new_privs` and for an owner unmapped in the
  namespace. Haiku's own IDs never change by it: a team's power over Haiku is its host IDs'.
  Labelled: the other `/proc/<pid>/ns/*` kinds and `setns()` for them (R3, R4);
  `unshare(CLONE_FS)` and `CLONE_FILES` from a multi-threaded process (`EINVAL`: Haiku's teams
  share them); the map and `setgroups` files are snapshots, like every open `/proc` file an
  open file description of Renguin's own with no name, which carries the opener's handle (a
  reader opened before a write sees the map from before it); `unshare(CLONE_SYSVSEM)` is
  `EINVAL`; another process's capabilities read as none from or into a namespace;
  `/proc/<pid>/ns/user` of another process is checked as the same user or `CAP_SYS_PTRACE`
  until R7.

- **Mount namespaces** (batch 17, R3a, `mountns.cpp`; security model section 4.3):
  `unshare(CLONE_NEWNS)`, `clone()`/`clone3()` with it, `setns()` through `/proc/<pid>/ns/mnt`,
  with `CAP_SYS_ADMIN` in the caller's user namespace. A team in a namespace has a mount table of
  its own: binds (`MS_BIND`, `MS_REC`) and bind remounts (`ro`, `nosuid`, `nodev`, `noexec`, the
  atime flags), private propagation, `umount2()`; locked mounts as Linux locks them;
  `/proc/<pid>/mountinfo`, `mounts`, `statfs()`/`fstatfs()` flags, `statx()`'s mount ID and
  `getmntent()` from it. Every path inside one is walked by vnode against the table: no
  fall-through to Haiku's tree (`/dev`, `/tmp` and `/boot/system/...` link targets only through
  the table), absolute links and `..` stay inside, exec, `#!` interpreters, `AF_UNIX` path names,
  inotify and `openat2()` take the same walk. A read-only bind refuses every write route with
  `EROFS`. The new namespace starts with the first table's view: the Linux root with Haiku's
  `/boot`, `/dev` and `/proc` in it. R3b (`mountfs.cpp`): new `tmpfs` (`size=`, `mode=`; a
  ramfs volume no path reaches, freed with its last mount and open file), `proc` (under
  `mount_too_revealing()`; also binds of `/proc` and of `/proc` directories, and mounts on
  `/proc` paths), `devpts` (a new instance per mount: its own pty numbers from 0 over Haiku's
  ptys, `TIOCGPTN` answers them) and `mqueue` (empty: no message queues yet); `pivot_root()`
  (the root's lock moves to the new root; bubblewrap's `pivot_root(".", ".")` and
  `umount2(".", MNT_DETACH)`), `MS_MOVE`, `chroot()` inside a namespace (`CAP_SYS_CHROOT` in the
  user namespace; a root position by vnode), `mprotect()` adding `PROT_EXEC` to a mapping of a
  `noexec` file `EACCES`. Labelled: `MS_SHARED` and `MS_UNBINDABLE` are `EINVAL`; `mount()` and
  `pivot_root()` in the first table are `EPERM`; `..` from a descriptor under no mount of the
  table stays there (its flags are the first table's, as on Linux); a tmpfs counts names,
  attributes and link targets against `size=` (Linux: `nr_inodes`); a remount of a tmpfs's own
  options is `EPERM`; the device allowlist of section 6.2 comes with R5.
- **Hard links on BFS are copies** (batch 11, switch `hardlink_copy` in the
  renguin driver settings and the Renguin Manager, on): BFS has no hard
  links, so `link()`/`linkat()` there copy the file (contents, mode, owner,
  times, BFS attributes) instead of failing. The names are separate files
  afterwards: a change through one is not seen through the other and
  `st_nlink` stays 1. Enough for packages (tzdata's aliased zones, `apk`),
  `ln` and git's object copies; not for programs that use link counts.
  Logged once per program in the kernel log.
- **IPv4-mapped IPv6** (batch 11): an unbound AF_INET6 socket used with
  `::ffff:a.b.c.d` is replaced in place by an AF_INET socket and reports
  mapped addresses (net.cpp); a socket bound to `[::]` stays IPv6-only.

- **ioctl**: terminal requests (TCGETS/TCSETS*, TCGETS2/TCSETS*2 (glibc 2.42+; BOTHER speeds that are fixed rates), TIOCGWINSZ/SWINSZ,
  TIOC[GS]PGRP, TIOCGSID, TIOCSCTTY, TIOCNOTTY), pseudo-terminals
  (TIOCGPTN, TIOCSPTLCK, TIOCGPTPEER on Haiku's pty driver: `/dev/ptmx`
  is the master, `/dev/pts/<n>` names Haiku's `/dev/tt/<l><h>` slave and
  `/proc/self/fd` shows it so, which openpty(), forkpty(), ttyname() and
  terminal emulators need), FIONREAD, FIONBIO, FIOCLEX/FIONCLEX;
  socket requests SIOCGIFNAME, SIOCGIFCONF, SIOCGIFFLAGS, SIOCGIFADDR,
  SIOCGIFDSTADDR, SIOCGIFBRDADDR, SIOCGIFNETMASK, SIOCGIFMETRIC,
  SIOCGIFMTU, SIOCGIFHWADDR, SIOCGIFINDEX, SIOCGIFTXQLEN, SIOCATMARK.
  Batch 10: evdev ('E'), uinput ('U') and hidraw ('H') requests go to
  Renga's gamepad core unchanged (it speaks Linux's numbers and layouts);
  `/dev/uinput` is `/dev/input/uinput`. Anything else: ENOTTY. Not yet:
  DRM, V4L2.
- **fcntl**: F_DUPFD(_CLOEXEC), F_GETFD/SETFD, F_GETFL/SETFL, F_GETLK/
  SETLK/SETLKW and the F_OFD_* variants (as process locks), F_ADD_SEALS/
  F_GET_SEALS, F_GETPIPE_SZ/SETPIPE_SZ (64 KiB reported), F_SETOWN/
  F_GETOWN/F_SETSIG/F_GETSIG (accepted, no SIGIO).
- **Sockets**: AF_UNIX (path names, and since batch 10 abstract names:
  Renga's stack keeps any name after a null byte as an abstract name,
  `UnixAddress.h`, shared with native programs; Haiku's 5-hex-digit
  internal names are the autobind form, as on Linux), AF_INET, AF_INET6
  (no IPv4-mapped addresses yet: a server listening on [::] does not see
  IPv4 clients, as on Linux with IPV6_V6ONLY; needs dual-stack lookups in
  Haiku's TCP and UDP modules), AF_NETLINK with NETLINK_ROUTE (RTM_GETLINK,
  RTM_GETADDR, RTM_GETROUTE dumps and single requests; empty neighbour and
  rule dumps; changes refused with EPERM; no multicast notifications);
  AF_PACKET is refused. SCM_RIGHTS works in both directions and with
  native programs; SCM_CREDENTIALS and SO_PASSCRED are accepted and
  ignored. SO_RCVTIMEO/SO_SNDTIMEO expiry is EAGAIN, as on Linux. Socket
  options: SOL_SOCKET, IPPROTO_IP, IPPROTO_IPV6 and IPPROTO_TCP by table,
  performance hints accepted, others ENOPROTOOPT; TCP_INFO is not mapped
  yet. Interfaces are named "lo" and "eth0", "eth1", ... (Haiku's link
  layer does not tell Wi-Fi from Ethernet); indexes are Haiku's.
  connect() on a UDP socket with no route to the peer fails with
  ENETUNREACH, as on Linux (musl's getaddrinfo() orders addresses by this
  probe, so an unroutable IPv6 address no longer comes first); a TCP
  socket whose connect() failed at once polls writable (stack change in
  TCPEndpoint::Connect, Linux semantics).
- **fallocate**: mode 0 and FALLOC_FL_KEEP_SIZE. On file systems without
  preallocation (memfds live on one) mode 0 grows the file with ftruncate,
  seals applying; KEEP_SIZE is accepted (space is reserved on write); hole
  punching and zero ranges are EOPNOTSUPP.
- **Files**: absolute paths are looked up in the Linux root
  (`/boot/system/non-packaged/compat/linux`) first, then in Haiku's tree,
  following links through both (path.cpp); `/proc` is generated
  (procfs.cpp); `/dev` is Haiku's. On BFS, which stores no access time,
  st_atime is the modification time (as on a Linux volume mounted with
  noatime) instead of "now"; access times set with utimensat() are kept
  only on volumes that store them. Extended attributes (batch 10): the
  user.* namespace is the file's Haiku attributes, byte for byte (new
  ones are B_RAW_TYPE, BEOS:TYPE and the other MIME-string names keep
  their type); other namespaces are EOPNOTSUPP; switch "xattrs false".
- **The `linux` command** (`src/bin/linux`, 2026-11-14): starts the Linux
  root's login shell, or runs one command, with a clean Linux environment
  (Linux PATH, HOME, TERM, LANG, XDG_RUNTIME_DIR, WAYLAND_DISPLAY); the
  shell's prompt starts with a coloured `[linux]` (`/etc/profile.d/renga.sh`)
  and Terminal's title is "Linux (Renguin)". `linux --setup` installs Alpine's
  minirootfs (pinned SHA-256) when there is no root. Deskbar's "Linux
  shell" (`src/apps/linuxshell`) opens Terminal with it.
- **vDSO** (batch 10, `vdso/`, `vdso.cpp`): `__vdso_clock_gettime`
  (realtime, monotonic and their coarse/raw/boottime forms),
  `__vdso_gettimeofday`, `__vdso_time` and `__vdso_getcpu` (RDPID or
  RDTSCP's TSC_AUX) without entering the kernel, from the commpage's
  real_time_data; AT_SYSINFO_EHDR; "[vdso]" in /proc/self/maps; switch
  "vdso false". clock_gettime() as a system call now has nanoseconds too.
- **Futexes** (batch 10): shared futexes (no FUTEX_PRIVATE_FLAG) in shared
  memory (MAP_SHARED, memfd, System V segments) are keyed by the memory,
  so processes can wait and wake each other.
- **Scheduling** (batch 10): setpriority()/getpriority() nice values on
  the thread's Haiku priority (positive nice lower, negative nice at most
  B_DISPLAY_PRIORITY).

## i386 (batch 18, R13b)

i386 programs (`ELFCLASS32`, `EM_386`; static, and since PR 5 dynamic ones through `ld-linux.so.2`)
call through `int $0x80`, directly or through the i386 vDSO's `__kernel_vsyscall` (`AT_SYSINFO`);
`SYSENTER` and 32-bit `SYSCALL` stay refused (security model section 7). Numbers are FreeBSD's linux32 `syscalls.master`.
seccomp sees them as `AUDIT_ARCH_I386` with the i386 number; ptrace's `PTRACE_GET_SYSCALL_INFO` too.
Every other i386 number is `-ENOSYS` until its layout is translated (R13b PR 3: structures and signal
frames; PR 4: `set_thread_area`, `modify_ldt`; PR 5: dynamic programs).

- **Implemented** (23, PR 2): `1 exit`, `3 read`, `4 write`, `5 open`, `6 close`, `20 getpid`,
  `33 access`, `45 brk`, `54 ioctl`, `91 munmap`, `122 uname`, `125 mprotect`, `136 personality`,
  `175 rt_sigprocmask`, `192 mmap2`, `199 getuid32`, `200 getgid32`, `201 geteuid32`, `202 getegid32`,
  `224 gettid`, `252 exit_group`, `295 openat`, `403 clock_gettime64`; all through the x86-64 call that
  takes the same arguments (`mmap2`'s offset in pages).
- **Implemented** (PR 3): every i386 call with an x86-64 counterpart Renguin has, in
  `syscall.cpp`'s `renguin_i386_translate()` (the list is the switch there). Structures whose layout
  differs are converted in `ia32.cpp`: `stat64` (`stat64`, `lstat64`, `fstat64`, `fstatat64`), the old
  `struct stat` (`106`-`108`, `EOVERFLOW` when a value does not fit), `statfs`/`statfs64` (size 84
  checked), `iovec` (`readv`, `writev`, `preadv(2)`, `pwritev(2)`), `msghdr`/`cmsghdr` (`sendmsg`,
  `recvmsg`, `sendmmsg`, `recvmmsg`: at most 8 messages per call, the count so far when a later
  message cannot be passed back; `SCM_RIGHTS` descriptors that do not fit
  are closed, `MSG_CTRUNC`; `SCM_TIMESTAMP` narrowed), `SO_RCVTIMEO`/`SO_SNDTIMEO`, `timespec`/`timeval`
  (`nanosleep`, `clock_*`, `gettimeofday`, `time`, `utime(s)`, `futimesat`, `utimensat`, `select`,
  `pselect6`, `ppoll`, `futex` waits, timers, timerfd, `sched_rr_get_interval`, `rt_sigtimedwait`,
  `semtimedop`, `recvmmsg`), `rlimit` (`ugetrlimit`, old `getrlimit` capped at `0x7fffffff`, `setrlimit`),
  `rusage` (`getrusage`, `wait4`, `waitid`), `sysinfo` (scaled through `mem_unit`), `times`,
  `sigaction` (both), the old 32-bit masks (`sigprocmask`, `sigpending`, `sigsuspend`), `stack_t`,
  `siginfo` (out and queued), `sigevent`, `flock`/`flock64` (`fcntl`, `fcntl64`), the old `dirent`
  (`getdents`), `sendfile`'s `off_t`, `sock_fprog` (`seccomp`, `prctl(PR_SET_SECCOMP)`), System V IPC's
  `*_ds` structures (`IPC_64` dropped, `IPC_SET` converted, `shm`'s info structures) and `msgbuf` (at
  most 65528 bytes; a `shmat` above 4 GiB is detached again, `ENOMEM`; security model section 7). The
  `socketcall` and `ipc` multiplexers read their argument arrays once; 64-bit offsets split over two
  registers are joined (`pread64`, `pwrite64`, `truncate64`, `ftruncate64`, `_llseek`, `readahead`,
  `fadvise64(_64)`, `fallocate`, `sync_file_range`, `preadv`); `int` arguments read as 64-bit (pids,
  offsets, clock IDs, timeouts) are sign-extended. The `*_time64` calls take the x86-64 layouts.
  `execve` reads 32-bit `argv`/`envp`. Signals get i386 `sigframe`/`rt_sigframe` frames (FSAVE header and
  FXSAVE image), `sigreturn` (119) and `rt_sigreturn` (173).
- **Implemented** (PR 4, `ia32_tls.cpp`): `set_thread_area` and `get_thread_area` (entries 12-14, -1
  takes the first free one), `clone` and `clone3` with `CLONE_SETTLS` (a `struct user_desc`), and
  `modify_ldt` functions 0, 1, 0x11 and 2. Only present, 32-bit, writable data segments; 16-bit, code,
  read-only and not-present ones are `EINVAL` (security model section 7).
- An i386 program sees `/proc` and `/sys` inode numbers folded to 32 bits (R13b PR 4: they are 63-bit
  hashes, and its 32-bit `readdir()` or `stat()` of `/proc` failed with `EOVERFLOW`); 64-bit programs
  keep the full numbers (review of #133). Since PR 5 only those two: a real volume's numbers stay.
- **Implemented** (PR 5): dynamic i386 programs (`PT_INTERP` `ld-linux.so.2` or `ld-musl-i386.so.1`,
  PIE and static-pie programs, the interpreter an i386 image); the i386 auxiliary vector with
  `AT_SYSINFO`, `AT_SYSINFO_EHDR`, `AT_BASE`, `AT_HWCAP` (CPUID 1 EDX) and `AT_PLATFORM` `i686`; the
  i386 vDSO (`linux-gate.so.1`: `__kernel_vsyscall`, `__kernel_sigreturn`, `__kernel_rt_sigreturn`,
  and the `__vdso_*` clock and `getcpu` functions, which make the system call; a handler set
  without `SA_RESTORER`, as i386 glibc sets them when it has a vDSO, returns through
  `__kernel_(rt_)sigreturn`); ptrace of i386
  tracees (`GETREGS`, `SETREGS`, `PEEKUSER`, `POKEUSER` in the x86-64 layout, `GETREGSET` and
  `SETREGSET` in the i386 one, `NT_PRXFPREG`, `GET_THREAD_AREA`; security model section 5.2). Tested
  with Debian 13's `libc6:i386` (`renguin.i386.dynamic`) and `libc-ptrace-i386`.
- **Not yet** (`ENOSYS` or `EINVAL`): `set_robust_list`, `get_robust_list` (an i386 list has 32-bit
  pointers; glibc goes on without; R16 brings them); the vm86 calls, the 16-bit ID calls,
  `PTRACE_SET_THREAD_AREA` (`EIO`),
  `mq_*`, `io_*`, `kexec_*`, the module calls.
