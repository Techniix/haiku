# Renguin security model: seccomp, namespaces, ptrace

Status: design note for batch 17 (plan `docs/design/renguin-completion.md`, items R1-R7; maintainer
decisions A-5 and A-6). It is reviewed before any of that code is written. Every batch 17 kernel PR
names the section of this note it implements and the tests that hold it to it.

## 1. What the sandbox is for

The sandbox lets a Linux program confine part of itself, or another program, in the way it does on
Linux: Chromium's renderers and GPU process, Flatpak applications under bubblewrap, and Steam's
pressure-vessel containers. Those programs were written for Linux's semantics and their safety
depends on them. A primitive that is almost right is worse than none, because it is trusted.

**Attacker.** Code running inside a confined Linux team (a compromised renderer, a malicious Flatpak
application) that tries to do something its confinement forbids: make a forbidden call, see or
change files outside its mounts, signal or trace a process outside its namespace, reach the network
from an offline namespace, or get out of the confinement entirely.

**Trust boundary.** Renguin's system call layer, `renguin_syscall()` in
`src/add-ons/kernel/personalities/renguin/syscall.cpp`, and everything it calls. The confined code
controls every register and every byte of its own memory, and may race its own threads against the
kernel.

**Not in scope.**

- An unconfined Linux program. It runs with the user's rights, like a native Haiku program. Renguin
  gives it no more than Haiku already would.
- Bugs in Haiku's kernel reached through a correct Renguin call (e.g. a file system bug). They are
  fixed where they are, as for native programs.
- Side channels (Spectre-class, timing). Renguin keeps Linux's behaviour where it is cheap:
  `SECCOMP_FILTER_FLAG_SPEC_ALLOW` is accepted. Otherwise it relies on Haiku's mitigations.
- Hardware attacks, and anything needing physical access.

**Haiku's base.** Haiku is a single-user system: native programs run as uid 0 and file permissions
protect little. Renguin's user and group IDs are a view (`renguin_linux_id()`), and capabilities are
bookkeeping on top (batch 16 `capget`/`capset`). So the sandbox cannot rest on Unix permissions.
Every confinement is **restrictive only**: it takes away what the team could otherwise do, and never
grants anything. No capability held inside a namespace ever gives a team a power over Haiku that an
unconfined Linux team lacks.

## 2. Rules that apply to every piece

1. **Fail closed.** An unknown flag, an unsupported action, an unsupported combination, or a state
   Renguin cannot represent is an error (`EINVAL`, `EPERM` or `ENOSYS`, as Linux would return). It
   is never silently ignored. A sandbox setup that returns success has to be enforced in full.
2. **One entry point.** All of a Linux team's system calls go through
   `.Lforeign_syscall` → `foreign_personality_syscall()` → `renguin_syscall()`. The seccomp check
   runs there, first, before any argument is read or any handler is chosen. Every other way into
   the kernel from a Linux thread is listed in section 6 and is either routed through that point or
   refused.
3. **Linux's exact semantics** where a program can observe them (sections 3-5), checked against
   Linux behaviour in the tests, and against Linux's own test suites where they exist (libseccomp's
   tests, LTP). Where Renguin differs, it says so in this note and refuses rather than
   approximates.
4. **No time-of-check to time-of-use gaps.** Arguments that a filter or a namespace check sees are
   the values the handler uses. Seccomp sees only register values, as on Linux. Path and structure
   arguments are copied once, and the copy is checked and used.
5. **Inheritance is one-way.** Confinement passes to children (fork, clone, exec) and can only grow.
   No call removes a filter, leaves a namespace for a less confined one (except `setns()` under
   Linux's rules), or clears `no_new_privs`.
6. **Tests first.** Each rule here has a regression test named in the PR that implements it. Every
   escape route in section 6 has a test that tries it from inside a confined team.

## 3. seccomp (R1a-R1c)

**`no_new_privs`** (`PR_SET_NO_NEW_PRIVS`, `PR_GET_NO_NEW_PRIVS`):

- It is a per-team flag, inherited on fork and clone and kept across exec.
- It is never cleared; `prctl()` with value 0 fails with `EINVAL`.
- Under it, set-uid and set-gid bits, and file capabilities, are ignored at exec. Renguin has no
  escalation through them today, but the rule stands for the user namespace below.

Today `misc.cpp` accepts option 38 as a no-op; R1a replaces that.

**Installing a filter** (`seccomp(SECCOMP_SET_MODE_FILTER)`, `prctl(PR_SET_SECCOMP)`):

- The team must have `no_new_privs`, or hold `CAP_SYS_ADMIN` in Renguin's capability view (that is,
  the team has not dropped it). Otherwise the call fails with `EACCES`, as on Linux.
- Accepted flags:
  - `SECCOMP_FILTER_FLAG_TSYNC`;
  - `SECCOMP_FILTER_FLAG_TSYNC_ESRCH`;
  - `SECCOMP_FILTER_FLAG_LOG`;
  - `SECCOMP_FILTER_FLAG_SPEC_ALLOW`.
- `SECCOMP_FILTER_FLAG_NEW_LISTENER` (user notification) fails with `EINVAL`, and so does any
  unknown flag. The caller can then fall back, as programs written for older kernels do.

**Strict mode** (`SECCOMP_SET_MODE_STRICT`): only `read`, `write`, `exit` and `rt_sigreturn` are
allowed. Any other call kills the thread with `SIGKILL`.

**The program** is classic BPF, checked once at install time with the rules of Linux's
`seccomp_check_filter()` and `bpf_check_classic()`:

- Length:
  - from 1 to 4096 instructions;
  - at most 32768 instructions in total on a thread's chain, counting 4 per filter of overhead
    (`ENOMEM` past it).
- Jumps:
  - all forward;
  - no jump target out of bounds.
- The last instruction is a return.
- Absolute loads:
  - only 32-bit loads (`BPF_W`), 4-byte aligned, inside `struct seccomp_data` (64 bytes);
  - other load modes are refused, and so are packet-relative loads.
- Scratch memory: only `M[0..15]`, and a slot is read only after it was written on every path that
  reaches the read.
- Only the classic ALU, JMP, LD, LDX, ST, STX, MISC and RET opcodes are allowed. Division by a
  constant 0 is refused.

A program that breaks any rule is refused with `EINVAL`. The interpreter then needs no run-time
bounds checks beyond the ones the checker proves, and it keeps them anyway as assertions.

**The data** a filter sees, for each call: `struct seccomp_data` with these fields.

| Field | Value |
| --- | --- |
| `nr` | `orig_rax` as the program set it, including values above the table and negative values |
| `arch` | `AUDIT_ARCH_X86_64` (`0xc000003e`). R13 adds `AUDIT_ARCH_I386` (`0x40000003`) for 32-bit entries, and nothing else changes |
| `instruction_pointer` | The address after the `syscall` instruction |
| `args[0..5]` | `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9`, all 64 bits |

The x32 bit (`__X32_SYSCALL_BIT`, `0x40000000`) is passed through unchanged in `nr`. Renguin has no
x32 table, so such a call is `ENOSYS` after the filter, as on a Linux kernel built without x32.
Filters that check for it keep working.

**Evaluation:**

- Every filter on the thread's chain runs, newest first.
- The result with the highest precedence wins, by action. From highest to lowest:
  1. `KILL_PROCESS`;
  2. `KILL_THREAD`;
  3. `TRAP`;
  4. `ERRNO`;
  5. `USER_NOTIF` (never installed);
  6. `TRACE`;
  7. `LOG`;
  8. `ALLOW`.
- Among results with the same action, the first one found in that order (the newest filter) gives
  the data. An unknown action value counts as `KILL_PROCESS`, as on Linux.

| Action | Result |
| --- | --- |
| `KILL_PROCESS` | Every thread of the team ends as if by `SIGSYS`, and the exit status reports `SIGSYS` with a core dump flag, as on Linux. The call does not run. |
| `KILL_THREAD` | The calling thread ends as by `SIGSYS`. If it was the last thread, the team ends with that status. |
| `TRAP` | The call does not run. A `SIGSYS` is forced on the thread (it cannot be blocked or ignored: blocked or ignored means it kills, as Linux's `force_sig_seccomp()`). Its siginfo: `si_signo = SIGSYS`, `si_code = SYS_SECCOMP` (1), `si_errno` = the action's 16-bit data, `si_call_addr` = the instruction pointer, `si_syscall` = `nr`, `si_arch` = the arch. `rax` holds the call number at signal time (Linux restores `orig_rax` into `rax`); the handler may change the frame, and `rt_sigreturn` restores the result it set. Chromium's handler depends on this. |
| `ERRNO` | The call does not run and returns `-data`, with data clamped to 4095 as Linux does. |
| `TRACE` | With a tracer (R7, `PTRACE_O_TRACESECCOMP`), it stops for the tracer, which may change or skip the call. The call number is checked again after the stop: a changed number goes through the filters again, as since Linux 4.8. Without a tracer the call returns `ENOSYS`. Until R7 lands, `TRACE` always gives `ENOSYS`. |
| `LOG` | The call runs and is logged (syslog, rate-limited). |
| `ALLOW` | The call runs. |

**Threads:**

- A new filter applies to the calling thread. Its threads created later inherit the chain at clone
  time.
- `TSYNC` installs the filter on every thread of the team. It fails if a thread has a chain that is
  not an ancestor of the caller's, returning that thread's ID (or `ESRCH` with `TSYNC_ESRCH`). It
  also applies the caller's `no_new_privs` to all of them.
- Chains are immutable lists of reference-counted filters, shared by the threads and the teams that
  inherited them. A thread's chain pointer changes only from that thread itself, or under `TSYNC`
  with the team locked. So the check at entry reads a stable chain with no lock on the hot path.

**Cost:** with no filter, the entry check is one load and a branch. With filters, the interpreter
runs once per filter per call. The `renguin.bench` getpid round trip from R20 measures both.

## 4. Namespaces (R2-R4)

### General

- A namespace belongs to a team set, is reference-counted, and has an inode number shown in
  `/proc/<pid>/ns/<kind>` (a link `kind:[number]`). `setns()` accepts a descriptor of one, under
  Linux's permission rules.
- `unshare()` and `clone()` take the same `CLONE_NEW*` flags. A flag Renguin does not implement
  fails with `EINVAL`. `CLONE_NEWTIME` is refused until it is implemented.
- `CLONE_NEWUSER` is allowed for any team: user namespaces are unprivileged on Linux and Flatpak
  relies on that. The other kinds need `CAP_SYS_ADMIN` in the caller's user namespace. Since
  Renguin's capabilities are a view, that means: inside a user namespace the team created, or
  unconfined without having dropped the capability.
- What a namespace hides is enforced in every handler that names the resource: pids, paths, host
  names, IPC keys, sockets. Every new handler from now on states which namespaces it consults.

### User namespace (R2)

**Maps** (`/proc/<pid>/uid_map` and `gid_map`):

- Each is written once, by a team in the parent namespace or in the namespace itself.
- There are at most 340 lines.
- Ranges may not overlap, and every outer ID in a map must be mapped in the parent.
- A writer without `CAP_SETUID` (or `CAP_SETGID`) in the parent may map only its own effective ID,
  as one line.
- For `gid_map` it must first write `deny` to `/proc/<pid>/setgroups`.

**Inside the namespace:**

- The creator holds the full capability set in it.
- An unmapped ID reads as the overflow ID 65534.
- `setuid()` and the other ID calls accept only mapped IDs.

**On the host:** a team's power over Haiku's files and teams is that of its host ID, which is
unchanged. A capability inside the namespace grants only what Linux would grant inside it, and only
in Renguin's own checks (mounts, other namespaces, the namespace's pids). It never reaches a native
check.

**`no_new_privs` and set-uid:** under `no_new_privs`, and for a set-uid file owned by an ID unmapped
in the namespace, exec ignores the set-uid bit. That is Linux's rule, and with Renguin's view it is
already true of every set-uid file. It stays true when real IDs arrive.

### Mount namespace (R3)

**The table.** Each team points to a mount table: a list of mounts, each a host directory or a
synthetic file system (tmpfs, proc) at a path. It extends the batch 14 chroot root. The first table
is the Linux root with Haiku's tree under it, and it behaves as today.

**A new namespace** copies the table. Its mounts are private: propagation is always private, and
asking for shared mounts fails with `EINVAL`. Accepted calls:

- `mount(MS_BIND)`, with or without `MS_REC`;
- `MS_REMOUNT | MS_BIND | MS_RDONLY`;
- `mount("tmpfs")`;
- `mount("proc")` of the team's PID namespace;
- `MS_PRIVATE` and `MS_SLAVE` (both private);
- `pivot_root()`;
- `umount2(MNT_DETACH)`.

**No fall-through.** In the first table, an absolute path the Linux root lacks falls through to
Haiku's tree (`renguin_translate_path()`). In any later table that fall-through is off: a path
resolves only through the table's mounts, and a name not in them does not exist (`ENOENT`). This is
the one rule that makes a mount namespace a sandbox and not just a view. The same applies to these
host-path link targets:

- absolute link targets under `/boot/system/` and `/boot/home/`, which in the first table are host
  paths;
- Haiku's shared `/tmp`.

**Every lookup route goes through the table.** Each route has a test from inside a namespace that
lacks the target:

- absolute paths;
- `*at()` calls with a descriptor;
- the working directory;
- `..` at a mount root and at the namespace's root;
- absolute and relative links;
- `/proc/self/fd/N`, `/proc/self/cwd` and `/proc/self/root` (on Linux these magic links reach their
  object even outside the namespace, and Renguin keeps that, because Linux does);
- exec paths and `#!` interpreters;
- `AF_UNIX` path names for `bind` and `connect`;
- `inotify` and `fanotify` watches;
- `openat2()` with `RESOLVE_*` flags.

**Read-only binds** refuse every write route: `open` for writing, `truncate`, `unlink`, `rename`,
`mkdir`, `chmod`, `utimes`, `setxattr`, and `mmap(PROT_WRITE, MAP_SHARED)`. They fail with `EROFS`.

**Descriptors opened before `unshare()` or `pivot_root()`** stay usable, as on Linux. bubblewrap
closes what it must not pass on.

**The chroot privilege rule.** In the first table, `chroot()` stays unprivileged; the batch 14 shim
needs that. Inside a user namespace it needs that namespace's `CAP_SYS_CHROOT`, as on Linux. Under
`no_new_privs` it is still allowed, as on Linux.

### PID, network, UTS, IPC and cgroup namespaces (R4)

**PID:**

- Pids are translated in every call that takes or returns one: `kill`, `wait*`, `getpid`,
  `getppid`, `ptrace`, `pidfd_*`, `sched_*`, `prlimit`, `/proc`, `SCM_CREDENTIALS`, and `si_pid`.
- A pid outside the namespace does not exist (`ESRCH`).
- The first team is pid 1:
  - its death ends the namespace's teams with `SIGKILL`;
  - orphans in the namespace are re-parented to it;
  - signals it has no handler for are not delivered to it from inside.
- `/proc` mounted in the namespace lists only its teams.

**Network:**

- The namespace has a loopback interface and nothing else. Sockets of every family except
  `AF_UNIX` and loopback `AF_INET`/`AF_INET6` fail. Raw and packet sockets fail with `EPERM`.
  Netlink answers about the namespace's interfaces only.
- `AF_UNIX` abstract names belong to the network namespace, as on Linux. Path names follow the mount
  table.
- A socket created before `unshare(CLONE_NEWNET)` keeps its original namespace, as on Linux.
- Loopback inside a namespace is a separate loopback: Renguin's sockets carry a namespace tag, and
  the stack refuses delivery across tags. If Haiku's stack cannot keep two loopbacks apart, the
  namespace has `AF_UNIX` only, and `AF_INET` fails with `EAFNOSUPPORT`. That is refused, not
  approximated.

**UTS:** the host name and domain name belong to the namespace. `sethostname()` inside it never
changes Haiku's.

**IPC:**

- SysV message queues, semaphores and shared memory, and POSIX message queues, have their own key
  space per namespace.
- A `shmat()` of an ID from outside fails with `EINVAL`.
- POSIX shared memory follows `/dev/shm` in the mount table.

**cgroup:** `/proc/self/cgroup` shows the namespace's root as `/`. There is no cgroup controller
behind it; writes to controller files fail with `EPERM` or `ENOENT`, as an unprivileged user would
see.

## 5. ptrace (R7)

**Who may trace:**

- A tracer may attach to its own descendants only, as Yama's `ptrace_scope=1` does on Debian and
  Ubuntu. A team that called `prctl(PR_SET_PTRACER, pid)` also allows that pid.
- The tracer must be in the tracee's PID namespace or an ancestor of it.
- It must not be confined more loosely in a way that matters:
  - a team under a seccomp filter may not attach to a team with fewer filters;
  - inside a user namespace, a team may trace only teams in that namespace or below it.
- `PTRACE_TRACEME` asks the same of the parent.

**What a tracer can do:**

- Read and write the tracee's memory and registers through Haiku's debugger interface.
- Stop it at system calls (`PTRACE_SYSCALL`).
- Get events on fork, clone, exec and exit.
- Answer `SECCOMP_RET_TRACE` (section 3).

A register change at a syscall stop is checked as a new call through the filters.

**Native debuggers** keep using Haiku's debugger interface. A native debugger may attach to any team,
as today: it runs with the user's rights and is outside the attacker model. A confined Linux team
cannot reach it (section 6).

## 6. Escape routes, and what closes each

**Other ways into the kernel:**

- **Haiku's native system calls.** A Linux thread's `syscall` instruction always takes the foreign
  path, because the flag is per thread and set at exec. No Haiku call is reachable by number.
- **32-bit entries** (`int 0x80`, `sysenter`, a 32-bit `syscall`, a far transfer to a 32-bit code
  segment) exist once R13a builds the kernel's compat mode in. From a Linux thread they fail closed
  (a fault), until R13b routes them to an i386 table through the same seccomp check, with
  `AUDIT_ARCH_I386`. R13a's regression test tries each one.
- **Other traps** (`int3`, `ud2`, page faults, `int` with any other vector) end in signals or a
  return to the program, never in a handler that does work for it.
- **The vDSO.** Its functions (`clock_gettime`, `gettimeofday`, `time`, `getcpu`) run in user mode
  and read the clock page. They are not system calls and seccomp does not see them, the same as on
  Linux. The page is read-only. A fallback that makes a real call takes the filtered path.

**Leaving Renguin:**

- **Exec of a native Haiku program.** `execve()` from a Linux team accepts any ELF file. A native
  one would start a native team that runs outside Renguin, with no filter and no namespace: a full
  escape. Rule: a team with a seccomp filter, any namespace other than the first, or `no_new_privs`
  may exec only Linux programs. A native one fails with `EACCES`. R1a adds this, with a test.
- **Native helpers.** The `linux` command, Renga's D-Bus bridge, the Wayland compositor, PipeWire,
  and other native servers reached over `AF_UNIX` act with the user's rights for whoever connects.
  - Inside a mount and network namespace a confined team reaches only the sockets bound into it.
    bubblewrap and Flatpak decide which those are.
  - Each such server is reviewed for requests that act on a path or a team the client names. The
    D-Bus portals are the main case: their requests are checked against the client's namespace, as
    `xdg-desktop-portal` does on Linux.
  - Until a server has had that review, Flatpak's permission list in the Manager marks it "not
    confined".
- **Descriptors passed in** (`SCM_RIGHTS`, inherited ones, `pidfd_getfd`) give access as on Linux.
  `pidfd_getfd` needs ptrace rights over the target.
- **Haiku's ports, areas and semaphores.** A Linux team has no calls for them: Renguin's table has no
  route to `_kern_*` port or area calls. Shared memory is reached only through Linux calls, which
  follow the IPC namespace and the mount table.

**Other routes:**

- **Signals across namespaces.** `kill`, `tgkill`, `pidfd_send_signal`, `rt_sigqueueinfo` and
  `F_SETOWN`/`SIGIO` resolve pids in the sender's PID namespace. A pid outside it does not exist.
- **Information leaks:**
  - `/proc` outside a PID namespace keeps its current behaviour.
  - Inside a namespace it shows only its own teams and nothing about the host's other teams. Each
    `/proc` entry states its rule, as it does for `/proc/<pid>/task` since batch 16.
  - `/sys` (R8) is read-only and lists devices, not other users' data.
- **Races.** A thread of the confined team may change memory that another thread is passing to a
  call. Every handler copies its arguments once (rule 4). `TSYNC` and thread creation are serialized
  on the team lock.

## 7. Refused or deferred, said plainly

| Feature | State | Effect |
| --- | --- | --- |
| `SECCOMP_RET_USER_NOTIF`, `SECCOMP_FILTER_FLAG_NEW_LISTENER` | Refused (`EINVAL`) | Programs fall back. No known target needs it (Chromium, bubblewrap and Flatpak don't; crun and podman do) |
| eBPF (`bpf()`) | Refused (`EPERM`, as for an unprivileged user with `kernel.unprivileged_bpf_disabled=1`) | None for the targets |
| Shared mount propagation | Refused (`EINVAL`) | Nothing in the targets needs it |
| Time namespace | Refused (`EINVAL`) | None for the targets |
| Landlock (`landlock_*`) | `ENOSYS`, which the targets treat as an older kernel | Chromium and Flatpak run without it |
| cgroup controllers | None: the cgroup namespace is a view | Resource limits are Haiku's |
| `SECCOMP_RET_TRACE` before R7 | Returns `ENOSYS` | As Linux without a tracer |

## 8. Review and testing obligations

- Each PR quotes the section it implements.
- Each PR adds a regression test for every rule it adds, shown failing on the old code. For escape
  routes, the test tries the escape from a confined team.
- Each PR runs the `renguin` suites and one default-profile boot run. R13a runs on every profile.
- Each PR is reviewed by a fresh reviewer who reads this note first.
- libseccomp's test suite (from the Debian root) and the namespace and seccomp parts of LTP are run
  as soon as they can (R1c and R19). Their pass counts are recorded and never go down.
- Before R6 turns Chromium's sandbox on by default, one review reads the whole chain end to end:
  entry, filter, namespaces, exec rule, helpers. That review is its own PR comment.
