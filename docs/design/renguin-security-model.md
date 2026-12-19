# Renguin security model: seccomp, namespaces, ptrace

**Status:** design note for batch 17.

- **Sources:** the plan `docs/design/renguin-completion.md`, items R1-R7, and maintainer decisions
  A-5 and A-6.
- **When it is reviewed:** before any of that code is written.
- **What each PR does with it:** every batch 17 kernel PR names the section of this note it
  implements and the tests that hold it to that section.
- **Deviations:** where this note departs from Linux, it says **Deviation** and gives the reason.

## 1. What the sandbox is for

The sandbox lets a Linux program confine part of itself, or another program, the way it does on
Linux. The cases are:

- Chromium's renderers and GPU process;
- Flatpak applications under bubblewrap;
- Steam's pressure-vessel containers.

Those programs were written for Linux's semantics, and their safety depends on them. A primitive that
is almost right is worse than none, because it is trusted.

**Attacker.** Code running inside a confined Linux team tries to do something its confinement
forbids. Examples are a compromised renderer and a malicious Flatpak application. It may try to:

- make a forbidden call;
- see or change files outside its mounts;
- signal or trace a process outside its namespace;
- reach the network from an offline namespace;
- get out of the confinement entirely.

**Trust boundary.** The boundary is Renguin's system call layer, `renguin_syscall()` in
`src/add-ons/kernel/personalities/renguin/syscall.cpp`, and everything it calls. The confined code
controls every register and every byte of its own memory. It may race its own threads against the
kernel.

**Not in scope:**

- **An unconfined Linux program.** It runs with the user's rights, like a native Haiku program.
  Renguin gives it no more than Haiku already would. There is one exception (section 6.1): no user
  program may crash the kernel or reach ring 0 through an entry path.
- **Bugs in Haiku's kernel reached through a correct Renguin call**, such as a file system bug. They
  are fixed where they are, as for native programs.
- **Side channels** (Spectre-class, timing). Renguin keeps Linux's behaviour where it is cheap:
  `SECCOMP_FILTER_FLAG_SPEC_ALLOW` is accepted. Otherwise it relies on Haiku's mitigations.
- **Hardware attacks**, and anything that needs physical access.

**Haiku's base.** Haiku is a single-user system. Native programs run as uid 0, and file permissions
protect little. Renguin's user and group IDs are a view (`renguin_linux_id()`). Capabilities are
bookkeeping on top of that view (batch 16 `capget`/`capset`). This has three consequences:

- The sandbox cannot rest on Unix permissions.
- Haiku itself never refuses anything that uid 0 may open.
- Every confinement is **restrictive only**. It takes away what the team could otherwise do, and it
  never grants anything. No capability held inside a namespace gives a team a power over Haiku that
  an unconfined Linux team lacks.

Linux relies on some permission checks that Haiku does not make. Where it does, Renguin makes the
check itself. This covers devices, `/proc` of other processes, and attributes (sections 4.3 and
6.2).

## 2. Rules that apply to every piece

1. **Fail closed.** Renguin returns an error for any of these:
   - an unknown flag;
   - an unsupported action;
   - an unsupported combination;
   - a state Renguin cannot represent.

   The error is the one Linux would return (`EINVAL`, `EPERM` or `ENOSYS`). It is never silently
   ignored. If a sandbox setup returns success, it is enforced in full.

   Existing calls that accept and ignore requests are listed in section 7, each either fixed or
   labelled. One example is `personality()`, which returns 0 for every value. Linux itself ignores
   some unknown flags (legacy `clone()`). Renguin refusing them is a safe deviation and is labelled
   as one.
2. **One entry point, Linux's order.** All of a Linux team's system calls take this path:
   `.Lforeign_syscall` → `foreign_personality_syscall()` → `renguin_syscall()`. Inside it, the order
   is the same as Linux's `syscall_trace_enter()`:
   1. the ptrace syscall-entry stop (R7);
   2. the seccomp check;
   3. the handler.

   No argument is read and no handler is chosen before the seccomp check. Section 6.1 lists every
   other way into the kernel from a Linux thread. Each one either goes through this point or fails
   closed.
3. **Linux's exact semantics.** Wherever a program can observe them, Renguin matches them (sections
   3 to 5). The tests check this against Linux's behaviour, and against Linux's own test suites
   where they exist (libseccomp's tests, LTP). Where Renguin differs, this note says so, and Renguin
   refuses rather than approximates.
4. **No time-of-check to time-of-use gaps.**
   - **Arguments.**
     - Seccomp sees only register values, as on Linux.
     - A handler reads its integer arguments with the C types that Linux's `SYSCALL_DEFINE` gives
       them. An `int` argument is the low 32 bits, sign-extended. A check and the use therefore see
       the same value.
     - The call number is `(int)orig_rax` (section 3.4).
     - Structure and string arguments are copied from user memory once. The copy is what is
       checked and used.
   - **Paths.** Inside a confinement, meaning any mount table after the first:
     - A path resolves to a vnode in one walk.
     - The call uses that vnode. The path is never resolved again by name (section 4.3).

     Today Renguin translates a Linux path into a host path string, and Haiku's VFS then walks that
     string a second time. A thread that renames a component between the two walks could redirect
     the second one. That is acceptable for the unconfined first table, where nothing is hidden. It
     is not acceptable anywhere else.
5. **Inheritance is one-way.** Confinement passes to children (fork, clone, exec) and can only grow:
   - No call removes a filter or clears `no_new_privs`.
   - No call uncovers a mount that a namespace's creator placed over another (section 4.3, locked
     mounts).
   - No call leaves a namespace for a less confined one, except `setns()` under Linux's rules
     (section 4.1).
   - A confined child never shares memory with a less confined parent. `clone(CLONE_VM)` into a new
     confinement is either refused or done as a fork, as exec.cpp already does for spawns.
6. **No unbounded logging.** Every kernel message that a Linux team can trigger is rate-limited, not
   only `SECCOMP_RET_LOG`.
7. **Tests first.**
   - Each rule here has a regression test, named in the PR that implements it. The test is shown
     failing on the old code where that is possible.
   - Every escape route in section 6 has a test that tries it from inside a confined team.

## 3. seccomp (R1a-R1c)

### 3.1 no_new_privs (R1a)

- `PR_SET_NO_NEW_PRIVS` sets a **per-thread** flag, as Linux's `PFA_NO_NEW_PRIVS` does. Threads and
  children created after it is set inherit it, and it is kept across exec.
- The flag is never cleared. `prctl()` fails with `EINVAL` if the value is anything other than 1, or
  if any unused argument is non-zero.
- `PR_GET_NO_NEW_PRIVS` reports the calling thread's flag.
- The install check (section 3.2) and the exec rules (section 6.2) use the calling thread's flag.
- **Deviation:** exec.cpp refuses `execve` from any thread other than the team's main thread
  (`B_NOT_ALLOWED`); Linux allows it. If that is ever made to work, the new program gets the calling
  thread's flag and filter chain, as on Linux.
- Under `no_new_privs`, exec ignores set-uid and set-gid bits and file capabilities. Renguin has no
  escalation through them today; the rule stands for when it does (section 4.2).
- Today `misc.cpp` accepts option 38 as a no-op. R1a replaces that, and adds the `NoNewPrivs:` line
  to `/proc/<pid>/status`.

### 3.2 Installing a filter, and the other operations

**Filter mode:** `seccomp(SECCOMP_SET_MODE_FILTER)` and `prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER)`.

- **Who may install.** The calling thread has `no_new_privs`, or holds `CAP_SYS_ADMIN` in its current
  user namespace. The second case is Linux's `ns_capable_noaudit(current_user_ns(), CAP_SYS_ADMIN)`.
  It covers:
  - an unconfined team that has not dropped the capability;
  - a team that holds the capability in a user namespace it created (section 4.2).

  Otherwise the call fails with `EACCES`.
- **Flags.**
  - Accepted: `TSYNC` and `TSYNC_ESRCH` (R1c, section 3.6), `LOG`, `SPEC_ALLOW`. `TSYNC_ESRCH`
    without `TSYNC` changes nothing, as on Linux. `SPEC_ALLOW` changes nothing: Haiku's mitigations
    are not per thread (a deviation, section 7).
  - **Correction (R1c):** R1b refused `TSYNC` and `TSYNC_ESRCH` with `EINVAL`. This note called
    that "as on a kernel without `TSYNC`", which no Linux kernel is: `TSYNC` came in 3.17 with
    `seccomp()` itself, and `TSYNC_ESRCH` in 5.7. It was a Renguin refusal, and R1c ends it.
  - Refused with `EINVAL`: `NEW_LISTENER`, `WAIT_KILLABLE_RECV`, and any unknown flag. Programs
    written for older kernels then fall back.
- **Order of the checks**, as Linux's: the flags; the program header (`EFAULT`); the length
  (`EINVAL`); the install rule (`EACCES`); a NULL program (`EINVAL`); the instructions (`EFAULT`);
  the checker (`EINVAL`); the mode (`EINVAL`); the chain limit (`ENOMEM`); with `TSYNC`, the other
  threads (a thread's ID, or `ESRCH`; section 3.6). Nothing is installed when any check fails.
- **Mode changes.** Installing a filter over strict mode fails with `EINVAL`, and so does the reverse.

**Strict mode:** `SECCOMP_SET_MODE_STRICT` and `prctl(PR_SET_SECCOMP, 1)`.

- It needs no privilege.
- Only `read`, `write`, `exit` and `rt_sigreturn` are allowed.
- Any other call kills the thread with `SIGKILL`.
- **Deviation:** a strict-mode kill of the team's main thread ends the whole team, because Haiku
  ends a team when its main thread ends. Linux ends only that thread. The parent sees `SIGKILL`
  either way.
- **Deviation:** Linux also disables `RDTSC` for the thread (`disable_TSC()`, `TIF_NOTSC`), so
  `RDTSC` raises `SIGSEGV`. Renguin does not; that needs per-thread `CR4.TSD` switching in the
  kernel. No target uses strict mode.

**Other operations, as on Linux:**

- `SECCOMP_GET_ACTION_AVAIL` reports every action in section 3.5 except `USER_NOTIF`, which gives
  `EOPNOTSUPP`. libseccomp probes with this operation.
- `SECCOMP_GET_NOTIF_SIZES` returns the sizes, even though no listener can be created.
- `PR_GET_SECCOMP` returns the mode.
- Before R1b, `SECCOMP_GET_ACTION_AVAIL` and `SECCOMP_GET_NOTIF_SIZES` failed with `EINVAL`, as on a
  kernel without them. Both reject non-zero flags with `EINVAL`; `GET_ACTION_AVAIL` compares the
  whole 32-bit value, so an action with data is `EOPNOTSUPP`.
- `/proc/<pid>/status` shows the `NoNewPrivs:`, `Seccomp:` and `Seccomp_filters:` lines.
  **Deviation:** Renguin shows them only for the reader's own team. Another team's per-thread data
  can be freed by its exec or exit while it is read. On Linux these lines are not ptrace-gated.
- `PTRACE_O_SUSPEND_SECCOMP` and `PTRACE_SECCOMP_GET_FILTER` are refused with `EINVAL`. On Linux they
  need `CAP_SYS_ADMIN` in the initial namespace, and no target uses them.

### 3.3 The program

The program is classic BPF. It is checked once, at install time, with the same algorithm as Linux's
`bpf_check_classic()`, `check_load_and_stores()` and `seccomp_check_filter()`. That way Renguin
accepts exactly the programs Linux accepts.

**Length:**

- A program has from 1 to 4096 instructions.
- The thread's chain may total at most 32768 instructions (Linux's `MAX_INSNS_PER_PATH`): the new
  program's length, plus, for each filter already on the chain, its length and 4. Past that, the
  install fails with `ENOMEM`.
- **Correction (R1b):** the lengths in that sum are those of the programs Linux runs, which
  `bpf_convert_filter()` makes of the classic ones (`seccomp_attach_filter()` adds up `prog->len`,
  which `bpf_migrate_filter()` sets to the converted length). The conversion adds a 3-instruction
  prologue; a return of a constant becomes 2 instructions, a division by `X` 5, and a conditional
  jump 1 or 2, plus 1 for a constant that is negative as an `int`. Seven programs of 4096 classic
  instructions (4100 converted each) leave room for one of 4036, not 4068. Renguin counts the same
  way, and the test checks the exact boundary on a Linux host.

**Jumps:**

- All jumps go forward, and every target is in bounds.
- The last instruction is a return.

**Loads:**

- `BPF_LD | BPF_W | BPF_ABS` must be 4-byte aligned and inside the 64-byte `struct seccomp_data`.
- `BPF_LD | BPF_W | BPF_LEN` and `BPF_LDX | BPF_W | BPF_LEN` are accepted. They load the constant 64.
- Every other load mode is refused, including packet-relative (`IND`, `MSH`) and non-word loads.

**Scratch memory:**

- Only `M[0..15]` exists.
- `check_load_and_stores()` decides whether every read follows a write on every path. If not, the
  program is refused.

**Refused ALU forms:**

- `BPF_MOD`, which is not in `seccomp_check_filter()`'s list (`BPF_XOR` is in it and is accepted).
  That list is to be checked against the kernel source while implementing and copied exactly.
- Division by a constant 0.
- Shifts by a constant of 32 or more.

**Instruction classes:** only ALU, JMP, LD, LDX, ST, STX, MISC and RET, in the forms that list
allows.

A program that breaks any of these rules is refused with `EINVAL`.

**Run-time semantics.** These follow Linux's converted program:

- A and X start at 0.
- Arithmetic is 32-bit unsigned.
- A shift by X uses `X & 31`.
- Division by X when X is 0 ends the program with the return value 0, which is `KILL_THREAD`.

The interpreter keeps bounds assertions, even where the checker has already proved them.

Further run-time rules of the converted program, kept: comparisons are unsigned 32-bit (a constant
that is negative as an `int` is compared zero-extended), `BPF_LEN` loads 64, and `RET A` returns the
whole of `A`.

### 3.4 The data a filter sees

| Field of `struct seccomp_data` | Value |
| --- | --- |
| `nr` | `(int)orig_rax`: the low 32 bits. This is how Linux 6.1, the version Renguin reports, reads it: `do_syscall_64(struct pt_regs *regs, int nr)` (checked). Dispatch uses the same value (R1a) |
| `arch` | `AUDIT_ARCH_X86_64` (`0xc000003e`), or `AUDIT_ARCH_I386` (`0x40000003`) for an i386 program's `int $0x80` (R13b). The ABI of the call is recorded on the thread at entry (`renguin_thread::i386_call`, as Linux's `TS_COMPAT`), never read from the saved code segment, which a tracer or a sigreturn could change while the call runs (review of #130, note 1) |
| `instruction_pointer` | The address after the `syscall` instruction |
| `args[0..5]` | `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9`, all 64 bits |

The x32 bit (`__X32_SYSCALL_BIT`, `0x40000000`) is passed through unchanged in `nr`. Renguin has no
x32 table, so such a call returns `ENOSYS` after the filter, as on a Linux kernel built without x32.

A filter that does not check `arch` can be bypassed by executing an i386 program, whose calls carry
other numbers (review of #130, note 4). This is so on Linux too, and the seccomp documentation tells
filter writers to check `arch` first; filters are inherited across that exec, so a filter that checks
`arch` (and kills or refuses on a mismatch) holds. `libc-seccomp-i386` (`arch_kill`) checks the case.

i386 calls (R13b PR 3): the filter sees the i386 number and `ebx`...`ebp` before anything is decoded.
The `socketcall` and `ipc` multiplexers are seen as such (number 102 or 117, their first argument the
sub-call), as on Linux; their argument arrays are read once, after the filter. Structures are converted
after the filter and the argument checks (`ia32.cpp`), into the calling thread's kernel-only scratch
area (section 6.4), so no converted value passes back through the program's memory.

### 3.5 Evaluation and actions

**Evaluation:**

- Every filter on the thread's chain runs, newest first.
- Results are compared as in Linux's `seccomp_run_filters()`. The action part (`ACTION_ONLY`) is
  compared as a signed 32-bit value, and the lowest wins. On a tie, the first result found gives the
  data, which means the newest filter's.
- For the known actions, this gives the following order, from highest precedence to lowest:
  1. `KILL_PROCESS`
  2. `KILL_THREAD`
  3. `TRAP`
  4. `ERRNO`
  5. `USER_NOTIF`
  6. `TRACE`
  7. `LOG`
  8. `ALLOW`
- An unknown action value is ranked by its signed value, like any other. If it wins, it acts as
  `KILL_PROCESS` (Linux's `default:` case).
- `KILL_*` and `LOG` are logged (rate-limited, rule 2.6), as Linux's default `actions_logged`; the
  other actions only when the filter that gave the result was installed with
  `SECCOMP_FILTER_FLAG_LOG`.

**The actions:**

| Action | Result |
| --- | --- |
| `KILL_PROCESS` | The call does not run. Every thread of the team ends as if by `SIGSYS`. The exit status reports `SIGSYS`, with the core dump flag only if a core was written (`RLIMIT_CORE`; section 6.3 says where). Renguin writes no core yet, so the flag is never set (section 6.3) |
| `KILL_THREAD` | The calling thread ends as if by `SIGSYS`. If it was the last thread, the team ends with that status. **Deviation:** for the team's main thread, the whole team ends with `SIGSYS`, because Haiku ends a team with its main thread (section 7) |
| `TRAP` | See the paragraph below the table |
| `ERRNO` | The call does not run and returns `-data`. The data is clamped to 4095 (`MAX_ERRNO`) |
| `USER_NOTIF` | Never installed (section 3.2). If it wins anyway, for example from a hand-made program, the call returns `ENOSYS`, as Linux does without a listener |
| `TRACE` | Without a tracer that set `PTRACE_O_TRACESECCOMP`, the call returns `ENOSYS`. With one (R7), see the paragraph below the table. Since R7 (batch 17) a tracer decides (section 5.2) |
| `LOG` | The call runs and is logged to syslog, rate-limited |
| `ALLOW` | The call runs |

**`TRAP`** (R1b; planned for R1c, done earlier because it is small). The call does not run.

- A `SIGSYS` is forced on the thread. If the signal is blocked or ignored, it is reset to its
  default action, which ends the whole team with a core dump, as Linux's `force_sig_seccomp()` does.
  This holds inside the `SIGSYS` handler, where the signal is blocked, and inside a handler whose
  `sa_mask` blocks it (R1c tests both).
- Nothing defers it. Haiku's `user_thread` has a `defer_signals` counter for libroot, in the team's
  writable user area. The kernel ignores it for foreign-ABI threads (R1c, `handle_signals()`), so a
  Linux program that writes it cannot hold off this signal, nor any other.
- The siginfo fields:

  | Field | Value |
  | --- | --- |
  | `si_signo` | `SIGSYS` |
  | `si_code` | `SYS_SECCOMP` (1) |
  | `si_errno` | The action's 16-bit data |
  | `si_call_addr` | The instruction pointer |
  | `si_syscall` | `nr` |
  | `si_arch` | The arch |

- `rax` is set back to the call number (`syscall_rollback()`).
- The signal handler may change the frame, and `rt_sigreturn` restores what it set. Chromium's
  handler depends on this.

**`TRACE` with a tracer (R7).** The thread stops for the tracer. Afterwards, Renguin does what
Linux's `__seccomp_filter(…, recheck_after_trace)` does:

1. If the tracer set `nr` to -1, the call is skipped.
2. If a fatal signal is pending, the call is skipped.
3. Otherwise **all filters run again**, on the registers as they are now. A `TRACE` result in that
   second run means allow.

### 3.6 Threads and ordering

- **New filters.** A new filter applies to the calling thread. Threads that it creates later inherit
  the chain at clone time.
- **`TSYNC`.**
  - It sets every thread of the team to the caller's whole chain, and applies the caller's
    `no_new_privs` to them.
  - It fails if a thread's chain is not an ancestor of the caller's, or if a thread is in strict
    mode.
  - On failure it returns that thread's ID as seen in the caller's PID namespace, or `ESRCH` with
    `TSYNC_ESRCH`.
- **Shared chains.** Chains are immutable lists of reference-counted filters. The threads and teams
  that inherited a chain share it.
- **Who changes a chain.** A thread's mode and chain pointer change only from that thread itself, or
  under `TSYNC`. Every such write is made under Renguin's team lock (`renguin_team::lock`), and so is
  every copy that keeps a reference (clone, fork, the `/proc` lines). `TSYNC` holds that lock while
  it checks and sets every thread. Thread creation is held off where it matters: `clone()` lists the
  new thread's data and copies its creator's confinement into it under the same lock, before the
  thread exists. A thread made during `TSYNC` is therefore either set by it or copies a creator
  that it has already set.
- **Which threads `TSYNC` sees (R1c).**
  - Every thread with Renguin data of its own is on the team's list.
  - A thread without data uses the team's initial confinement. Only the main thread after fork or
    exec can be in that state. `TSYNC` checks and sets the initial confinement as well. The initial
    confinement is an ancestor of every chain in the team, so the check always passes for it.
  - The thread ID it reports is Haiku's thread ID, which is the Linux thread ID today. With PID
    namespaces (R4) it becomes the ID in the caller's namespace.
- **`TSYNC` and exec (R1c).** Linux keeps the two apart with `cred_guard_mutex`. On Renguin,
  `execve()` records the exec'ing thread's confinement for the new program. Another thread's
  `TSYNC` can change that confinement after the record is made and before the kernel ends the other
  threads. So the probe of the new image, which runs after the other threads have ended, copies the
  thread's confinement into the record again. If that copy fails for lack of memory, the probe claims
  nothing, and `native_exec_allowed()` then refuses the exec.
- **Freeing.** `TSYNC` replaces a chain only with one it is an ancestor of, and the new chain holds a
  reference to it. A thread that is still running the old chain's filters, read without a lock,
  therefore never sees one freed.
- **Lock-free reading.**
  - The entry check reads the mode and the chain without a lock. It does so under release/acquire
    ordering against `TSYNC`: the chain is published before the mode flag, and read after it. This
    matches Linux's barriers in `seccomp_assign_mode()` and `__secure_computing()`.
  - A thread that sees the filter mode but no chain kills itself, which is fail closed. It never
    runs the call.
- **Cost.**
  - With no filter, the entry check is one load and a branch.
  - With filters, the interpreter runs once per filter per call.
  - R20's getpid round trip measures both.

## 4. Namespaces (R2-R4)

### 4.1 General

**What a namespace is.**

- A namespace belongs to a set of teams and is reference-counted.
- It has an inode number, shown in `/proc/<pid>/ns/<kind>` as a link `kind:[number]`.
- Opening that link needs ptrace read access to the team (section 6.2).
  - **R7:** the check is section 5.1's read mode (`renguin_ptrace_may_access()`). Before R7 it
    was R2's same-user test: the caller's effective IDs are the target's real, effective and saved IDs,
    or the caller holds `CAP_SYS_PTRACE` over the target's user namespace. A native team never
    passes. Every Linux team counts as dumpable, because `PR_SET_DUMPABLE` is not kept yet
    (section 7).

**Creating one.** `unshare()`, `clone()` and `clone3()` take the same `CLONE_NEW*` flags.

- A flag Renguin does not implement fails with `EINVAL`. `CLONE_NEWTIME` is refused until it is
  implemented.
- `clone3()` copies its structure with `copy_struct_from_user()` semantics: `E2BIG` if there is a
  non-zero tail beyond the known size. `CLONE_INTO_CGROUP` fails with `EINVAL`.
- `CLONE_NEWUSER | CLONE_FS` and `CLONE_NEWPID | CLONE_THREAD` fail with `EINVAL`, as on Linux.

**Who may create one.**

- Any team may use `CLONE_NEWUSER`, under the conditions in section 4.2. User namespaces are
  unprivileged on Linux, and Flatpak relies on that.
- The other kinds need `CAP_SYS_ADMIN` in the caller's user namespace. Renguin's capabilities are a
  view, so in practice this means the team is either:
  - inside a user namespace that it created, or
  - unconfined, and has not dropped the capability.

**`setns()`.**

- The caller needs `CAP_SYS_ADMIN` in the user namespace that owns the target namespace.
  Capabilities held in a child user namespace never count in its ancestors.
- Joining a user namespace needs a single-threaded caller. As on Linux, it gives the full capability
  set in that namespace. A team cannot `setns()` into its current user namespace (`EINVAL`).
- Joining a mount namespace also needs `CAP_SYS_CHROOT` and `CAP_SYS_ADMIN` in the caller's own user
  namespace.

**Enforcement.** Every handler that names a resource enforces what the namespace hides. The
resources are:

- pids and thread IDs;
- paths;
- host names;
- IPC IDs and keys;
- sockets.

From now on, every new handler states which namespaces it consults.

### 4.2 User namespace (R2)

**Creating one.** `unshare(CLONE_NEWUSER)`:

- needs a single-threaded caller, or it fails with `EINVAL`;
- needs a caller that is not chrooted, or it fails with `EPERM`. "Chrooted" is Linux's
  `current_chrooted()`: the team's root differs from its mount namespace's root, so children of a
  `pivot_root()` keep `CLONE_NEWUSER`. This matters because Renguin's `chroot()` is unprivileged;
- may nest at most 33 levels below the first namespace, or it fails with `ENOSPC`.
  **Correction (R2):** this note said 32 levels and `EUSERS`. Linux 6.1's `create_user_ns()`
  refuses a namespace whose parent's level is above 32, so the 34th level is the first refused,
  and the error has been `ENOSPC` since Linux 4.9 (`EUSERS` before). `libc-userns`'s `depth` part
  shows 33 and `ENOSPC` on a Linux host;
- needs the creator's effective IDs mapped in the parent, or it fails with `EPERM`. A namespace
  whose maps are not written yet therefore cannot have a child.

`clone()` and `clone3()` with `CLONE_NEWUSER` make the child's namespace with the same checks,
except the single-threaded one.

**Maps:** `/proc/<pid>/uid_map` and `/proc/<pid>/gid_map`.

- **Writing.** Each map is written once, in one `write()`. A second write to a written map fails
  with `EPERM`, a second write through the same open file with `EINVAL` (its position is no
  longer 0), and `pwrite()` with `ESPIPE`. The opener is a team in the parent namespace or in the
  namespace itself.
  **Correction (R2):** this note said "the writer". Linux's `proc_uid_map_write()` compares the
  namespace of the file's opener (`seq_user_ns()`), so a map opened before `unshare()` is the
  first namespace's, and writing it fails with `EPERM`.
- **Permission.** The check uses the credentials of the team that opened the file (Linux's
  `f_cred`). The opener needs `CAP_SYS_ADMIN` over the namespace. The privileged form below also
  needs the writer's capability.
- **Size.** A map has at most 340 lines.
- **Ranges.** Ranges may not overlap, and every outer ID must be mapped in the parent.
- **Unprivileged writers.** A writer without `CAP_SETUID` (or `CAP_SETGID`) in the parent may write
  only one line, with count 1. The opener's effective user ID must equal the namespace owner's; the
  line maps the opener's effective user ID (`uid_map`) or effective group ID (`gid_map`).
  - For `gid_map`, that unprivileged writer must first write `deny` to `/proc/<pid>/setgroups`.
  - A privileged writer does not need to. Privileged means that both the writer and the opener
    hold `CAP_SETUID` (`CAP_SETGID`) over the parent.
  - Mapping the parent's ID 0 needs `CAP_SETFCAP` (Linux 5.12's `verify_root_map()`). When the
    opener is inside the namespace (its creator, a child of it, or a team that joined it with
    `setns()`), the creator's `CAP_SETFCAP` at the time it made the namespace counts. When the
    opener is in the parent, the opener's `CAP_SETFCAP` over the parent counts.
    **Correction (R2 review):** this note said "the creator's when it writes its own map".
- **`setgroups`.** Opening it for writing needs `CAP_SYS_ADMIN` over the namespace. `deny` is
  permanent and refused once `gid_map` is written; `allow` is refused after `deny`. A new
  namespace inherits its parent's setting, so every namespace below a `deny` starts denied.
  `setgroups()` inside works only with a written `gid_map`, `allow`, and `CAP_SETGID` there.
- **Implementation (R2, changed by the R2 review).** Every `/proc` file a program opens is an open
  file description of Renguin's own: the snapshot taken at `open()`, in kernel memory, with no name
  and no node, so no other team can open or read it. A map, `setgroups` or ns/user file also carries
  a handle with the namespace and the opener's credentials. The handle is made before the
  descriptor is installed in the opener's table and is freed with the descriptor, so it follows the
  open file through `dup()`, `fork()`, exec and `SCM_RIGHTS`, as Linux's `struct file` does, and
  nothing about descriptor numbers or file nodes can attach it to another file. Every write path
  reaches the descriptor's own write hook; writes to other descriptors cost nothing extra. The
  "written" check is the open file's position, as in Linux. **Before the review** the snapshot was a
  temporary file reachable by name until it was unlinked, and a global table of 64 handles keyed by
  descriptor number at open and by file node afterwards: a racing `dup2()` could attach a handle to
  any readable file, and a team holding many descriptors evicted another team's handles. A reader
  that opened a map before it was written sees the snapshot from before. **Deviation:** Linux
  shows the map as it is at read time.
- **Limit (R2 review).** At most 16384 user namespaces exist at a time, all levels together; one
  more fails with `ENOSPC`, as Linux's `max_user_namespaces` does. Linux counts per user (its default
  is half of `max_threads`); every Renga team runs as host user 0, so Renguin counts one pool, of
  Linux's order of magnitude. The limit bounds the kernel memory all namespaces take together, not
  what one team can pin: about 150 bytes each plus their maps, kept at their written size (about
  130 MiB in the worst case of two 340-line maps each, which only a privileged writer can make).
  Namespace inode numbers are never reused while a namespace with that number is alive.
- **Limit per namespace (R5).** `/proc/sys/user/max_user_namespaces` is the calling team's user
  namespace's own limit (16384 by default), writable with `CAP_SYS_RESOURCE` over that namespace, as
  Linux's per-namespace sysctl. Making a namespace counts it in every enclosing one, and one over
  any of their limits is `ENOSPC` (Linux's `inc_ucount()`). bubblewrap's `--disable-userns`, which
  Flatpak uses, writes 1 there and then makes one more level, so that the sandbox cannot make user
  namespaces.
- **Open `/proc` files are budgeted (R2 review).** Each keeps its snapshot in kernel memory until
  its descriptor is freed, and descriptors outlive their opener (`fork()`, `SCM_RIGHTS`), so the
  bytes count against the opening team (8 MiB) and all teams together (64 MiB). An `open()` past
  either fails with `ENOMEM`; the bytes come back when the last holder closes the descriptor.
  **Deviation:** Linux generates the content at read time and pins none of it.

**Inside the namespace:**

- The creator holds the full capability set, and so does a team that joins with `setns()`.
- Capabilities are recomputed at `execve()`, as on Linux. A real or effective ID of 0 in the
  namespace gives the bounding and inheritable sets as the permitted set; the effective set is
  that only for effective ID 0. Any other ID gives none: Renguin has no file capabilities and no
  ambient set. Under `no_new_privs`, the exec gains nothing over what was permitted before.
- `PR_CAPBSET_DROP` and the secure bits are honoured. `SECBIT_NOROOT` takes root's capabilities at
  exec away; `SECBIT_KEEP_CAPS` and `SECBIT_NO_SETUID_FIXUP` change what `setuid()` takes away, as
  Linux's `cap_emulate_setxuid()`.
- An unmapped ID reads as the overflow ID 65534.
- `setuid()` and the other ID calls accept only mapped IDs (`EINVAL`). Without `CAP_SETUID`
  (`CAP_SETGID`) in the namespace, they accept only the caller's own real, effective and saved
  IDs (`EPERM`).
- IDs are mapped wherever they cross the boundary: `getuid()` and the rest, `stat()`,
  `/proc/<pid>/status`, the auxiliary vector, `SO_PEERCRED`, `SCM_CREDENTIALS` (an unmapped one is
  `EINVAL` to send), `si_uid` and signalfd's `ssi_uid`, `getgroups()`, `chown()`, and System V
  IPC's `IPC_STAT` (`IPC_SET` of an unmapped ID is `EINVAL`, as Linux's `ipc_update_perm()`).

**On the host:**

- A team's power over Haiku's files and teams is that of its host ID, which does not change.
- A capability inside the namespace grants only what Linux would grant inside it. It applies only in
  Renguin's own checks (mounts, other namespaces, the namespace's pids). It never reaches a native
  check.

**`no_new_privs` and set-uid.** Exec ignores the set-uid bit in two cases:

- under `no_new_privs`;
- for a file owned by an ID that is unmapped in the namespace. As in Linux's `bprm_fill_uid()`,
  an unmapped owner or group makes Renguin ignore both bits.

**R2:** Haiku's exec applies the bits by path (`update_set_id_user_and_group()`) after its point
of no return. Renguin's load then decides again on the open file it maps and replaces Haiku's
result: the bits are ignored or honoured as above, and the saved IDs become the effective ones,
as on Linux. No user code of the team runs in between. That is the first time the bits are
ignored at all: before R2, Haiku honoured them for every Linux program, under `no_new_privs`
too. A set-uid file owned by another user then changed the team's host IDs, which takes power
away and never adds any.

**`AT_SECURE` (R2 review).** The auxiliary vector's `AT_SECURE` is 1, as Linux's
`bprm->secureexec`, when the new effective user or group ID differs from the real one (decided
before a `no_new_privs` downgrade, as Linux's `is_setid`), or when a team whose real ID is not 0 in
its namespace gains capabilities at the exec. glibc then runs in secure mode and drops
`LD_PRELOAD` and the other unsafe variables. Before the review it was always 0.

### 4.3 Mount namespace (R3)

**The table.**

- Each team points to a mount table.
- The table is a list of mounts. Each mount is a host directory, or a synthetic file system (tmpfs,
  proc, devpts or mqueue), at a path.
- It extends the batch 14 chroot root.
- The first table is the Linux root with Haiku's tree under it. It behaves as it does today.

**A new namespace** copies the table, with private propagation.

**Accepted calls and flags:**

| Kind | Accepted |
| --- | --- |
| Binds | `mount(MS_BIND)`, with or without `MS_REC`. Remounts of a bind with `MS_RDONLY`, `MS_NOSUID`, `MS_NODEV`, `MS_NOEXEC` and the atime flags. `MS_SILENT` |
| File systems | `tmpfs`; `proc` of the team's PID namespace; `devpts` as a new instance; `mqueue` of the team's IPC namespace |
| Propagation | `MS_PRIVATE` and `MS_SLAVE`, both treated as private. A request for shared mounts fails with `EINVAL` |
| Other calls | `pivot_root()` and `umount2(MNT_DETACH)` |
| Mount list | `/proc/self/mountinfo` is generated from the table |

These are bubblewrap's needs. A flag that bubblewrap does not use, and that Renguin does not
implement, fails with `EINVAL`.

**Resolution by vnode (rule 2.4).** This applies in every table after the first.

- Haiku has no bind mounts, so no single Haiku vnode represents a table made of binds from several
  host directories, and Haiku's own walk cannot cross from one bind to another. Renguin's walker
  therefore resolves every component itself: one lookup relative to a vnode at a time, with links
  and `..` interpreted by Renguin against the table.
- The call uses the resulting vnode. Nothing is turned back into a host path string and walked
  again.
- Haiku's per-team `io_context` root is also set to the namespace's root, as defence in depth only.
- The internal host-path strings Renguin uses today change to vnode-based calls inside a
  confinement: the `_user_exec` host path in exec.cpp, the procfs directory placeholder, and
  `renguin_root_prefix()` lookups.
- The two open items of the R2 review are closed (R3a):
  - `memfd_create()` made its file by name in `/var/shared_memory` and unlinked it afterwards, so
    another team that polled the directory could open it `O_RDWR` in between. The file now never
    has a name: ramfs creates it with a private open flag (`O_RENGA_ANONYMOUS`) and removes its
    entry before it releases the volume lock, so no lookup or directory scan can find it. It is
    still a ramfs vnode, so `mmap()`, the seals and `/proc/self/fd` reopening work as before. A
    file system that ignores the flag leaves a name behind; `memfd_create()` then removes it and
    fails with `ENOSYS`. (The brief suggested a descriptor of Renguin's own backed by a VM cache;
    that would have needed `mmap()`, seals, `fstat()` and reopening written again for it, for the
    same guarantee.)
  - `/proc` directory descriptors opened one fixed placeholder directory in Haiku's world-writable
    `/tmp` and were tracked by descriptor number, 16 per team. They are descriptors of Renguin's
    own now, like open `/proc` files: the path and the read position are in the open file
    description (shared by `dup()`), with a `read_dir` hook. **Deviation:** `fchdir()` to one fails
    (`EBADF`): it has no vnode. Before, it changed to the placeholder.
- How R3a resolves (`mountns.cpp`). The walk keeps a mount beside each vnode, as Linux's
  `struct path`. A directory that is a mount point is crossed onto the newest mount on it. `..` at a
  mount's root goes to its mount point first; elsewhere it is the file system's parent, which must
  still be below the mount's root (Linux's `path_connected()`), or the walk fails with `ENOENT`. A
  walk that starts at a descriptor or the working directory takes the mount whose root is the
  vnode's nearest ancestor. Operations then act on the vnode found (open it, stat it, write its
  stat, by new vnode-level VFS calls) or on one name in the directory vnode found (unlink, rename,
  mkdir, through a kernel descriptor of that directory): nothing is walked again by name. Exec hands
  the vnode to the kernel (the personality's `open_executable` hook); `AF_UNIX` path names reach the
  walk through the personality's `socket_node` hook; inotify adds the watch by node.
  - **Deviation:** a vnode under no mount of the table (a descriptor opened before `unshare()`, or
    received from another namespace) is its own root for `..`: the walk goes down from it, never up.
    Linux lets it walk up its own namespace's tree; failing closed keeps a descriptor from one
    namespace from leading a team out of another. What such a walk finds has the flags of the
    mount the descriptor (or working directory) was opened through when a namespace's walk opened
    it; otherwise it came from the first table and has the first table's flags (rw; `/dev`
    `nosuid`), as on Linux. **R3b** decided this (below, "Descriptors opened before `unshare()`");
    the security review of R3a had made such walks read-only, `nosuid`, `nodev` and `noexec`.
  - **Deviation:** a starting vnode that two mounts show (one directory bound twice) is taken in the
    newest mount whose root is nearest; Linux knows the mount from the descriptor. Either way the
    walk stays in the table. **Security review of R3a:** the flags are not guessed: a walk from a
    descriptor carries the flags of the mount the descriptor was opened through (its open file
    description, below), and a walk from the working directory those of the mount `chdir()` or
    `fchdir()` went through, for as long as it stays in the start's mount. A read-only or `noexec`
    bind therefore stays so when another mount shows the same directory with a nearer root. The
    team's cache of start mounts is read and written as one record under the team's lock.
  - **`RESOLVE_BENEATH` and `RESOLVE_IN_ROOT`** (security review of R3a) are checked after every
    `..`, in every table (also the first table's view that `openat2()` walks): the position must
    still be the start or below it, going up through the table. A directory moved out from under the
    start by another thread fails the walk with `EAGAIN`, as Linux's rename and mount sequence
    checks in `handle_dots()` do. The result is checked once more at the end (Linux's
    `complete_walk()`): `EXDEV`. A `/proc` directory as the start counts for `..` too.
    **Deviation:** Linux says `EAGAIN` after any rename on the system during the walk; Renguin only
    when the walk did leave the start.
  - **Mount points** (security review of R3a): `unlink`, `rmdir` and `rename` of a directory that is
    the mount point of any mount of the namespace are `EBUSY`, whichever path reaches it (Linux's
    `is_local_mountpoint()`).
  - **Limits** (security review of R3a): one user namespace, with the user namespaces below it, may
    own 1024 mount namespaces and hold 65536 mounts in their tables; a table holds 4096 mounts, and
    all tables together 262144. `ENOSPC` beyond, as Linux beyond `user.max_mnt_namespaces` and
    `fs.mount-max`. **Deviation:** Linux's defaults are larger (`fs.mount-max` is 100000 per
    namespace); Renguin's are sized for bubblewrap and Flatpak so that a confined team cannot fill
    kernel memory with tables, each of which is copied whole when it changes.
  - **Open items:** a walk costs O(depth × mounts): each component is checked against the table's
    mounts, and a walk from a descriptor or the working directory looks for its mount by going up
    the directory tree. Every table holds a reference to the vnodes of its mounts' roots and mount
    points, so a host volume with a mount of a namespace on it cannot be unmounted (`B_BUSY`) until
    the namespace is gone.
  - **Deviation:** Haiku's own volumes below a bind's source are part of the bind, as if `MS_REC`
    were given; they are not table mounts.
  - A descriptor keeps the flags of the mount it was opened through in its open file description
    (spare bits of Haiku's `open_mode`, kept by Haiku as they are), so `fchmod()`, `futimens()`,
    `fsetxattr()`, `fstatfs()` and reopening through `/proc/self/fd` follow them, as Linux's
    `f_path.mnt`.
  - The first table's copy, the table a new namespace starts with, is the Linux root (or the
    `chroot()` root) at `/`, with Haiku's `/boot`, `/dev` (Linux names, as in the first table) and
    `/proc` named in its root directory: the first table's view without the fall-through. Mounts
    named that way have no mount point directory of their own.
  - Haiku's per-team I/O context root becomes the namespace's root directory when a team enters it
    (defence in depth), and stays so for its children.
- R3 touches the kernel's VFS (and R7's copy-on-write path in 5.2 the VM), which are protected
  paths: each such change follows the protected-path process.

Two regression tests:

- one thread keeps renaming a path component into a link while another thread opens a file through
  that path;
- `..` from a descriptor at a mount root.

**No fall-through.** This is the rule that makes a mount namespace a sandbox and not just a view.

- In the first table, an absolute path that the Linux root lacks falls through to Haiku's tree
  (`renguin_translate_path()`).
- In any later table, the fall-through is off. A path resolves only through the table's mounts. A
  name that is not in them does not exist (`ENOENT`).

The same rule holds for:

- absolute link targets under `/boot/system/` and `/boot/home/`, which are host paths in the first
  table;
- Haiku's shared `/tmp`;
- `/dev`. Today every `/dev` path goes to Haiku's devfs before any other lookup. In a later table,
  `/dev` comes only from the table, as bound or mounted there. Section 6.2 lists the devices that
  are allowed at all.

**Every lookup route goes through the table.** Each route below gets a test, run from inside a
namespace that lacks the target:

- absolute paths;
- `*at()` calls with a descriptor;
- the working directory;
- `..` at a mount root and at the namespace's root;
- absolute and relative links;
- exec paths and `#!` interpreters;
- `AF_UNIX` path names for `bind` and `connect`;
- `inotify` and `fanotify` watches;
- `openat2()` with `RESOLVE_*` flags;
- `open_by_handle_at()`. It is refused (`EPERM`), as for an unprivileged Linux caller, because it is
  the classic way out of a mount namespace.

**`/proc` magic links.** These are `/proc/<pid>/root`, `cwd`, `exe`, `fd/*` and `map_files/*`.

- As on Linux, they reach their object even when it is outside the namespace.
- As on Linux, Renguin first checks ptrace access to the team (section 6.2).
- The object is opened by vnode, never by host path name.

In the first table procfs resolves `exe`, `cwd` and `root` by name (`link_host_path()`). Inside a
namespace (R3a, completed by its security review) every route that follows them, `open`, `stat`,
`access` and the walk itself, takes the object by vnode, and only the calling team's own: another
team's `exe`, `cwd` and `root` are `EACCES` until R7, `readlink()` included. `/proc/self/exe` is the
executable's vnode, which the team keeps a reference to (Linux's `mm->exe_file`), with the flags of
the mount it was executed from. `open()` with `O_CREAT | O_EXCL` of an existing `/proc` entry is
`EEXIST`; `faccessat(AT_SYMLINK_NOFOLLOW)` looks at the link itself.

**Locked mounts** (Linux's `MNT_LOCKED`, see mount_namespaces(7)). A mount is locked when it is
copied into a namespace whose owning user namespace is less privileged than the one that owns the
table it was copied from. A locked mount:

- cannot be unmounted on its own (`EINVAL`). A confined team therefore cannot remove the tmpfs that
  bwrap placed over a directory and see what is underneath;
- cannot be moved away from what it covers;
- cannot have its read-only, `nosuid`, `nodev`, `noexec` or atime flags cleared by a remount
  (`EPERM`).

**Correction (R3a):** "less privileged" is, in Linux 6.1's `copy_mnt_ns()`, any other user namespace:
the copy is locked whenever the new mount namespace's owner differs from the old one's
(`lock_mnt_tree()`), so `unshare(CLONE_NEWUSER | CLONE_NEWNS)` locks every mount it copies, the root
included. As in Linux, a bind copies its source mount's flags with their locks (only `MNT_LOCKED`
itself is cleared), and a bind without `MS_REC` of a tree with a locked mount below it is `EINVAL`
(`has_locked_children()`), since it would show what that mount covers.

**R3a scope.** Binds (`MS_BIND`, `MS_REC`), bind remounts with `MS_RDONLY`, `MS_NOSUID`,
`MS_NODEV`, `MS_NOEXEC` and the atime flags, `MS_PRIVATE` and `MS_SLAVE` (no-ops: every mount is
private), `umount2()` with `MNT_DETACH` and `UMOUNT_NOFOLLOW`, `/proc/<pid>/mountinfo` and
`mounts`, `statfs()` flags, `/proc/<pid>/ns/mnt` and `setns()` into it, `openat2()`. Refused until
R3b (done there, below): new file systems (`ENODEV`), `MS_MOVE` (`EINVAL`), `pivot_root()`, and
`chroot()` inside a namespace (`EPERM`). **Deviations:** `MS_SHARED` and `MS_UNBINDABLE` are `EINVAL` (Linux accepts
them); `mount()` in the first table is `EPERM` for every caller (it is Haiku's tree);
`umount2()` without `MNT_DETACH` is `EBUSY` only for a mount with mounts on it (Renguin does not
count open files in a mount); `MNT_FORCE` is `EPERM`; mountinfo shows a mount at the path it was
made at, not recomputed after a rename (R3b rewrites the paths for `pivot_root()` and `MS_MOVE`); `unshare(CLONE_NEWNS)` from a multi-threaded team is
`EINVAL` (section 7); `/proc/<pid>/exe`, `cwd` and `root` of another team inside a namespace are
`EACCES` until R7's ptrace check.

**New `proc` mounts.** A user namespace may mount `proc` only if a fully visible `proc` is already
mounted in its mount namespace (Linux's `mount_too_revealing()`).

**R3b scope** (`mountns.cpp`, `mountfs.cpp`).

- **`tmpfs`**: a volume of Haiku's ramfs that covers no vnode (`vfs_mount_detached()`), so no path
  of any team reaches it, only the mount tables that hold it. `size=` (bytes, `k`/`m`/`g`, `%` of
  memory) and `mode=`; `nr_inodes=0`; anything else `EINVAL`. The default size is half the memory,
  and all of Renguin's tmpfs, devpts and mqueue volumes together are held to half the memory too,
  each file counting 512 bytes of kernel structures (Linux bounds them by the memory cgroup, which
  Renga lacks). Security review of R3b: every name (also a hard link's), every attribute (also one
  with an empty value) with its name, and every symbolic link's target count against `size=` and
  that budget by their length, and come back when removed; before, `link()` and empty attributes
  cost nothing, so a loop of them grew the kernel heap without bound. The volume goes with its last mount; while an open file or a working directory is
  in it, a kernel daemon retries each second.
- **`proc`** of the team's PID namespace, the one PID view until R4, under `mount_too_revealing()`
  (Linux 6.1's `mnt_already_visible()`: a whole proc mount without a locked mount on it, whose
  locked `ro` and atime flags the new mount must not loosen and inherits). Binds of `/proc` and of
  `/proc` directories, and mounts on `/proc` paths (a tmpfs over `/proc/sys`), are walked like
  any other mount. **Deviation:** Linux mounts proc only for a user namespace that owns the PID
  namespace; Renguin, which has no PID namespaces yet, lets any user namespace that may mount do it,
  under the same visibility rule, so the new mount shows nothing the namespace does not show
  already. proc's options (`hidepid=`, `subset=`) are `EINVAL`.
- **`devpts`**: a new instance per mount, as Linux since 4.7. Its ptys are Haiku's; the instance
  numbers its own from 0, its directory lists only them and `ptmx`, and `TIOCGPTN` answers its
  number. The instance holds a reference to each master's open file description, so a number can
  never come to name a pty someone else (a native terminal) opened later; the entry goes when the
  master is closed. `newinstance`, `ptmxmode=`, `mode=`, `gid=`, `max=` are accepted.
- **`mqueue`** of the team's IPC namespace: Renguin has no POSIX message queues yet (`mq_open()` is
  `ENOSYS`), so the directory is empty and nothing can be made in it (`EPERM`).
- **`pivot_root()`**, Linux 6.1's checks and errors, the root's lock moved to the new root (so the
  old root can be detached), and the root and working directory of every team of the namespace
  that were the old root moved to the new root (Linux's `chroot_fs_refs()`; security review of
  R3b: before, only the caller's, so a sibling whose working directory or `chroot()` root was the
  old root kept it after the detach, with the flags it was entered with); bubblewrap's
  `pivot_root(".", ".")` then `umount2(".", MNT_DETACH)`.
  mountinfo's paths are rewritten for the new root.
- **`umount2()`** goes onto the newest mount on the place it names, also for `.` (Linux's
  `LOOKUP_MOUNTPOINT`); `MNT_DETACH` takes the mounts below too, locked ones included, as Linux's
  `umount_tree()`.
- **`MS_MOVE`**: `do_move_mount()`'s checks (`EINVAL` for a locked mount, the root, a mount's
  non-root, a directory onto a file; `ELOOP` below itself); the tree moves with it.
- **`chroot()` inside a namespace** needs `CAP_SYS_CHROOT` in the team's user namespace and sets a
  root position by vnode (kept by exec and fork, translated into a copy by `unshare()`, reset by
  `setns()`). `..` stops there, absolute paths and links and `/proc/self/root` start there; a
  descriptor or working directory from outside leads out of it, as on Linux, but never out of the
  namespace's table. `unshare(CLONE_NEWUSER)` of a chrooted team is `EPERM`.
- **`mprotect()`** adding `PROT_EXEC` to a mapping of a file opened through a `noexec` mount is
  `EACCES` (the area's maximum protection lacks `B_EXECUTE_AREA`), as Linux's `VM_MAYEXEC`.
  Security review of R3b: the area is created so (`vm_map_file_deny_execute()`); before, the bit was
  dropped after `mmap()` had made it, and another thread's `mprotect()` in between succeeded.
- The team's own `/proc/<pid>/exe`, `cwd` and `root` are followed in the middle of a path by vnode
  (`/proc/self/root/...`); `root` is the team's root position itself, so `..` stays there.
  Security review of R3b: as Linux's `nd_jump_link()`, no magic link (these, `fd/<n>`, `ns/*`,
  `map_files/*`) is followed by an `openat2()` walk with `RESOLVE_BENEATH` or `RESOLVE_IN_ROOT`, nor
  with `RESOLVE_NO_XDEV` (its object is never in the `/proc` mount): `EXDEV`.

**Read-only binds** refuse every write route with `EROFS`:

- **Opens:** open for writing, `O_TRUNC`, and `O_CREAT` of a new name.
- **File contents:** `truncate`, `fallocate`, and `copy_file_range` into a file under the bind.
- **Names:** `unlink`, `rmdir`, `rename`, `renameat2`, `link`, `symlink`, `mknod`, `mkdir`.
- **Metadata:** `chmod`, `chown`, `utimes`, `setxattr`, `removexattr`.
- **Mappings:** `mmap(PROT_WRITE, MAP_SHARED)` of a file under the bind, and `mprotect` that raises a
  shared mapping of such a file to `PROT_WRITE`.
  **Correction (R3a):** these two are `EACCES`, not `EROFS`, on Linux and on Renguin. A writable
  shared mapping needs a descriptor open for writing, which the bind refuses at `open()` with
  `EROFS`; with a read-only descriptor `mmap()` and `mprotect()` say `EACCES` (Haiku's
  `protection_max`). The same holds for `fallocate`, `ftruncate` and `copy_file_range`: they need a
  writable descriptor and fail on the read-only one (`EBADF`, `EINVAL`).
- **Descriptors opened through the bind:** `fchmod`, `fchown`, `futimens`, `fsetxattr`,
  `fremovexattr`, and reopening through `/proc/self/fd/<n>` for writing (R3a).
- **Other flags (R3a):** a `noexec` mount refuses `execve()` and `#!` interpreters (`EACCES`) and
  executable mappings (`EPERM`); `nosuid` makes exec ignore set-id bits; `nodev` refuses opening
  devices (`EACCES`). **R3b:** `mprotect()` adding `PROT_EXEC` to a mapping of a `noexec`
  file is `EACCES`.

**Descriptors opened before `unshare()` or `pivot_root()`** stay usable, as on Linux. bubblewrap
closes the ones it must not pass on.

- **Decided in R3b.** Reads, writes, `mmap()`, `fstat()` and the `f*()` calls act on the open file
  and never depended on the table. A walk from such a descriptor (`*at()`, `fchdir()` then a
  relative path) that is under no mount of the table takes the descriptor's own flags: those of the
  mount it was opened through, which every open by a namespace's walk records in the open file
  description (`RENGUIN_FD_MNT_KNOWN`), or, when there is no record, the first table's, because
  only the first table opens without one (rw, and `nosuid` for `/dev`). That is Linux's semantics:
  the descriptor keeps its own mount. It is safe: an unrecorded descriptor is one an unconfined team
  could already use in full, and a recorded one keeps its restrictions after its mount is
  detached. What stays a deviation is `..` above the descriptor (it stops there; Linux walks up the
  descriptor's own namespace's tree, which Renguin does not keep), and a walk down from it does not
  cross the old namespace's mounts (Haiku's own volumes are crossed, as in every walk).
- **bubblewrap's sequence works**: it opens `/proc` (`O_PATH`) and its data descriptors (`--file`,
  `--bind-data`, `--seccomp`, `--args`) before `unshare()`, reads them, and uses the `/proc`
  descriptor (a `/proc` directory descriptor, which starts in the table's newest whole `/proc`
  mount) for `self/mountinfo` and the maps while it builds the root. `libc-mountns2`'s `predesc`
  part checks reads, writes, `fchmod()`, `openat()`, `mkdirat()` and `unlinkat()` from descriptors
  opened before `unshare()`, after `pivot_root()` and the old root's detach, and that one opened
  through a read-only bind stays read-only.

**After R3b and until R5.** A new namespace's table is still a copy of the first table's view, as
Linux copies the parent's tree: it contains Haiku's whole `/boot`, writable, with the Linux root a
directory inside it, and Haiku's devfs at `/dev`. A sandbox that only binds over parts of that view
can be bypassed through `/boot/<path of the Linux root>/...`; bubblewrap never does that. It builds
its root from a tmpfs, binds what the sandbox may see into it, `pivot_root()`s into it and detaches
the old root (security review of R3a: until R3b the shim had to mask `/boot` itself). No path then
reaches `/boot` or the old `/dev` (`libc-mountns2`'s `pivot` and `bwrap` parts). Devices bound in
from the old `/dev` are not yet checked against R5's allowlist (section 6.2): a sandbox that binds a
raw disk can open it until then. Renga's bwrap shim (batch 14) does not use namespaces at all; R5
replaces it with bubblewrap (the "flatpak_sandbox" setting, on by default; the shim stays for it
off).

**The chroot privilege rule.**

- In the first table and the first user namespace, `chroot()` stays unprivileged; the batch 14 shim
  needs that. This is a **deviation**, and it is harmless there: the first table hides nothing, and
  the batch 14 chroot is a view, not a boundary. A native exec leaves it (section 6.2).
- Inside a user namespace, `chroot()` needs that namespace's `CAP_SYS_CHROOT`, as on Linux (R3b: in
  the first table too, and inside a mount namespace, where the root is a position by vnode).
- `no_new_privs` does not prevent `chroot()`, as on Linux.

**For bubblewrap (R5).**

- **/sys in a namespace.** Renguin's generated /sys (R8) is a mount of every mount table, as /proc
  is (a sysfs mount; mountinfo shows it as `sysfs`), so a namespace sees it and binds of its
  directories work (Flatpak binds `/sys/block`, `/sys/bus`, `/sys/class`, `/sys/dev` and
  `/sys/devices`). `statfs()` of a /proc or /sys place reports the mount's flags, as for any other
  mount.
- **Binds through /proc/self/fd/<n>.** bubblewrap 0.12 opens each source and destination with
  `O_PATH`, names the destination by `readlink()` of its descriptor's link, and mounts through the
  two links. Inside a mount namespace, the team's own `/proc/self/fd/<n>` now leads to the
  descriptor's object, as `exe`, `cwd` and `root` did: a file or directory by vnode, a generated
  /proc or /sys directory by its path. A directory's descriptor is named by its namespace path, and
  a generated directory's through the most specific generated mount over it (**deviation:** through
  the newest of those, not necessarily the one it was opened through).
- **Files.** A file has no `..` to name it or find its mount by. Inside a namespace, `open()` of a
  file keeps, with its open file description (freed with it; shared by `dup()`, `fork()` and
  `SCM_RIGHTS` as the description is), the mount the walk resolved, and for `O_PATH` the namespace
  path. The descriptor's link reads that path, and a bind through it uses that mount. A descriptor
  with no such record (opened before the namespace, or its mount gone) cannot be bound through:
  `EINVAL`, as Linux's `check_mnt()`. A bind never takes fewer restrictions than its source as it
  was reached, and a restrictive flag the source has beyond its mount's is locked in the new mount
  (PR #108 review: before, a guessed mount could drop `MNT_LOCK_*`). The mount's flags and this
  record go on the description while it is still a kernel descriptor, before its number is in the
  team's table (second round of the review: marked by number afterwards, a sibling thread could
  close that number and `dup2()` another description onto it in between, and the bind of that one
  then used a read-write mount; `libc-mountns2 fdrace`). The same holds for a reopen through
  `/proc/self/fd/<n>` and a devpts pty's registration. The reading side is the same (third round):
  every call that checks a descriptor's mount flags or record and then acts on the descriptor
  takes it once into the kernel's table (`renguin_pin_fd()`) and does both on that one
  description. This covers the reopen and the walk through `/proc/self/fd/<n>` (object, flags and
  record together), the start directory of `openat()` and friends, `fchdir()`, `chdir()`, `fchmod()`
  and the other metadata changes by descriptor, `mmap()`'s noexec check, extended attributes, and
  the copy that stands in for a hard link. Before, a sibling thread's `dup2()` between two lookups
  let a file of a read-only bind open for writing (`libc-mountns2 readrace`). **Deviation:** the recorded path is the name
  at the open; a rename afterwards is not followed (the mount and the vnode stay right).
- **O_PATH.** Inside a namespace, `O_PATH` of a device, FIFO or socket is a descriptor that does not
  open it (Haiku's path-only descriptor, `vfs_open_vnode_path()`), as on Linux: opening `/dev/tty`
  with no controlling terminal is `EPERM`, a FIFO's open blocks. Only `stat` works on it; `read`,
  `write`, `ioctl`, `fcntl(F_SETFL)` and `fsync` are `EBADF`, and no file system hook ever sees it
  (PR #108 review: `F_SETFL` reached `devfs_set_flags()` with no cookie, a kernel crash). A regular
  file's `O_PATH` stays a read-only open (**deviation:** programs can read through it; Linux says
  `EBADF`).
- **Mount paths.** On a tmpfs (whose volume root's own path is `/`), a directory at the mount's root
  was named `<mount>/`, so names made relative to it got a double slash, which `pivot_root()` kept
  (`//newroot`); fixed.
- **The D-Bus proxy (R5 PR B).** Alpine's `xdg-dbus-proxy` 0.1.9 (with `dbus` 1.16.2, pinned in
  `flatpak.pins`) is what Flatpak puts between an app and the session bus. It runs outside the
  app's sandbox and exposes a filtered socket inside it at `/run/flatpak/bus`. Under `--filter`,
  only the names the app's `[Session Bus Policy]` allows answer; any other call gets
  `ServiceUnknown` (`renguin.flatpak.dbus_proxy`, `renguin.flatpak.session_bus`). The proxy filters
  names; it does not review what a reachable service does. A native service is a native helper
  (below), and the Manager marks such a right "not confined".
- **Flathub.** The Manager adds Flathub from its own copy of Flathub's `.flatpakrepo` (built into
  the Manager, pinned by SHA-256 as in the harness's layer), so the remote and Flathub's signing key
  do not depend on a download. Flathub is added by its URL, and its key goes to `ostree remote
  gpg-import --stdin` from that copy: no file is written where a sandboxed program granted the
  cache could swap it. The remote is accepted only with Flathub's key alone (fingerprint
  `6E5C05D979C76DAF93C081354184DD4D907A7CAE`), not expired; if Flathub is there already and its
  key is gone, the key is imported again. The key expires on 2027-06-14: the Manager's copy and
  the harness's pin need Flathub's new key before then. Apps are verified by flatpak and ostree as on Linux, through gpgme and GnuPG 2.4 (gpg,
  gpgconf, keyboxd, gpg-agent; pinned with the layer). Renga adds no trust of its own.
- **The Manager's Flatpak tab.** It shows an app's permissions as flatpak reports them, and states
  whether they are enforced: they are only when both "flatpak" and "flatpak_sandbox" are on.
  Before an install it shows the permissions the app asks for (`flatpak remote-info
  --show-metadata`) and asks first when any is marked "not confined". The marks fail closed (review
  of PR #116, round 3):
  - A file system grant is confined only if, with its links followed through the Linux root and
    Haiku's own tree, it lands inside the safe folders (`xdg-desktop`, `xdg-documents`,
    `xdg-download`, `xdg-music`, `xdg-pictures`, `xdg-public-share`, `xdg-templates`,
    `xdg-videos`, as the home has them, and their subfolders) or the app's own `~/.var/app/<id>`.
    Every other grant is marked, with where it leads and the best reason there is: the home
    (`~/config` holds the Renguin switches, so an app that can write it can switch its own sandbox
    off), the settings of unsandboxed Linux programs (`xdg-config`, `~/.config`, the shell's
    startup files: Chromium's native messaging hosts, git's hooks and the `linux` login shell run
    what is written there), the cache and `xdg-data`, `host`, `host-root`, `host-os`, `host-etc`,
    `/boot`, Haiku's `/system` and `/packages` (Renguin's tree falls through to them), the real
    buses and Wayland socket (`xdg-run`), the shared `/tmp`, `/var/tmp` and `/var`, `/run`, the Linux system's files, and anything else
    ("outside the safe folders").
  - The safe folders are found where Flatpak finds them: `~/.config/user-dirs.dirs`, read as GLib
    reads it (`$HOME` expanded, the quoted value), with the usual names as defaults. A safe folder
    counts only where it really is, its links followed: below the home, not the home itself, and
    not in `~/config` or a hidden name (`~/.config`, `~/.cache`, `~/.local`, a dotfile, another
    app's `~/.var/app/...`). Following links fails closed (more than 40 links, a link that cannot
    be read, any error): such a grant is marked.
  - A safe grant nested under another writable grant, not there yet, or below the app's own
    `~/.var/app/<id>`, is marked "can change": a link can take its place before Flatpak binds it.
    The real fix is to refuse such a bind where it is made (bubblewrap's bind through a link); that
    is a follow-up.
  - The other keys fail closed too (round 4): every socket (none is confined on Renga yet: Wayland,
    X11, PulseAudio, the buses, `ssh-auth`, `gpg-agent`, `cups`, `pcsc`), every device (`dri`
    too, as no render node has been reviewed), the features `devel`, `bluetooth` and `canbus`,
    `shared=ipc` (the host's System V IPC), and any key, value or section the Manager does not
    know. `multiarch`, `per-app-dev-shm`, `persistent` and `[Environment]` are not marked.
  - Renga's own servers, not yet reviewed for sandboxed clients: Wayland, X11, PulseAudio, the
    whole session or system bus (on Renga the session bus is the system bus too), named bus
    services through the proxy, and `org.freedesktop.Flatpak` (which starts programs on the host).
  - `shared=network` (one stack: the host's loopback, section 4.4), `devices=all`, and
    `devices=input` (no allowlist yet).
  An app without the runtime-directory grant sees neither the real bus nor the Wayland socket
  (`renguin.flatpak.runtime_hidden`). They are in the user's own runtime directory,
  `/boot/system/var/run/user/<uid>`, mode 0700, not in the shared `/tmp`
  (fix/xdg-runtime-private): a `/tmp` grant no longer reaches them, and another uid cannot connect
  (`wayland.runtime_private`). The servers and the `linux` command make and check it with one
  helper (`RuntimeDirectory.h`) and refuse one that is a link, someone else's, or writable by
  others (review of PR #121: its contents could be anyone's), walking its parents by descriptor
  without following links, and log why. A grant of a folder above it is marked like `xdg-run`.

  Switching "flatpak_sandbox" off asks first and turns the Settings tab's status line red. The tab
  runs flatpak as a separate program with its arguments, never through a shell.

### 4.4 PID, network, UTS, IPC and cgroup namespaces (R4)

**PID.**

- **Translated IDs.** Pids and thread IDs are translated everywhere they cross the namespace
  boundary. Haiku's thread IDs are global, so the namespace keeps its own numbering. The places:

  | Area | Calls and fields |
  | --- | --- |
  | Process calls | `getpid`, `getppid`, `gettid`, `kill`, `tgkill`, `tkill`, `wait*` |
  | Groups and sessions | `getpgid`, `setpgid`, `getsid` |
  | Tracing | `ptrace`, including `PTRACE_GETEVENTMSG` |
  | Other process calls | `pidfd_*`, `sched_*`, `prlimit` |
  | Thread creation | `set_tid_address`; the `CLONE_CHILD_SETTID` and `CLONE_PARENT_SETTID` values; `clone3`'s `set_tid` (refused without the capability) |
  | Futexes | PI-futex owner IDs and robust lists |
  | Sockets | `SO_PEERCRED`, `SCM_CREDENTIALS` |
  | Descriptors | `F_GETOWN`, `F_GETOWN_EX`, `F_SETOWN` |
  | Signals | `si_pid` |
  | Files | `/proc` |
- **Pids outside the namespace** do not exist (`ESRCH`).
  - `kill(-1)` reaches only the namespace's teams.
  - `kill(-pgrp)` reaches only the group's members inside the namespace. Today `process.cpp` passes
    -1 to Haiku's `send_signal`; R4 changes that.
- **Who joins.** `unshare(CLONE_NEWPID)` changes the namespace of the caller's later children only.
- **The first child is pid 1.**
  - When it dies, the namespace's other teams end with `SIGKILL`. Any later `fork()` in the
    namespace fails with `ENOMEM`.
  - Orphans in the namespace are re-parented to it, or to a nearer subreaper
    (`PR_SET_CHILD_SUBREAPER`).
  - Signals it has no handler for are not delivered to it from inside its namespace. `SIGKILL` and
    `SIGSTOP` from an ancestor namespace are delivered.
  - Haiku re-parents teams by its own rules. Re-parenting, and `wait*()` on adopted children,
    therefore need Renguin's own bookkeeping.
- **`/proc`** mounted in the namespace lists only its teams.

**As implemented (R4 PR A, `pidns.cpp`).**

- **Numbers.** Haiku's team and thread IDs stay the kernel's IDs. A namespace keeps a table from
  host IDs to its own numbers. A team made in a namespace gets a number there and in every
  namespace above it (Linux's one `upid` per level) in the fork hook, before it runs; the first is
  1. A thread gets its numbers when it is made (review fix round 2; a full namespace makes the
  thread clone fail with `EAGAIN`, never a TID of 0) and loses them when it exits. `clone()` of a
  thread returns the namespace's number (it returned the host's before round 2). A team's number stays after its exit until its parent waits
  for it through Renguin, or the parent is gone (Haiku drops a dead parent's zombies), so that
  `wait*()` and `SIGCHLD` can name it. In the first namespace a team's view is its host ID, as
  before.
- **Membership.** Which namespace a team is in and which its children are made in
  (`pid_for_children`) is a list keyed by team ID that holds references, as for user and mount
  namespaces; it survives an exec of a Linux program.
- **Creating one.** `unshare(CLONE_NEWPID)` needs `CAP_SYS_ADMIN` in the caller's user namespace
  (with `CLONE_NEWUSER` in the same call, the new one), changes only `pid_for_children`, and is
  allowed from a multi-threaded team (it implies no other flag). A second one before the first
  namespace's pid 1 exists is `EINVAL`, as is `CLONE_NEWPID` in `clone()` then. `clone()` and
  `clone3()` with `CLONE_NEWPID` make the child's namespace below the caller's
  `pid_for_children`, owned by the child's user namespace.
- **Limits.** 32 levels below the first (`ENOSPC` beyond, Linux's `MAX_PID_NS_LEVEL`); 16384
  namespaces in all and 1024 per owning user namespace, counted up the owner chain (`ENOSPC`);
  32768 numbers per namespace (Linux's `pid_max` default), threads included: `fork()` and thread
  creation fail with `EAGAIN` beyond. The tables are hashed by host ID and by number, and every
  entry is on its team's record (its own numbers and its threads') and its parent's, so a
  thread's exit, a team's death and a wait cost the same at any size (review fix round 2; the
  first round had lowered the cap to 4096 over linear lists).
- **Numbers are set aside before the fork (review fix round).** The parent reserves a number at
  every level and the child's membership before `_user_fork()`; the fork hook only fills them in
  and cannot fail, and what a failed fork did not take is given back. A fork is refused with
  `ENOMEM` when pid 1 of the namespace or of any namespace above it has exited, and with `EINTR`
  when the caller has `SIGKILL` pending (Linux's `copy_process()`). If the first fork after
  `unshare()` fails, the namespace stays ready for a pid 1 (Linux's `PIDNS_ADDING`) instead of
  being zapped.
- **When a dead team's numbers go (review fix round).** At its parent's wait through Renguin, or at
  once when nobody will wait: the parent is gone, native, or ignores `SIGCHLD` (`SIG_IGN` or
  `SA_NOCLDWAIT`), or the team never started (its fork failed after the hook: it is released
  still in `TEAM_STATE_BIRTH`; a team that ran goes through `TEAM_STATE_SHUTDOWN`). Before, they stayed
  until the parent died, and a parent ignoring `SIGCHLD` could use up its namespace.
- **`pid_for_children` (review fix round).** It is read and changed only under the namespaces'
  lock, and the old reference is put after the swap; `setns()` into a PID namespace needs a
  single-threaded caller (`EINVAL`), as for a user namespace (**deviation**: Linux allows it).
- **pid 1.** Its exit ends every team of the namespace and of those below it with `SIGKILL`
  (a team watcher on pid 1; the release of its team as a fallback), and a later `fork()` into the
  namespace fails with `ENOMEM` (Linux's `zap_pid_ns_processes()`). Signals sent from inside its
  namespace are dropped when it has no handler for them; `SIGKILL` and `SIGSTOP` from inside always
  are; from an ancestor namespace everything is delivered (`sig_task_ignored()`).
- **Where numbers are translated:** `getpid`, `gettid`, `getppid`, `getpgid`, `getpgrp`,
  `getsid`, `setpgid`, `kill`, `tgkill`, `tkill`, `rt_sigqueueinfo`, `rt_tgsigqueueinfo`, `wait4`
  and `waitid` (arguments, result, `si_pid`), `clone`'s result with `CLONE_PARENT_SETTID` and
  `CLONE_CHILD_SETTID`, thread creation's TIDs, `set_tid_address`, robust-list and PI-futex owner
  TIDs, the `si_pid` of every delivered signal, `SO_PEERCRED` and `SCM_CREDENTIALS`, and the pid
  argument of `sched_*`, `prlimit64`, `getpriority`, `setpriority` and `get_robust_list`
  (translated after the seccomp check, which sees the numbers as given, as Linux's filters do).
  `/proc`: numbers in paths, `self` and `thread-self`, the root listing, `task/`, and the pid
  fields of `stat` and `status`.
- **`/proc/<pid>/ns/pid` and `pid_for_children`** show `pid:[inode]`. `pid_for_children` is
  `ENOENT` until its namespace has a pid 1 (`pidns_for_children_get()`). nsfs inode numbers come
  from distinct ranges per kind, so they never collide: PID namespaces from `0xe0000000`, mount
  namespaces from `0xe8000000`, user namespaces from `0xf0000000`; the first PID namespace's is
  Linux's `PROC_PID_INIT_INO`.
- **`setns()` through `ns/pid`** needs `CAP_SYS_ADMIN` over the namespace's owner and in the
  caller's own user namespace (`EPERM`); it changes only `pid_for_children`, to the caller's
  namespace or one below it (`EINVAL` otherwise), as `pidns_install()`.
- **Confinement.** A team in a PID namespace is namespaced (rule 2.5): it cannot exec a native
  program, which would leave the namespace's bookkeeping.
- **Deviations (R4 PR A):**

  | Area | Renguin | Linux | Why |
  | --- | --- | --- | --- |
  | Which namespace a `proc` mount shows | The reader's | The mounter's | Renguin's `/proc` is generated per reader; a reader outside the namespace sees host IDs |
  | Orphans adopted by pid 1 | `getppid()` says 1, but pid 1 cannot `wait()` for them | pid 1 reaps them | Haiku re-parents orphans to the kernel team, which reaps them |
  | `PR_SET_CHILD_SUBREAPER` | Not offered | Re-parents to the subreaper | Same reason; deferred |
  | `clone3()` `set_tid` | `ENOSYS` (as before) | Chooses the numbers | Deferred (CRIU only) |
  | Not translated yet | `/proc/<pid>/fdinfo`; `F_GETOWN`/`F_SETOWN` have no owner to translate (accepted, never signalled) | Translated | R7 translated `ptrace` (its pids and `PTRACE_GETEVENTMSG`'s), `process_vm_*` and `capget()`'s pid |
  | `setns()` into a PID namespace | Single-threaded callers only (`EINVAL`) | Any thread | `pid_for_children` is the team's on Haiku; review fix round |
  | A parent that sets `SIG_IGN` for `SIGCHLD` after its child died | The number stays until the parent dies | Freed at the change | Renguin learns of a wait only through its own `wait*()` (review fix round covers the disposition at the child's death) |

- **Follow-ups (recorded by the review, not done in R4):** an `ATTACH`-level ptrace check
  with a dumpable flag for `pidfd_getfd()` (done in R7: section 5.1); running `zap_namespace()` outside the team
  watcher (it sends signals from `team_delete_team()`'s context today); the 31-bit team ID wrap,
  after which a dead entry's host ID could be reused.

- **Reuse (M-6).** FreeBSD's Linuxulator has no PID namespaces (`CLONE_NEWPID` is passed by
  unchecked; `unshare` and `setns` are `DUMMY()` stubs), and illumos zones filter global pids
  rather than give a zone its own numbering, so there was nothing MIT- or BSD-licensed to adapt.
  The semantics are Linux 6.1's (`kernel/pid_namespace.c`, `pid.c`, `signal.c`, `fork.c`,
  `nsproxy.c`); no code is copied.

**Network.**

- **Interfaces.** The namespace has a loopback interface and nothing else.
- **Socket families.**
  - Allowed: `AF_UNIX`, loopback `AF_INET` and `AF_INET6`, and `AF_NETLINK`. Netlink answers only
    about the namespace's interfaces.
  - Every other family fails with `EAFNOSUPPORT`.
  - Raw and packet sockets fail with `EPERM`. **Deviation:** on Linux, the namespace's owner holds
    `CAP_NET_RAW` in it and may open them. No target needs them inside a sandbox, and Haiku's raw
    sockets reach the real interfaces.
- **Device nodes.** Device nodes that reach the network stack directly (`/dev/net/*`, `/dev/tun`) are
  not available inside (section 6.2).
- **`AF_UNIX` names.** Abstract names belong to the network namespace, as on Linux. Path names
  follow the mount table.
- **Existing sockets.** A socket created before `unshare(CLONE_NEWNET)` keeps its original namespace.
- **Separate loopback.**
  - Loopback inside a namespace is separate from the host's. Renguin's sockets carry a namespace tag,
    and delivery across tags is refused.
  - If Haiku's stack cannot keep two loopbacks apart, the namespace gets `AF_UNIX` and `AF_NETLINK`
    only, and `AF_INET` fails with `EAFNOSUPPORT`.

**As implemented for network namespaces (R4 PR B, `simplens.cpp`, `net.cpp`; loopback ports
R5).** The model is "loopback only", enforced on addresses, not by a second stack: network
namespaces have no route off the host, and since R5 each has its own loopback ports. A program in
a namespace reaches over loopback only the TCP and UDP ports its own namespace bound, and a program
outside reaches none of a namespace's, so bubblewrap's `--unshare-net` gets Linux's answer for
Linux programs (native programs are not filtered: below).

- Interface lists (`SIOCGIFCONF`, the `SIOCGIF*` requests, netlink `RTM_GETLINK`, `RTM_GETADDR`,
  `RTM_GETROUTE`, hence `if_nameindex()` and `getifaddrs()`) show `lo` only.
- `bind()` to the unspecified address binds loopback; to a loopback address is allowed; to any
  other address fails with `EADDRNOTAVAIL`. `connect()`, `sendto()` and `sendmsg()` to a
  non-loopback address fail with `ENETUNREACH` (no route); the unspecified destination means
  loopback, as on Linux. Raw sockets fail with `EPERM`.
- A socket with no local address yet (unspecified, port 0) is bound to loopback port 0 before
  `listen()`, `connect()`, `sendto()` and `sendmsg()` (review fix round 2: the stack would bind the
  unspecified address, reachable from off the host). The checked addresses reach the stack from
  kernel memory (`socket_bind_kernel()`, `socket_connect_kernel()`, `socket_sendto_kernel()`,
  `socket_sendmsg_kernel()`, `socket_getsockname_kernel()`, private kernel entry points next to
  `socket.cpp`'s `common_*()`), never through the user stack, where another thread could change
  them between the check and the call (review fix round 2). Renguin's "no route" check after a
  datagram `connect()` (Linux's `ENETUNREACH`, undone by an `AF_UNSPEC` connect) is skipped inside
  a network namespace, where the local address is already loopback; elsewhere it reads the socket
  type and local address into kernel memory (`socket_getsockopt_kernel()`) and disconnects through
  `socket_connect_kernel()` (review fix round 3: before, a sibling thread could fake an unroutable
  socket and plant an off-host address as the disconnect's).
- **Loopback ports (R5).** Renguin keeps the (protocol, port) pairs each namespace's sockets bound
  on loopback: an explicit `bind()`, or loopback port 0 from the automatic bind before
  `listen()`, `connect()`, `sendto()` and `sendmsg()` (a table of 512, `net.cpp`). An entry holds
  a reference to the socket's descriptor and lives while it is open. Inside a namespace,
  `connect()`, `sendto()` and `sendmsg()` to a loopback port the namespace did not bind are
  `ECONNREFUSED`; outside, the same for a port a namespace bound. **Deviations:** Linux's
  `sendto()` of a datagram to a port nobody bound succeeds (the datagram is lost) and a UDP
  `connect()` succeeds; Renguin refuses both at once, which only tells the caller earlier. Two
  namespaces cannot bind the same port (one stack: `EADDRINUSE`), nor a namespace a port the host
  uses. When the table is full a new port is not entered, so the namespace's own peers cannot reach
  it (fails closed, a syslog line); a namespace has at most 1024 entries of the 4096 (room for
  browsers and servers), and a namespace that ends takes its entries with it, so that one later
  given its inode number finds none. A port is entered from one lookup of the descriptor (taken
  into the kernel's table), so a sibling's `dup2()` cannot pair one socket's port with another's
  lifetime. An
  entry is (namespace, address family, protocol, port): Haiku's stack keeps a port space per family
  (PR #108 review: without the family, binding `[::1]:P` inside opened the host's `127.0.0.1:P`).
  Native programs are not filtered.
- **bubblewrap's loopback (R5).** Inside a network namespace, netlink `RTM_NEWADDR` of loopback's
  own address (127.0.0.1/8, ::1/128) and `RTM_NEWLINK` that only brings `lo` up are acknowledged:
  that is what `lo` already is. Any other change stays `EPERM`. A netlink socket's port ID is the
  caller's process ID as the caller sees it (Linux's `netlink_autobind()`), inside a PID namespace
  too.
- Abstract `AF_UNIX` names carry the namespace's tag (`"\x01rn"`, the nsfs inode in hex, `":"`)
  after their null byte, so each namespace has its own abstract names; the tag is taken off again
  for the namespace's own names in `getsockname()`, `getpeername()`, `accept()` and
  `recvfrom()`. Every `bind()` is tagged, the autobind form (a null byte and five hex digits)
  included; outside a namespace, binding a name under the tag prefix is `EINVAL`. **Residual:** a
  destination in the autobind form is not tagged, so a socket the stack autobound (no tag) can be
  reached from any namespace by its random name. (Until R5, a team in the first namespace could
  also connect to a namespace's abstract name if it knew the tag; since R5, outside a namespace a
  destination under the tag prefix is `ECONNREFUSED`, as a `bind()` there is `EINVAL`.)
- **Limits, said plainly (deviations):**

  | Area | Renguin | Linux |
  | --- | --- | --- |
  | Loopback | One stack: per namespace ports by Renguin's table (R5); a port another namespace or the host bound is `ECONNREFUSED`, also for UDP `sendto()` and `connect()`; a port can be bound by one namespace at a time; native programs not filtered | A loopback of the namespace's own |
  | `lo` | Up from the start; `SIOCSIFFLAGS` not needed | Down until brought up |
  | Which namespace a rule follows | The calling team's | The socket's (a socket made before `unshare()` keeps the old one) |
  | Native programs | Not filtered | No native programs |
  | Abstract names | At most 95 bytes inside (`EINVAL` beyond): the tag takes 12 | 107 |
  | Raw sockets | `EPERM` | The owner holds `CAP_NET_RAW` |

  The loopback row is the one that matters for a sandbox: bubblewrap's `--unshare-net` keeps a
  sandboxed program from the network, from the host's abstract sockets (X11, D-Bus) and, since R5,
  from TCP and UDP services on the host's loopback. What R5 does not give is a second stack: ports
  are shared out, not duplicated (the row above).

**UTS.** The host name and domain name belong to the namespace. `sethostname()` inside it never
changes Haiku's.

- **As implemented (R4 PR B).** A new namespace copies its parent's names. `uname()` and
  `/proc/sys/kernel/hostname` and `domainname` show the caller's. `sethostname()` and
  `setdomainname()` take at most 64 bytes (`EINVAL`) and need `CAP_SYS_ADMIN` over the namespace's
  owner (`EPERM`); in the first namespace they fail with `EPERM` for every caller, root included
  (**deviation**: Haiku's name is changed in Haiku's preferences, not by a Linux program).

**IPC.**

- **Key spaces.** Each namespace has its own ID and key space for SysV message queues, semaphores and
  shared memory, and for POSIX message queues.
- **Every call that takes an ID** checks the namespace: `shmat`, `shmctl`, `semop`, `semctl`,
  `msgsnd`, `msgrcv`, `msgctl`. The `*_STAT` and `*_INFO` enumerations list only the namespace's
  objects.
- **Native objects.** Haiku's XSI tables are shared with native programs (ipc.cpp). Inside a
  namespace, Renguin keeps its own tables, so a confined team can never name a native program's
  object.
- **POSIX shared memory** follows `/dev/shm` in the mount table.
- **As implemented (R4 PR B).** Inside a namespace every System V object is the host's, made with
  `IPC_PRIVATE`, and the namespace keeps its own table from keys to IDs (`IPC_CREAT`, `IPC_EXCL`
  `EEXIST`, `ENOENT`). Every call that takes an ID fails with `EINVAL` for an object the caller's
  namespace does not own, and, outside any namespace, for every object a namespace owns.
  `IPC_STAT` shows the namespace's key; `IPC_RMID` drops the key. A key found again is checked as
  Linux does: a larger size or more semaphores than the object has is `EINVAL`, a permission its
  class lacks `EACCES`. The objects are indexed by ID, so the checks of `shmat()`, `semop()` and
  `msgsnd()` cost the same at any count (review fix round 2). When the namespace goes
  (`free_ipc_ns()`), a kernel thread removes its objects as the kernel team, which no permission
  check refuses (the team that put the last reference may be another user's); until each is gone
  its ID is refused (`EINVAL`) to every team (review fix round 2). The
  `*_STAT` and `*_INFO` enumerations stay `EINVAL`, as before. `unshare(CLONE_NEWIPC)` implies
  `CLONE_SYSVSEM` on Linux; Renguin keeps no per-process undo list, so that changes nothing.
  **Deviations:** POSIX message queues are still `ENOSYS` in Renguin, so there is nothing to key
  per namespace yet (when they come, they follow the `mqueue` mount); a native program can name a
  namespace's object by its ID (Haiku's IDs are global); IDs are not renumbered per namespace.

**cgroup.**

- `/proc/self/cgroup` shows the namespace's root as `/`.
- There is no controller behind it. Writes to controller files fail with `EPERM` or `ENOENT`, as an
  unprivileged user would see.
- **As implemented (R4 PR B).** `/proc/<pid>/cgroup` was already `0::/` for every team; the
  namespace adds `ns/cgroup` and `setns()`.

**Common to the four kinds (R4 PR B).**

- `unshare()`, `clone()` and `clone3()` with `CLONE_NEWUTS`, `CLONE_NEWIPC`, `CLONE_NEWNET` or
  `CLONE_NEWCGROUP` need `CAP_SYS_ADMIN` in the caller's user namespace (the new one with
  `CLONE_NEWUSER` in the same call), which owns the namespace. `unshare()` and `setns()` of these
  kinds need a single-threaded team (`EINVAL`; **deviation**: Linux changes the calling thread's
  only; Renguin's are the team's, read by its other threads without a lock, the hazard the PR A
  review found for `pid_for_children`). A thread clone with any `CLONE_NEW*` flag fails with `EINVAL`
  (**deviation**: Linux gives such a thread namespaces of its own; Haiku's threads share their
  team's). `clone()` with `CLONE_NEWIPC | CLONE_SYSVSEM` fails with `EINVAL`, as on Linux.
- `setns()` through `/proc/<pid>/ns/uts`, `ipc`, `net`, `cgroup`: the type, if given, must match
  (`EINVAL`); the caller needs `CAP_SYS_ADMIN` over the namespace's owner and in its own user
  namespace (`EPERM`).
- Limits: 1024 namespaces of each kind per owning user namespace, counted up the owner chain, and
  (review fix round 2) per host user at the top, as Linux charges the user in the initial user
  namespace; 16384 of the four kinds together (`ENOSPC`). System V objects in IPC namespaces:
  4096 per namespace and 16384 per host user across all namespaces (`ENOSPC`), counted before
  the object is made.
- `unshare()` makes the UTS, IPC, network and cgroup namespaces before it changes the user, mount
  and PID namespaces, and installs them last, so a refusal of theirs changes nothing (review fix
  round 2).
- nsfs inodes: dynamic ones from `0xd8000000` (below the PID, mount and user ranges); the first
  ones are Linux's `PROC_UTS_INIT_INO`, `PROC_IPC_INIT_INO`, `PROC_CGROUP_INIT_INO`, and
  `0xeffffff9` for the first network namespace (dynamic on Linux).
- A team in any of them is namespaced (rule 2.5): no native exec.
- Reuse (M-6): FreeBSD's Linuxulator has none of these; FreeBSD jails' host name and System V IPC
  separation and VNET are the closest designs (BSD-2-Clause), but their code is built on prisons
  and vnets. Nothing is imported; Linux 6.1 for semantics only.

### 4.5 Process descriptors (R4, with `F-69`)

Process descriptors (pidfds) are one kernel object, shared by native programs (`<sys/pidfd.h>` in
libroot, roadmap `F-69`, decision A-8) and Linux programs (Renguin's `pidfd_open` 434,
`pidfd_send_signal` 424, `pidfd_getfd` 438, `waitid(P_PIDFD)`, `CLONE_PIDFD`).

- **The object** (`src/system/kernel/events/pidfd.cpp`) is a descriptor type of its own that
  keeps a team ID and an "exited" state, modelled on FreeBSD's procdesc
  (`sys/kern/sys_procdesc.c`, BSD-2-Clause; no code copied, and procdesc's `pdfork()`,
  `PD_DAEMON` and kill-on-last-close are left out because they are not Linux's semantics). A team
  watcher marks it exited when the team is deleted; `select()` also looks the team up, so it is
  readable from the moment the team has left the team table. It is readable (`poll`, `select`,
  epoll) once the team has exited, before and after the wait; `read()` and `write()` are `EINVAL`.
- **Never another team.** A descriptor names one team ID and records the team's exit itself, and
  Haiku does not reuse team IDs before its 31-bit counter wraps.
- **`pidfd_open(pid, flags)`:** flags 0 or `PIDFD_NONBLOCK`; always close-on-exec. A thread that
  leads no group is `EINVAL` (Linux 6.1), a pid that does not exist `ESRCH`. A child of the caller
  that has exited and is not waited for gives a descriptor that is already readable, as does
  `CLONE_PIDFD` for a child that exited at once (review fix round). **Deviation:** another
  team's zombie is `ESRCH` (Haiku keeps zombies per parent). For a Linux program
  the pid is a number of its PID namespace.
- **`pidfd_send_signal()`:** flags must be 0. With a siginfo, `si_signo` must be the signal, and
  another team may only be sent a code a user may send (Linux: negative and not `SI_TKILL`;
  native: `SI_QUEUE` or negative), else `EPERM`. `ESRCH` once the team has exited. Permission as
  `kill()`. Inside a PID namespace, pid 1's protection (section 4.4) applies, and a descriptor of
  a team the caller's namespace cannot see is `EINVAL` (Linux's `access_pidfd_pidns()`).
- **`pidfd_getfd()`:** flags must be 0; the new descriptor shares the open file description and is
  close-on-exec. Who may: native callers, root or the user of all of the team's IDs (Haiku's rule
  for who may debug whom, in place of Linux's `PTRACE_MODE_ATTACH_REALCREDS`); Linux programs,
  section 5.1's attach check since R7 (`renguin_ptrace_may_access()`, Yama's scope included), so
  never a native team. The kernel team's descriptors are never given (`EPERM`). The check runs again after the
  descriptor has been taken from the team's table, so a team that changes its credentials or
  executes a native program in between is `EPERM` (review fix round).
- **`waitid(P_PIDFD)`** waits for the descriptor's team when it is the caller's child (`ECHILD`
  otherwise); on an `O_NONBLOCK` descriptor a child that has not changed state is `EAGAIN`
  (Linux 5.10).
- **`CLONE_PIDFD`:** `clone()` writes the descriptor where `parent_tid` points (so
  `CLONE_PARENT_SETTID` with it is `EINVAL`), `clone3()` to `args.pidfd`; the address is written
  before the child exists, so a bad one fails the call without a child. With `CLONE_THREAD` or
  `CLONE_DETACHED` it is `EINVAL` (Linux 6.1; 6.9's `PIDFD_THREAD` is not offered).
- **Deviations:**

  | Area | Renga | Linux | Why |
  | --- | --- | --- | --- |
  | `pidfd_getpid()` after the wait | The team ID | `ESRCH` | Haiku cannot tell a waited-for team from a zombie; the ID never names another team |
  | `/proc/<pid>/fdinfo/<pidfd>` | Not offered | `Pid:` line | Renguin has no `fdinfo` yet; glibc 2.39's `pidfd_getpid()` reads it (native programs use libroot's) |
  | 6.9+ pidfs flags (`PIDFD_THREAD`, `PIDFD_SIGNAL_*`), `POLLHUP` after the wait | `EINVAL`; `POLLIN` only | Offered | Renguin reports Linux 6.1 |

### 4.6 /sys and uevents (R8)

`/sys` is generated by Renguin (`sysfs.cpp`, through procfs.cpp's descriptors and path hooks) and is
read-only for every team, root included. It is not a namespace and not a mount: it is the same for every
Linux team outside a mount namespace.

**What it shows.**

| Path | Content | Source |
| --- | --- | --- |
| `class/input`, `devices/virtual/input/input<N>` | name, phys, uniq, id, capabilities, properties, modalias, uevent; `event<N>` with dev and uevent | The gamepad core's pads (hardware pads and uinput devices, `/dev/input/event<N>`) |
| `class/net`, `devices/virtual/net/<if>` | address, flags, ifindex, mtu, type, operstate, carrier, uevent | The interfaces `NETLINK_ROUTE` already shows (`lo`, `eth<N>`) |
| `class/sound`, `devices/virtual/sound/card<N>` | id (the multi-audio driver's name), number | Haiku's multi-audio nodes |
| `bus/usb/devices`, `devices/usb/<name>` | idVendor, idProduct, bcd and class fields, busnum, devnum, devpath, speed, the 18-byte device descriptor, uevent | The USB stack's tree |
| `devices/system/cpu` | online, possible, present, kernel_max, `cpu<N>`, topology | The scheduler's CPU count |
| `dev/char` | `<major>:<minor>` links to the input event nodes | stat() of the nodes |
| `class/video4linux`, `block`, `dev/block` | empty | (V4L2 comes with R11) |

**No-leak rule.** `/sys` shows nothing a Linux program would not see on Linux about the same devices,
and nothing about the host that Linux has no place for: no Haiku node paths (`/dev/net/<driver>/<n>`,
`/dev/audio/hmulti/...`), driver names only where Linux shows a short card id, no Haiku versions or
settings, no USB string descriptors (serial numbers are host identifiers; reading them would also mean
device I/O per read). An input pad's `uniq` is shown as Linux shows it (the driver's value, often empty).
A new attribute is added only when a named program reads it.

**Uevents.** `NETLINK_KOBJECT_UEVENT` sockets get Renguin's hot-plug events: input pads (add and remove of
`input<N>` and `event<N>`), USB devices, and sound cards (compared again a second after each USB
change). Group 1 carries the kernel's format from port 0; group 4 the same (libudev-zero's rebroadcast
group); group 2 udevd's "libudev" format with the `ID_INPUT*` properties udevd's input_id builtin adds,
with the kernel's credentials (uid 0) for `SO_PASSCRED`. What a program sends on a uevent socket is
dropped: only Renguin sends uevents. Sockets in several groups learn the lowest one as the source.

**Limits (PR #99 review).** Strings a program chooses (a uinput pad's name, phys and uniq) have their
control characters replaced by `?` in uevent text, so they cannot add variables to the uevent file or to
the messages, which carry the kernel's credentials. Teams in a network namespace of their own get no
uevents (Linux sends them only to the initial network namespace; R4 PR B review fix round 3: a uevent
socket made inside a network namespace is marked so and gets none, libc-sysfs `netns`). At most 256
uevents wait for the sending thread; more are dropped and counted. The netlink table has 256 sockets and one team may hold 32, so no team can take
`NETLINK_ROUTE` from the others; a socket is made only after its slot is reserved. /sys USB attributes
come from a list the USB stack's notify hooks keep, with each device descriptor copied while the device
is there.

**Deviations from Linux.**

| Linux | Renguin | Why |
| --- | --- | --- |
| Device numbers 13:64+N for evdev | Haiku's devfs node number, split as glibc splits a `dev_t` | stat() and `/sys` then always agree without a second table; programs compare, they do not decode |
| Hardware pads under their USB or Bluetooth device | All pads under `devices/virtual/input` | The gamepad core does not record the parent device |
| `bus/usb` with interfaces, drivers, string descriptors, usbfs nodes | Devices only, no strings, no `/dev/bus/usb` | Device I/O per read; usbfs is not offered |
| `devnum` the USB address | Renga's number for the device (1-127) | The stack does not expose the address |
| uevent attributes writable by root (`udevadm trigger`) | Read-only | Nothing in Renguin acts on them |
| Socket filters (`SO_ATTACH_FILTER`) on uevent sockets | Accepted, not applied | libudev filters again in user space |
| fstatfs() of `/sys` says `SYSFS_MAGIC` | procfs's magic | procfs.cpp answers for both |
| `/sys` inside a mount namespace is a sysfs mount | The namespace root's own `/sys` (empty in the roots) | No sysfs mount type in the mount table yet (deferred; Steam's pressure-vessel and Flatpak bind it) |
| udevd writes `/run/udev/data` (properties for enumerated devices) | No database; properties come from the uevent files, `ID_INPUT*` only in group 2 messages | No udevd; SDL falls back to the capabilities files |

## 5. ptrace (R7)

Implemented in batch 17 (R7): `ptrace.cpp` in Renguin, `process_vm.cpp` and a `signal_delivery` hook
in the kernel. The tests are `libc-ptrace`, `ladder.gdb`, `ladder.strace` (renguin_test) and
`process_vm_test` (posix_compat).

### 5.1 Who may trace

One function decides, `renguin_ptrace_may_access()` (Linux's `__ptrace_may_access()` with Yama), for
every way into another team:

- `PTRACE_ATTACH`, `PTRACE_SEIZE`, `/proc/<pid>/mem`, `process_vm_readv` and `process_vm_writev`,
  and `pidfd_getfd` (attach modes; `pidfd_getfd` checks again once the descriptor is taken);
- the `/proc` files of another team that Linux guards with `PTRACE_MODE_READ_FSCREDS` (read mode,
  `renguin_may_read_team()`).

The conditions, in order:

- **Never the kernel team, never a native team.** A team that does not run a Linux program cannot
  be traced, read or written by a Linux team, whatever its credentials (`EPERM`). Neither can a team
  that has a native debugger installed.
- **Confined callers stay in their PID namespace.** A caller with a seccomp mode, `no_new_privs` or
  any namespace other than the first reaches only teams its own PID namespace numbers. The numbers
  of all these calls go through R4's translation first, so a team outside is already `ESRCH`; the
  check catches what a descriptor (`pidfd_getfd`) names.
- **Filters.** A caller with a seccomp mode reaches only a team every thread of which has a filter
  chain that descends from the caller's own (the same chain, or more filters on it). A filtered
  tracer cannot drive the system calls of a team with fewer filters.
- **Credentials and dumpability.** The caller's IDs (the real ones for `REALCREDS`: `ptrace`,
  `process_vm_*`, `pidfd_getfd`; the effective ones for `FSCREDS`: `/proc`) must be the target's
  real, effective and saved user and group IDs, and the target must be dumpable
  (`PR_SET_DUMPABLE`; a set-uid or set-gid program is not), unless the caller holds
  `CAP_SYS_PTRACE` over the target's user namespace.
- **Set-uid programs (attach modes).** A team running a set-uid or set-gid program (`AT_SECURE`) is
  refused even to a caller with `CAP_SYS_PTRACE`. This is a **deviation**, stricter than Linux.
- **Attach scope (attach modes).** Yama's `ptrace_scope` 1, `YAMA_SCOPE_RELATIONAL`: the target is
  a descendant of the caller, or named it (or an ancestor of it) with `PR_SET_PTRACER`, or allowed
  anyone with `PR_SET_PTRACER_ANY`, or the caller holds `CAP_SYS_PTRACE` over the target's user
  namespace. The switch "ptrace_restricted" (Renguin Manager, on by default) turns this off
  (scope 0); `/proc/sys/kernel/yama/ptrace_scope` shows it. Read modes are not limited by it.
- **`PTRACE_TRACEME`** makes the parent the tracer, if the parent is a Linux team, with the rules
  above in reverse, the parent as the caller (Linux's `cap_ptrace_traceme()`, with Renga's own
  rules): never a set-uid program; the parent of the same user on every ID of the team, and the
  team dumpable, unless the parent has `CAP_SYS_PTRACE`; a filtered parent only of a team at least
  as filtered.
- **Exec against attach.** An exec holds its team's credentials lock (Linux's
  `cred_guard_mutex`) from the decision whether the team is traced through the commit of its
  credentials and data; `ATTACH`, `SEIZE` and `TRACEME` hold it around the check and the new
  record. A set-uid program found traced after the commit is killed (belt and braces).
- **Dumpability.** A team is not dumpable after an exec of a set-uid program, of a program its
  user may not read (`would_dump()`), and after any change of its user or group IDs (`setuid()`,
  `setresuid()`, `setgid()`, `setresgid()`; Linux's `commit_creds()`), until its next exec of a
  plain program. `capset()` cannot raise the permitted set, so it never clears it.

A Linux program runs as a normal user by default (the switch "linux_user"), with no capabilities;
only `RENGUIN_ROOT=1` (`linux --root`, the root's `sudo`) gives `CAP_SYS_PTRACE`.

A traced team's `execve` ignores set-uid and set-gid bits (Linux's `LSM_UNSAFE_PTRACE`).

### 5.2 What a tracer can do

- **Requests.** `TRACEME`, `ATTACH`, `SEIZE`, `INTERRUPT`, `PEEKTEXT`, `PEEKDATA`, `PEEKUSER`,
  `POKETEXT`, `POKEDATA`, `POKEUSER`, `GETREGS`, `SETREGS`, `GETFPREGS`, `SETFPREGS`, `GETREGSET` and
  `SETREGSET` (`NT_PRSTATUS`, `NT_PRFPREG`, `NT_X86_XSTATE`; `NT_PRXFPREG` for i386 tracees),
  `GETSIGINFO`, `SETSIGINFO`, `SYSCALL`, `SINGLESTEP`, `CONT`, `DETACH`, `KILL`, `LISTEN`,
  `GETEVENTMSG`, `SETOPTIONS`, `ARCH_PRCTL`, `GET_SYSCALL_INFO` and `GET_THREAD_AREA` (R13b PR 5).
  Others are `EIO`.
- **Options.** `TRACESYSGOOD`, `TRACEFORK`, `TRACEVFORK`, `TRACEVFORKDONE`, `TRACECLONE`,
  `TRACEEXEC`, `TRACEEXIT`, `TRACESECCOMP`, `EXITKILL`. `SUSPEND_SECCOMP` is `EINVAL`, as on a
  kernel without checkpoint/restore.
- **Stops.** Signal-delivery-stops come from the kernel's `signal_delivery` hook in
  `handle_signals()`, which offers each dequeued signal but `SIGKILL` and the kernel's own thread
  signals. A breakpoint (`int3`) and a single step arrive as `SIGTRAP` this way (`SI_KERNEL` and
  `TRAP_TRACE`). Syscall-enter-stops come before the seccomp check (rule 2.2), so a changed call is
  what the filters see; syscall-exit-stops at the end of the call. `SECCOMP_RET_TRACE` with
  `TRACESECCOMP` stops with `PTRACE_EVENT_SECCOMP`; afterwards the filters run again for the call
  the tracer left (Linux 4.8's `recheck_after_trace`; a second `TRACE` lets it run). Without such a
  tracer `TRACE` is `ENOSYS` (section 3.5).
- **Wait.** The tracer's `wait4` and `waitid` report its tracees' stops and ends with Linux's status
  encoding, together with its children's. A tracee's end reaches a tracer that is not its parent;
  the parent reaps the team as before. A tracer that ends detaches its tracees, or kills them with
  `EXITKILL`.

**Memory.** The target's pages are reached through the target's own address space, wired one page
at a time (`vm_wire_page_etc()` with `VM_WIRE_DEBUGGER`, `process_vm.cpp`), never through the
caller's. This covers `PEEK*`/`POKE*`, `/proc/<pid>/mem` and `process_vm_*`.

- **The image checked.** Every access names the exec generation of the target's address space
  that its permission check was made for (taken before the check); the kernel bumps it at an
  exec's point of no return and again once the new image, its credentials and its personality
  are the team's, and `vm_wire_page_etc()` compares it under the address space lock. An
  `/proc/<pid>/mem` descriptor opened before an exec (Mempodipper: a set-uid or native program)
  and a `PEEK`/`POKE` or `process_vm_*` call racing an exec reach nothing of the new image
  (`EIO`, `ESRCH` for `process_vm_*`).

- **The kernel-only window.** The range of `Team::kernel_only_base` (PR #101, the scratch areas) is
  refused before any page is wired, and its areas (`B_KERNEL_AREA`) are refused again by
  `vm_wire_page_etc()`: `process_vm_*` `EFAULT`, `PEEK*`/`POKE*` and `/proc/<pid>/mem` `EIO`. These
  copies do not pass the caller's `user_memcpy()` guard, so the check is their own.
- **Forced writes.** `POKE*` and `/proc/<pid>/mem` follow Linux's `FOLL_FORCE`: a write to a
  private mapping without write permission copies that page into the area's own cache
  (copy-on-write) and leaves the area's protection, and the page's, as they were. If the area's
  cache is another area's source (a fork shares a read-only area's cache with the child), the
  area first gets a private cache of its own, as `vm_set_area_protection()` does, so the write
  never shows in the child. A shared mapping,
  or a file mapping with no private cache, is not written (`EIO`). `process_vm_writev` never forces
  (`EFAULT`). Nothing changes the protection of an area: Haiku's
  `BreakpointManager::WriteMemory()`, which makes the whole area writable while it copies, is not
  used.

**Registers.** The tracer reads and writes the stopped thread's user iframe and its saved FPU state
(`Thread::arch_info.user_fpu_state`) under the lock the tracee leaves its stop under.

- The instruction pointer and the FS and GS bases must be user addresses (`EIO`); only user flags
  can be set; `cs` and `ss` show Linux's 64-bit selectors (`0x33`, `0x2b`) and cannot be changed:
  since R13b PR 5 a write of any other value is `EIO` (before, it was ignored).
- **i386 tracees (R13b PR 5).** A 64-bit tracer sees an i386 thread as Linux shows a compat task:
  `GETREGS`, `PEEKUSER` and `POKEUSER` through the x86-64 `struct user_regs_struct` with the 32-bit
  values zero-extended (r8-r15 0, `orig_rax` sign-extended); `GETREGSET` through the i386 regsets
  (`NT_PRSTATUS` the 68-byte i386 `user_regs_struct`, `NT_PRFPREG` the 108-byte FSAVE image,
  `NT_PRXFPREG` the FXSAVE image). Selectors are Linux's numbers: `cs` `0x23` and `ss`, `ds`, `es`
  `0x2b` for Haiku's 32-bit code and user data segments, a GDT TLS entry's (12-14) or an LDT
  entry's as they are; `fs_base` and `gs_base` are the bases of the TLS entries FS and GS name
  (0 for an LDT selector). `GET_THREAD_AREA` reads one of its TLS entries. The checks:
  - `cs` and `ss` must stay what they are (`EIO`): a tracer cannot turn an i386 thread into a
    64-bit one or the other way. The call's ABI is recorded at entry
    (`renguin_thread::i386_call`) and is what seccomp checks and what runs either way; refusing the
    write also keeps the register view and the code that runs in step. `libc-ptrace-i386`
    (`cs_seccomp`, `cs_seccomp64`) checks both directions under a filter.
  - The instruction pointer lies below 4 GiB (`EIO`).
  - DS, ES, FS and GS: the value the thread has, null, or with RPL 3 the user data segment or one of
    the thread's own GDT TLS entries in use (`EIO` otherwise). A new LDT selector is refused: the
    check would read another team's LDT, which Renguin does not do (follow-up (c) of the #133
    review). The thread loads the new selectors itself when it leaves the stop, through
    `x86_ia32_set_selectors()`, which checks them again with its team's LDT on the CPU.
  - r8-r15, `fs_base` and `gs_base` are not written (the selectors decide the bases).
  `libc-ptrace-i386` (`regs64`, `regset32`, `peekuser`, `thread_area`, `refused`, `setregs`) checks
  the views and each refusal.
- `SETFPREGS` and `SETREGSET` refuse MXCSR bits the CPU lacks (`EINVAL`, as Linux's
  `xfpregs_set()`) and go through the kernel's `x86_sanitize_user_fpu_state()`.
- The thread returns through IRET.

**Native debuggers** keep using Haiku's debugger interface; a team with one installed cannot be
ptraced.

### 5.3 Deviations from Linux

| Linux | Renguin | Why |
| --- | --- | --- |
| A tracer is a thread; other threads of its process get `ESRCH` | A tracer is a team: any of its threads may operate on its tracees | Haiku's wait is per team; gdb and strace use one thread |
| `CAP_SYS_PTRACE` may attach to a set-uid program | Refused | Stricter on purpose (5.1) |
| A confined tracer: no rule | Only inside its PID namespace, and only to a team with its filter chain or more | Renguin's sandbox rules (5.1) |
| `ATTACH`'s `SIGSTOP` goes to the thread group | To the attached thread | So the thread that was attached reports the stop |
| A group-stop stops every thread and notifies the parent | It stops the traced thread for its tracer only | Haiku's job-control stop is not used for a traced thread |
| `LISTEN` wakes at once for `SIGCONT` | Looks for `SIGCONT` every 50 ms | A wait that any signal interrupts would spin |
| The real parent may reap a traced child only after the tracer has | The parent reaps it when it ends; the tracer gets its own report | Haiku's zombies are the parent's |
| `SETSIGINFO` changes what the handler receives | Changes what `GETSIGINFO` reads back; the handler gets the original | The signal is Haiku's own object |
| `vfork()` waits for the child; `VFORK_DONE` when it execs or exits | `VFORK_DONE` follows the `VFORK` event at once | Renguin's `vfork()` is a `fork()` |
| Hardware breakpoints and watchpoints (`u_debugreg`) | `DR0`-`DR3` and `DR6` are kept; enabling one in `DR7` is `EIO` | Not offered yet; gdb uses software breakpoints and watchpoints then |
| `NT_X86_XSTATE` has every enabled component | x87, SSE and AVX (`xcr0` reported as such) | AVX-512 and later components are not converted from Haiku's compacted save area |
| `PTRACE_EVENT_EXIT` also for deaths by signal | Only for `exit` and `exit_group` | Haiku ends such teams outside the personality |
| `SETREGS` takes a kernel instruction pointer (the tracee faults later) | `EIO` | IRET from ring 0 must not fault in the kernel |
| `POKEUSER` of a kernel address into `DR0`-`DR3` is `EINVAL` | `EIO` | The debug registers are not offered (above) |
| A program its user may execute but not read runs, not dumpable | Does not run | Haiku loads a program by reading it |
| `PEEKSIGINFO`, `GETSIGMASK`, `SETSIGMASK`, `SECCOMP_GET_FILTER` | `EIO` | Not needed by gdb or strace yet |
| A tracer may change `cs` (and `ss`) between the 32-bit and 64-bit user segments | `EIO` (R13b PR 5) | The ABI of a team is its image's class; the call's ABI is recorded at entry, so seccomp would not be fooled either way, but the views stay simple. `libc-ptrace-i386` (`cs_seccomp`, `cs_seccomp64`) |
| `SETREGS` of an i386 tracee takes any selector with RPL 3, and an instruction pointer above 4 GiB (the return faults) | `EIO` unless the selector is in use by the thread (an unchanged LDT selector included); an `eip` above 4 GiB is `EIO` | Every selector the kernel loads in ring 0 is checked first (section 6.1); no new LDT selector, so that no other team's LDT is read (R13b PR 5) |
| `fs_base` and `gs_base` of an i386 tracee: any segment's base | A GDT TLS entry's base; 0 for an LDT selector | No reader of another team's LDT (R13b PR 5) |
| `SET_THREAD_AREA` on a tracee | `EIO` | Not needed by gdb or strace; the tracee's entries change only through its own calls (R13b PR 5) |

**Follow-ups (PR #103 review):** native `process_vm_readv()` on a Linux target does not yet
honour its `PR_SET_DUMPABLE` (it needs a personality hook; native callers follow Haiku's rule,
root or the same user); a signal the tracer injects is matched by its number only
(`inject_signal`), so a second signal of the same number queued meanwhile passes without a stop;
`SA_ONESHOT`'s reset happens before the signal-delivery-stop, so a suppressed one-shot signal
still resets its handler.

## 6. Escape routes, and what closes each

### 6.1 Ways into the kernel

**Haiku's native system calls.**

- A Linux thread's `syscall` instruction always takes the foreign path.
- This holds because the foreign-ABI flag is per thread and is set at exec.
- So no Haiku call is reachable by number.

**32-bit entries.** R13a (PR #72) closed these.

- **The hole, before R13a.** It was live for every program, native or Linux:
  - The GDT always has a DPL-3 32-bit code segment, because `STAR` needs one (descriptors.cpp).
  - `IA32_MSR_CSTAR` was set only in kernels built with `_COMPAT_MODE` (64/syscalls.cpp).
  - So on AMD processors, a far transfer to that segment followed by `syscall` entered ring 0 at
    whatever `CSTAR` held. QEMU with KVM on an AMD host showed a double fault and the kernel
    debugger. On Intel the same sequence raises `#UD`.
- **`CSTAR` now.** In every build, `CSTAR` points at a stub that fails closed. The stub:
  - takes the user interrupt path as a `#GP`;
  - returns with IRET;
  - reads nothing from user memory.
- **`int 0x80`** stays a `#GP`.
- **`sysenter`** stays unarmed.
- **Every compat entry built later** checks the foreign-ABI flag first. R13b will route Linux threads
  to an i386 table through the same seccomp check, with `AUDIT_ARCH_I386`. Until then, every 32-bit
  entry ends in a fault.
- **Signal return.** R13a also found that native `sigreturn` accepted any `cs` and `ss` from the
  signal context, including the kernel's code segment: a return to ring 0. Now:
  - native `sigreturn` and Renguin's `rt_sigreturn` accept only the two user code segments, the
    32-bit one with a 32-bit instruction pointer, as Linux; `ss` is always the user data segment;
  - both, and the native debugger's register writes, also check the instruction pointer (a
    canonical user address) and make the FPU state safe to load (MXCSR, XSAVE header).

  Any later change to these paths must keep that.
- **`modify_ldt`** stays refused for 64-bit programs. A register write sets `cs` only to one of the
  two user code segments, the 32-bit one with a 32-bit instruction pointer, as Linux.
- **i386 segments (R13b PR 4).** An i386 program has three GDT TLS entries per thread
  (`set_thread_area`, entries 12-14 as on x86-64 Linux) and an LDT per process (`modify_ldt`, 8192
  entries). The kernel keeps them (`arch/x86/64/ia32_segments.cpp`): one GDT per CPU, whose TLS entries
  and LDT descriptor the context switch loads for the i386 thread it switches to, with that thread's DS,
  ES, FS and GS (DS and ES saved and checked as FS and GS since the review of #133; before, they were
  reset to the user data segment at every switch), and empties (the user data segment in DS and ES,
  null FS and GS, no TLS entry, no LDT) for any other thread after one. Native and
  64-bit threads switching among themselves only test two flags.
  - Only present, 32-bit, writable data segments of DPL 3 are taken (`x86_ia32_descriptor_valid()`,
    checked by the kernel whatever Renguin passes): no call gate or other system descriptor, no DPL 0-2,
    no code (so no LDT or TLS selector can ever be in CS), no 64-bit (L bit) or 16-bit segment (a 16-bit
    stack segment would need Linux's espfix), no read-only or not-present one. Base and limit are 32-bit
    fields, below 4 GiB.
  - An entry, once in use, never becomes unloadable again: clearing it installs a one-byte writable
    data segment at address 0 (read back as empty; which entries were cleared is kept beside them, so a
    descriptor the program writes never reads back as empty, review of #133), so a selector the program
    loaded (in SS, too) stays loadable. Haiku has no fixup for a fault of IRET or of a selector load in ring 0; with this rule the
    kernel never takes one. Linux instead lets IRET fault and kills the program with `SIGSEGV`
    (`i386-tls` and `i386-ldt`, `stack`, accept both).
  - Every selector the kernel loads (DS, ES, FS and GS; the switch, `sigreturn`, signal delivery,
    `set_thread_area`) is checked first: null, the user data segment, one of the thread's TLS entries
    in use, or an LDT entry of its team in use. Check and load run with interrupts disabled, after the
    CPU has loaded the team's current LDT (review of #133). GS is loaded between two `SWAPGS`, so the
    kernel's GS base is never lost.
  - Inside that `SWAPGS` pair the active GS base is the user's. Maskable interrupts are off, but an
    NMI or a machine check (vectors 2 and 18) taken there runs its handler on the user GS base, which
    the common entry path does not correct (it chooses `SWAPGS` by the saved CS). Both vectors panic
    today, so the effect is a worse panic (possibly a triple fault, without the kernel debugger). If
    NMIs are ever used (a watchdog, profiling), those vectors need paranoid GS handling that reads
    `MSR_GS_BASE` (review of #133, note 2).
  - The LDT is allocated whole (64 KiB) at a team's first `modify_ldt` and installed on every CPU
    running one of its threads (`call_all_cpus_sync()`) before that call, or any other thread's
    `modify_ldt`, writes an entry and returns: one lock serializes all LDT changes (review of #133;
    before, a thread that lost the race to create the LDT could return and load its new entry, in
    ring 0 at `rt_sigreturn`, on a CPU without the LDT: a #GP inside the `SWAPGS` pair). It is never
    replaced while the team lives, copied at `fork`, dropped at `exec` and when the team goes. A CPU loads only the LDT of the
    team of the i386 thread it runs, so no team's descriptors (or a freed LDT) are reachable from
    another team or a native thread.
- **Tests.** R13a's regression tests try each entry, from a Linux team and from a native one.

**Other traps** (`int3`, `ud2`, page faults, and `int` with any other vector) end in signals, or in
a return to the program. They never end in a handler that does work for it.

**The vDSO and the commpage.** Renguin maps Haiku's commpage, which holds native stubs, and the vDSO.
Both are mapped read and execute only.

- Their functions (`clock_gettime`, `gettimeofday`, `time`, `getcpu`) run in user mode and read the
  clock. They are not system calls, so seccomp does not see them, the same as on Linux.
- If a Linux thread runs a native stub's `syscall` instruction, it still takes the foreign path.
- Neither page is ever writable from user mode, including through ptrace (section 5.2).

**Restarted calls.** `x86_restart_syscall` moves the instruction pointer back by 2. A restarted call
therefore runs again from user mode and goes through the filter again. Restarting is not a bypass.

- **Deviation:** Renguin re-issues the original call number. Linux uses `restart_syscall` (219) for
  calls that restart with a restart block. A filter that allows the original call but not 219 can
  behave differently. R1c tests both directions (`libc-seccomp-tsync`, `restart_block`).
  - A filter that refuses only 219 makes Linux's restarted `nanosleep` fail. Renguin's restarted
    call goes on sleeping.
  - A filter that refuses `nanosleep`, set by `TSYNC` during the sleep, lets Linux's restart (219)
    run. It refuses Renguin's.

  No target is known to depend on either case, so the deviation stays. Restarting is still not a
  bypass: the reissued call goes through the filter (`trap_restart`).
- The saved restart parameters are tied to the call that set them, and are cleared on any other
  entry.

### 6.2 Ways out of the confinement

**Native Haiku programs.**

- **Exec of a native program.** Today `execve()` from a Linux team accepts any ELF file. A native one
  would start a native team that runs outside Renguin, with no filter and no namespace. That is a
  full escape.
  - **The rule.** A thread may exec only Linux programs if it has any of these:
    - a seccomp filter;
    - `no_new_privs`;
    - membership of any namespace other than the first (of any kind: a network, IPC or UTS
      namespace alone is enough, or a native program would get the network back).

    For such a thread, a native program fails with `EACCES`.
  - **Where the decision is made.** On the image the loader will map: the probe of the same open
    file, after the whole `#!` chain. The rule covers `execve`, `execveat`, `fexecve` and memfd
    programs.
    - `execve()` checks the file the `#!` chain ends at first, and fails with `EACCES` for a native
      ELF. A file that is neither ELF nor `#!` fails with `ENOEXEC`, confined or not, so shells run
      it themselves.
    - The kernel's exec then asks Renguin on every path that does not end in a Linux load. For a
      confined team, `renguin_probe()` claims every image it is shown, and `renguin_load()` refuses
      a native one. Every path of `foreign_personality_exec()` that would continue natively
      (an empty or unreadable file, a failed open, an image no personality claims) asks the
      personality's `native_exec_allowed()` hook first. Without it, the native runtime_loader opens
      the path again by name, which a rename can point at a native program.
    - Such a refusal comes after the exec's point of no return. The team ends as by `SIGSEGV`, as
      Linux's exec does with `force_fatal_sig(SIGSEGV)`.
    - Renguin has no `execveat` (`ENOSYS`). An exec through `/proc/self/fd/<n>` of a regular file
      fails with `ENOENT`, because Renguin cannot name the file from its descriptor. Both refusals
      sit where every exec passes, so an exec by descriptor added later is covered.
  - **Consequence.** A Linux program that sets `no_new_privs` can no longer start native Haiku
    programs.
    - Chromium and Flatpak never start them.
    - The `linux` command's helpers do start them, and they are not run under `no_new_privs`.
    - The Manager shows the rule.
  - **The batch 14 chroot** is not a boundary, because a native exec leaves it.
- **Native helpers.** These are the `linux` command, Renga's D-Bus bridge, the Wayland compositor,
  PipeWire, and other native servers that are reached over `AF_UNIX`. They act with the user's
  rights for whoever connects.
  - Inside a mount and network namespace, a confined team reaches only the sockets bound into it.
    bubblewrap and Flatpak decide which those are.
  - Each such server is reviewed for requests that act on a path or a team the client names. The
    D-Bus portals are the main case: their requests are checked against the client's namespace, as
    `xdg-desktop-portal` does on Linux.
  - Until a server has had that review, the Manager's Flatpak permission list marks it "not
    confined".
- **X11 (Xwayland, batch 18 R12, R12b).** X11 has no isolation between clients: any client that
  connects can read the others' input and windows. So:
  - there is one Xwayland per user, started by the compositor on demand, and its socket is only
    `<runtime dir>/X0` (mode 0600, in the 0700 runtime directory). No `/tmp/.X11-unix` socket, no
    abstract name, no TCP listener; a uid-1001 client gets `EACCES`;
  - a client needs the MIT-MAGIC-COOKIE-1 in `<runtime dir>/Xauthority` (0600, written with
    `O_EXCL|O_NOFOLLOW` and renamed into place; a fresh cookie at every compositor start, kept
    across Xwayland's restarts: the 0600 socket is the boundary, the cookie a second lock). No
    `xhost +` and no SI-localuser grant;
  - Xwayland runs as the user, without extra rights; when it crashes, the compositor stays up
    and starts it again on the next connection (at most 3 starts a minute; beyond that,
    connections are refused until the minute has passed);
  - it is on by default since R12b (the compositor is its window manager); the Screen
    preferences switch it off.
  - The window manager (R12b) is a privileged X client inside the compositor. The clipboard
    between X and Haiku is bridged only for the client of the focused X window (the client part of
    the window id, review of #134): its `CLIPBOARD` text goes to the Haiku clipboard when it takes
    `CLIPBOARD`, and it may paste the Haiku clipboard. This keeps casual background clients out, but
    it is not a boundary: X11 does not isolate its clients, and any X client may name another
    client's window as the requestor of a paste or the owner of `CLIPBOARD`, so a determined
    background client can still read the Haiku clipboard (through a property on the focused
    client's window) or replace it. A background client can also read another X client's
    `CLIPBOARD` directly. **Open item (R12c):** an Xwayland patch that refuses (`BadMatch`) a
    `ConvertSelection` requestor or a `SetSelectionOwner` owner window that is not the calling
    client's own (`CLIENT_ID(window) == client->index`). Pastes
    are limited to 4 unfinished per client and 16 in all, each ends after 10 s, and they are
    written from memory without blocking the compositor; the text taken from X is capped at 16 MiB
    (the transfer is cancelled there). `PRIMARY` and drag and drop are not bridged. Window titles
    are shown as text only; size hints are clamped to 32767.
  - Descriptors: the compositor (and Xwayland, which inherits it) may hold up to 4096 (the hard
    limit if lower; Haiku's default is 256). Each `wl_shm` pool holds one: a Wayland client may
    keep at most 1024, all clients together 3072. The pool over either limit is a protocol error
    that disconnects only the client that asked for it.
  - Override-redirect windows (menus, tooltips) float only over the compositor's own windows
    (`B_FLOATING_APP_WINDOW_FEEL`): while a native program is active they are hidden, so they cannot
    cover native windows. They are kept on the screen. **Residual:** while an X or Wayland window is
    active, an X client can still draw an undecorated window anywhere over the compositor's windows
    and imitate one of them; it cannot appear over a native program's window.
  - Flatpak apps would reach it only with `--socket=x11` or `fallback-x11`, which the Manager
    already marks "not confined"; a sandbox without that grant has no bind of the runtime
    directory and so no route to the socket.
  - **Open item (R12c): MIT-SHM across IPC namespaces.** Xwayland resolves a client's shmid
    in its own (the first) IPC namespace and checks only the peer's uid (`shm_access()`,
    `SO_PEERCRED`). A client in an IPC namespace of its own could name one of the user's other
    System V segments and read or write it. This needs a client that is in an IPC namespace of
    its own **and** can reach `<runtime dir>/X0`: today only through a bind of the runtime
    directory, of `xdg-run`, or of `/boot` into the sandbox, and the Manager marks every such
    grant "not confined". R12c adds a Renguin query (is a team in the first IPC namespace) and an
    Xwayland patch that refuses `ShmAttach` to other peers (`renguin.xwayland_shm_ns`), with
    Flatpak's X11 grant.
- **Native debuggers and the debug server.** A Linux team has no call that reaches Haiku's debugger
  interface or `debug_server`. Renguin's table has no route to `_kern_*` debug calls, and ptrace is
  Renguin's own (section 5).

**Devices.**

- **Dangerous Haiku devices.** Haiku ships device nodes that no sandbox may hand out. Everything runs
  as uid 0, so nothing refuses the open. They include:
  - `/dev/misc/mem` and `poke` (physical memory, read and write);
  - raw disks;
  - `/dev/input/uinput` (keystrokes into the native desktop);
  - `/dev/net/*` (raw frames that bypass the network namespace);
  - Haiku's terminals behind `/dev/pts`.
- **Opens from a team in a later table.** This includes bubblewrap with `--dev-bind /dev`,
  pressure-vessel, and Flatpak with `--device=all`. Every open is checked against an allowlist of
  device classes kept in Renguin:
  - **Always allowed:** the Linux-style nodes that Renguin provides (`null`, `zero`, `full`,
    `random`, `urandom`, `tty`, `ptmx` and its own devpts instance, and `/dev/shm`).
  - **Allowed when the Manager enables them:** gamepad and joystick event devices, sound, DRI
    render nodes, and video capture. Keyboard and mouse event nodes are never in this class: reading
    them logs every keystroke typed into native programs, passwords included. A permission that
    grants them is shown as "not confined".
  - **Never allowed:** `mem`, `poke`, disks and partitions, `/dev/net`, uinput, and other sessions'
    terminals.
  - Each namespace mounts its own devpts instance.
  - **Implemented (GPU item step 2c, `devices.cpp`).** `renguin_ns_open()` asks before it opens a
    character or block device for a team in a later table. The class comes from the node's name in
    Haiku's devfs, read from the vnode the walk holds (`devfs_get_device_name()`), so no bind, link or
    Linux name changes it and nothing happens between check and open. Anything not in a class is
    refused (`EACCES`), block devices and nodes outside devfs included. The Manager's classes are the
    switches `sandbox_gamepad`, `sandbox_sound`, `sandbox_dri` (on by default: a sandbox gets them only
    if bubblewrap binds them, which Flatpak's own permissions decide) and `sandbox_video` (off). An
    `O_PATH` descriptor opens nothing, and its reopen through `/proc/self/fd` is a duplicate, so it is
    no way around the check; neither is a `/proc/self/fd` reopen of a passed-in device descriptor, which
    is only a duplicate when the team could not open the device. A pty named through a devpts instance
    is checked again after the open, in case its master closed meanwhile. A program or ELF interpreter
    must be a regular file (`EACCES`), as Linux's `open_exec()`. A confined team in the first table
    (seccomp, `no_new_privs`, or a namespace other than a mount one) is refused only the never-allowed
    devices. **Deviation:** Haiku's terminals reached through a bind of `/dev` (`/dev/pts/<n>` there,
    `/dev/tt/*`) are refused even when the pty is the team's own; `/dev/tty` and inherited descriptors
    still reach it, and programs that open a pty slave by name need a devpts mount (bubblewrap's
    `--dev`). **Residual:** virtual input devices made with uinput by an unconfined program (a key
    remapper) appear as `input/event<N>` and so fall under the gamepad switch. Tests:
    `renguin.libc-drm` ("confined"), `renguin.sandbox_dri_switch`, `renguin.libc-mountns2` ("devpts").
- **ioctl pass-through.** Today `tty.cpp` passes several groups of requests through to any
  descriptor. That pass-through becomes tied to the driver of the descriptor, so a request number
  alone never reaches another driver.
- **Unconfined Linux programs** keep today's `/dev`. They are not in the attacker model. The Manager
  says what they can open.

**`/proc` of other teams.**

- **Gated entries.** These entries of `/proc/<pid>` for another team are gated by the ptrace access
  check (section 5.1), as in Linux's fs/proc/base.c:
  - `root`, `cwd`, `exe`, `fd/*`, `fdinfo/*`, `map_files/*` and `ns/*`;
  - `environ`, `maps`, `smaps`, `mem`, `stack` and `syscall`.
- **Why this matters.** A confined team fails that check for a team outside its namespace, and for an
  ancestor it may not trace. `/proc/<outside pid>/root` is therefore not a way out of a mount
  namespace that shares its PID namespace, which is pressure-vessel's case.
- **`/proc/<pid>/mem` writes** follow section 5.2.

**Files.**

- **Haiku attributes through writable binds.**
  - xattr.cpp maps `user.NAME` to any BFS attribute.
  - Haiku keeps behaviour in attributes, such as `BEOS:TYPE`, `BEOS:PREF_APP` and `BEOS:APP_SIG`.
  - A confined team with a writable bind of a home directory could therefore change which native
    program opens a file.
  - So for a confined team, `user.BEOS:*` and the other system attribute names are read-only:
    `setxattr` and `removexattr` on them fail with `EPERM`.
- **Writable binds of `~/config`.** That directory holds startup scripts (`UserBootscript`), launch
  daemon jobs, unpackaged add-ons that native servers load, and the package folder.
  - A Flatpak permission that binds it, or `--filesystem=home`, would give native code execution on
    the next start.
  - The Manager marks such permissions "not confined", with the reason.
  - `--filesystem=home` binds `~/config` read-only, unless `~/config` is asked for by name. Read-only
    still exposes settings, possibly including the keystore database, so it is shown as "not
    confined" too until the keystore is checked.
- **Descriptors passed in** give access as on Linux. This covers `SCM_RIGHTS`, inherited descriptors,
  and `pidfd_getfd`. `pidfd_getfd` needs ptrace attach rights over the target.

**Other kernel objects.**

- **Haiku's ports, areas and semaphores.** A Linux team has no calls for them: Renguin's table has no
  route to the `_kern_*` port, area or semaphore calls. Shared memory is reached only through Linux
  calls, which follow the IPC namespace and the mount table.
- **Signals across namespaces.** `kill`, `tgkill`, `pidfd_send_signal`, `rt_sigqueueinfo`, and
  `F_SETOWN` with `SIGIO`, resolve pids in the sender's PID namespace (section 4.4). Any confined
  team (a filter, `no_new_privs` or any namespace other than the first) is refused (`EPERM`) when it
  signals a native team. **Deviation:** this is Renguin's rule; Linux has no native teams.
- **Information leaks.**
  - Outside a PID namespace, `/proc` keeps its current behaviour.
  - Inside one, `/proc` shows only the namespace's teams. Each `/proc` entry states its rule, as
    `/proc/<pid>/task` has since batch 16.
  - `/sys` (R8) is read-only. It lists devices, not other users' data.
- **Races.**
  - A thread of the confined team may change memory, or a path, that another thread is passing to a
    call. Rule 2.4 closes both.
  - `TSYNC`, namespace changes and thread creation are serialized on the team lock.

### 6.3 Crashes of confined teams

- A crash of a confined team is handled inside Renguin, as Linux's default action.
- Faults and fatal signals of a Linux team reach native debugging only when a debugger is already
  installed (`foreign_personality_fault()`, `notify_debugger()`). No debugger is started for them;
  `brand.debugger_fault` tests that case.
  - The exception was the debug exception (`#DB`). For a Linux thread's self-set trap flag, Haiku
    read a stale saved DR6. The exception was then ignored, or, with a stale single-step bit, it
    reached `user_debug_single_stepped()`, which installs the debug_server.
  - R1a sends such a thread `SIGTRAP` instead, as Linux's `exc_debug_user()` does
    (`arch_user_debugger.cpp`): `TRAP_TRACE` when DR6 says single step, `TRAP_BRKPT` otherwise.
- For a confined team:
  - The team's memory is never handed to the native `debug_server`, to Debugger, or to the crash
    notification.
  - If `RLIMIT_CORE` allows a core file, it is written through the team's mount table into its
    working directory, as on Linux. Otherwise no core is written.
- R1a checked that native path; PR #76 states the change.
- **Core files (R1c): none yet.** R1c implements "no core, no flag":
  - no core-dumping signal of a Linux team writes a core, whatever `RLIMIT_CORE` says;
  - the wait status never has the core flag (`WCOREDUMP`). The kernel never reports `CLD_DUMPED`
    for such a team. `libc-seccomp-tsync`'s `core` part checks this for `KILL_PROCESS`, `SIGSEGV`
    and `SIGABRT` with `RLIMIT_CORE` at its hard limit.

  Writing a Linux ELF core is an open item. It needs:
  - all threads stopped;
  - a `PT_NOTE` with `NT_PRSTATUS`, `NT_FPREGSET` and `NT_X86_XSTATE` per thread, plus `NT_PRPSINFO`,
    `NT_SIGINFO`, `NT_AUXV` and `NT_FILE`;
  - a `PT_LOAD` per readable area;
  - a file opened through the team's mount table, `O_NOFOLLOW` and exclusive, in its working
    directory, cut at `RLIMIT_CORE`.

  Haiku's `core_dump.cpp` writes its own format, so this is a piece of its own. Until then a program
  sees what it sees on Linux with `RLIMIT_CORE` at 0 (Chromium's renderers set that anyway).
- A `#GP` reaches Linux programs as `SIGBUS` today, where Linux sends `SIGSEGV`. That predates batch
  17. It was planned for R1c because Chromium's crash handling reads the signal. **R1c leaves it
  open:** the R13a `CSTAR` stub reports itself through that `#GP`, and `libc-ia32` and
  `renguin.ia32.syscall32_path` tell it from the CPU's `#UD` by `SIGBUS`. The change and those
  tests' new expectation belong together, with R13b.

### 6.4 Scratch space: nothing checked is handed back through the program's memory (PR C)

**The rule.** A value Renguin has checked or translated (a path inside a namespace or a `chroot()`,
a name below a directory, an address, a mapped ID) never reaches the kernel through memory the
program can write. Haiku's `_user_*` calls read their arguments from user space with
`user_memcpy()`; Renguin hands them such values through scratch space, which since PR C is an
area of the team that only the kernel may access.

**The area.** One per thread, made the first time the thread needs scratch space:

- `B_KERNEL_READ_AREA | B_KERNEL_WRITE_AREA | B_KERNEL_AREA`, no user protection. Its pages are
  supervisor pages; `user_memcpy()` reads and writes them as any kernel memory, with or without
  SMAP (`stac`/`clac` only lift SMAP's block on user pages; SMEP is about execution). A program's
  thread that touches it gets `SIGSEGV`. `B_KERNEL_AREA` makes `vm.cpp` refuse a user caller's
  `munmap()`, `mmap(MAP_FIXED)` over it and `mprotect()`.
- 128 KiB, `B_NO_LOCK` and overcommitting: only touched pages are committed (one or two for most
  calls).
- In a slot of the team's kernel-only window (below). A program's `MAP_FIXED` into a range it
  mapped itself never meets it; a blind `MAP_FIXED` onto it fails instead of replacing it.
- It goes with the thread's data (its exit, or the team's); at a thread's exit its slot is reserved
  again for the team's next thread. `exec` removes every area and the window. `fork()` copies all
  areas, so the fork hook removes every kernel-only area of that name in the child, in one pass:
  the child shares none and keeps none, and reserves a window of its own when it first needs one.
  A thread's area is used only by that thread's own system calls, so it cannot be freed while in
  use: the thread frees it at its exit, after its last call.
- Native teams that open Renguin's `/proc` (`renguin_native_proc_open()`) keep the old stack
  scratch space: nothing Renguin checks confines them.

**The kernel-only window (PR #101 review).** Supervisor pages stop the program's own stores, but
not the kernel's: any system call that writes a user buffer (`pread()`, `readlink()`, `recv()`, a
futex operation) could write into another thread's area, whose address is public in
`/proc/self/maps`, because `user_memcpy()` checked only `USER_TOP`. So:

- One window per team, reserved once (4 GiB, 32767 usable slots of 128 KiB and one left empty),
  holds every thread's area. `Team::kernel_only_base`/`kernel_only_end` record it (0: none; set end
  first, then base).
- `user_memcpy()`, `user_strlcpy()` and `user_memset()` (`vm.cpp`), and the personality's atomic
  operation on user memory (`foreign_personality_user_atomic_test_and_set()`, used by futexes),
  refuse any range that touches the window (`B_BAD_ADDRESS`, `EFAULT` for the program), except
  within the calling thread's permit: `Thread::kernel_only_permit_base`/`_end`, its own area, set
  when a system call first uses scratch space and cleared by `foreign_personality_syscall()` when
  the call returns, whichever way, and by `exec`. A team without a window pays one load and a test.
  `user_strlcpy()` stops a string at the window's edge. The debugger's memory writes go through
  `user_memcpy()` in a thread of the team and are refused the same way.
- `madvise(MADV_DONTNEED)` and `MADV_FREE` on a `B_KERNEL_AREA` area are refused for user callers
  (`vm.cpp`); Renguin answers `EINVAL` for the window.
- Placement: a randomised address from `0x7a0000000000`, below Haiku's stack region
  (`0x7f0000000000`). That range is application memory for ASan (high memory), TSan (modules and
  main stack) and MSan (app-3) on x86_64, outside their shadow and meta ranges.
- Program mappings (fix/scratch-window-hardening). The window is a reservation, and a mapping at an
  exact address may land in a reservation. So Renguin refuses `mmap(MAP_FIXED)` and
  `mmap(MAP_FIXED_NOREPLACE)` there with `ENOMEM`, and `shmat()` with `EINVAL` when any part of the
  segment would lie there (its size from `IPC_STAT`). Haiku lets an area grow into a reservation in
  some cases, so `brk()` keeps the old break instead of growing the heap into the window (PR #102
  review). `mremap()` never grows a mapping (`ENOMEM`) and has no `MREMAP_FIXED` (`EINVAL`). Linux
  programs reach only Renguin's calls, never Haiku's `_kern_unreserve_address_range()` or
  `_kern_create_area()`. Program mappings without an exact address are placed by the VM, which keeps
  them out of reserved ranges. A slot whose area was deleted and whose reservation could not be made
  again is a hole that such a placement could use: a follow-up, since the VM's placement is not
  changed here.
- Program pointers (fix/scratch-window-hardening). During a call that uses scratch space the thread
  may copy to and from its own area (its permit), so a program pointer into that area must not reach
  the kernel. `renguin_syscall()` reserves the team's window before it looks at the arguments (PR
  #102 review: the window used to be made inside the program's first call that needed scratch space,
  after the arguments were looked at, so that call could aim a pointer at the window it made, whose
  base is predictable without ASLR). It then replaces any argument that points into the window with
  an address in the window's last page. Renguin never puts an area there (the last slot stays
  reserved), and the program cannot map anything there (above). The kernel refuses that page, so a
  call given such a pointer fails with `EFAULT`. Arguments are replaced rather than refused because
  a call's unused argument registers hold whatever the program left in them; only the arguments a
  handler uses matter. Kept as given: the memory calls' addresses and lengths (`mmap`, `munmap`,
  `mprotect`, `madvise`, `msync`, `mincore`, `mlock`, `munlock`, `mlock2`, `brk`, `shmdt`, `mremap`,
  `shmat`), which those calls check themselves and do not copy through, and the arguments that are
  numbers rather than pointers and may be large: `lseek` offset, `pread64`/`pwrite64` and the
  `preadv` family's position, `truncate`/`ftruncate` length, `fallocate` offset and length,
  `fadvise64`/`readahead`/`sync_file_range` offset and length, the counts of `copy_file_range` and
  `sendfile`, `mmap` offset, and `shmget` size. Any other number in the window's randomised 4 GiB
  range would be replaced, and the call would see a different value: a correctness limit (no call
  takes such a value in practice), not a security one. A full table of each call's pointer arguments
  is a follow-up; strace's tables would be the source, but they are LGPL (M-6: not for the MIT
  core).
- Nested pointers are checked where Renguin hands a program structure to the kernel. For
  `sendmsg()`, `recvmsg()`, `sendmmsg()` and `recvmmsg()` the name, the control data and the iovec
  array are checked; the array is read once, its buffers are checked, and the kernel is given that
  checked copy, put into scratch space (at most `IOV_MAX` entries, 16 KiB; PR #102 review: the
  kernel used to read the program's array again, so another thread could change an entry between the
  check and the kernel's read). The `readv()`/`writev()` family reads each entry once and checks its
  buffer before using it. Any other nested pointer is used in a call that does not use scratch
  space, so the thread holds no permit and the kernel refuses the window. `renguin_copy_out()` keeps
  writing the window, because Renguin itself writes results there (`recvfrom()` hands `do_recvmsg()`
  a message in scratch space); a program pointer never reaches it.
- Slots running out. A team has 32767 usable slots (the last one stays reserved, never an area). A
  thread's slot goes back to the team at its exit, so the limit is 32767 threads that have used
  scratch space and are alive at the same time (Haiku's whole-system thread limit is 4096 by
  default). A slot is lost only when the list of returned slots cannot grow (no memory), or when the
  area cannot be created there; the allocator then tries the next one, up to 8 times. When no slot
  is left, or no memory, the thread has no scratch space: every call that needs it fails with
  `EFAULT` (`renguin_scratch_alloc()` returns 0), and calls that do not need it work as before. The
  first four such cases each write a `renguin: no scratch area` line to the kernel log.

**The audit (origin/ce/main before PR C).** Every `renguin_scratch_put()`/`alloc()` and
`renguin_user_path()`; all are closed by the area.

| Site | Checked or translated | Swap | Impact |
| --- | --- | --- | --- |
| `fsops.cpp` `link_in_namespace()` → `copy_instead_of_link()` | single-component names below the namespace's directories (BFS has no hard links: `link()` is a copy) | `"../../x"` | **Mount-namespace escape**: read or create files outside the namespace or its read-only mounts |
| `fsops.cpp` `write_stat_at()`, `AT_FDCWD` with an empty path | `"."` | any absolute path | **Mount-namespace escape**: mode, owner, times of any host file |
| `path.cpp` `renguin_user_path()` (users in `file.cpp`, `fsops.cpp`, `xattr.cpp`, `fds.cpp`) | the host path through the Linux root and the `chroot()` root (first table) | any host path | **`chroot()` escape** in the first table |
| `procfs.cpp` reopen of `/proc/<pid>/cwd`, `root`, `exe` (first table) | the host path | any host path | **`chroot()` escape** |
| `net.cpp` `bind`/`connect`/`sendto`/`sendmsg` outside a network namespace | the `AF_UNIX` path through the `chroot()` root | any host socket path | **`chroot()` escape** to host sockets |
| `sysinfo.cpp` `setgroups()`; `fsops.cpp` chown IDs; `ipc.cpp` `IPC_SET` | IDs mapped through the user namespace | unmapped host IDs | Minor: the user namespace's mapping rule (Haiku still checks host credentials; every team is host user 0) |
| `xattr.cpp` attribute name | the `user.` name mapped to a BFS attribute | any BFS attribute | Minor: attribute namespace rule on a file the team may open |
| `ipc.cpp` `*_fits()`, `net.cpp` `getsockname`/`getsockopt` read back | kernel output read back | the team's own view | Harmless: the team only fools itself; the kernel checks the real operation |
| signal masks and actions, `poll()`, `tty` ioctls, timers, wait results, locks, rlimits, receive and copy buffers, `exec`'s argument block (the program is opened by its kept vnode) | — | — | Harmless |

The racing tests are `libc-scratch` `link_race`, `stat_race`, `chroot_race` (two CPUs) and
`kwrite_race` (the same three swaps written by the kernel through `pread()` into the victim's
area), with `area` (the protections, the fork()ed child, `madvise()`, exec) and `memory` (1000
threads commit far less than 128 MiB).

**i386 conversions (R13b PR 3).** An i386 call's structures are converted into x86-64 ones at the top
of the calling thread's own scratch area (`renguin_compat_scratch()`); `renguin_scratch_init()` starts
below them for the rest of the call, and the next call starts over. They may point at each other: a
`msghdr`'s `iovec` array and control buffer lie there too, so the nested-pointer check of
`renguin_in_scratch_window()` lets a pointer through only when the converter asked for it
(`renguin_thread::compat_nested_ok`, set for the message calls) and the range lies wholly inside this
call's converted part of the caller's own area. A program cannot aim there: every pointer an i386
program passes, nested ones included, is 32 bits wide and zero-extended, and the window lies above
4 GiB. An i386 program can still far-jump to the 64-bit code segment and use `syscall` (review of #130,
note 5); such a call is an x86-64 call in every respect, the converted part is reset at its entry, and
nothing in Renguin assumes that an i386 program's addresses all lie below 4 GiB.

The sizes the converters work with are `size_t`, never a 32-bit sum of a program's value (review of
#131, finding 1: `recvmsg`'s control buffer was allocated as `msg_controllen + 1` in 32 bits, which
wrapped to 0 for `0xffffffff`, and the converted messages were written past a 16-byte object). Every
buffer is bounded by what the kernel produced, not by what the program claims: the converted control
messages are never longer than the x86-64 ones they come from. Nothing is read twice from the
program: `recvmmsg` converts its results back with the `msghdr`s it read before the call.
`i386-net` (`ctrl_huge`, `mmsg_race`) checks both.

## 7. Refused, deferred or labelled, said plainly

**Refused or not implemented:**

| Feature | State | Effect and reason |
| --- | --- | --- |
| `SECCOMP_RET_USER_NOTIF`, `NEW_LISTENER` | Refused: `EINVAL`, and `EOPNOTSUPP` from `GET_ACTION_AVAIL` | Programs fall back. No target needs it: Chromium, bubblewrap and Flatpak don't (crun and podman do) |
| eBPF (`bpf()`) | Refused: `EPERM`, as for an unprivileged user with `kernel.unprivileged_bpf_disabled=1` | None for the targets |
| `io_uring_*` | `ENOSYS` | On Linux its operations do not pass seccomp, and Chromium and Flatpak block it. The targets fall back |
| `userfaultfd` | `ENOSYS` until needed | It is used to widen kernel race windows. No target needs it |
| `perf_event_open` | `ENOSYS` | None for the targets |
| `keyctl`, `add_key`, `request_key` | `ENOSYS` | None for the targets |
| `open_by_handle_at`, `name_to_handle_at` | `EPERM` and `EOPNOTSUPP`, as for an unprivileged caller | It is a classic way out of a mount namespace (section 4.3) |
| `kcmp` | `ENOSYS`; R7 did not add it (deferred: it would use the read check of section 5.1) | |
| `process_vm_readv`, `process_vm_writev` | `ENOSYS` before R7, then the ptrace check | |
| `modify_ldt`, `iopl`, `ioperm` | `ENOSYS` and `EPERM` | They reach 32-bit segments and port I/O (section 6.1) |
| Shared mount propagation | Refused (`EINVAL`) | Nothing in the targets needs it |
| Time namespace | Refused (`EINVAL`) | None for the targets |
| Landlock (`landlock_*`) | `ENOSYS`, which the targets treat as an older kernel | Chromium and Flatpak run without it |
| cgroup controllers | None: the cgroup namespace is a view | Resource limits are Haiku's |
| `SECCOMP_RET_TRACE` before R7 | `ENOSYS` | As Linux without a tracer |
| `get_robust_list` of another process | Refused: `EPERM` for a thread of another team (`ESRCH` for none); stricter than Linux, which allows any process the caller may ptrace (R16, #141 review) | Only debuggers read another process's list; none of the targets do |

**Existing behaviour to fix (rule 2.1):**

| Feature | State | Effect and reason |
| --- | --- | --- |
| Robust lists at `exit_group()` (R16 PR 1 to PR 3) | Fixed in R16 PR 3 | From PR 1 until PR 3, `exit_group()` walked every thread's robust list from the calling thread while the others still ran, so a lock another thread took or gave up in that window was missed (only a program racing its own `exit_group()` could see it), and a team ended by a fatal signal never walked them. Since PR 3 each thread releases its own list as it dies, in the kernel's `thread_exiting` hook (Linux's order); `libc-robust`'s `sigkill` part tests it |
| `PR_SET_DUMPABLE` | Accepted and ignored; `PR_GET_DUMPABLE` always 1 | Dumpability is a condition of the ptrace check (section 5.1). R7 keeps it. Until then the interim check of `/proc/<pid>/ns/user` treats every Linux team as dumpable (section 4.1) |
| `personality()` | Fixed in R13b PR 1: `PER_LINUX` reported, `0xffffffff` returns the current value, `PER_LINUX32` kept (uname `i686`), inherited at fork and kept at exec | Refusing other values (flags such as `ADDR_NO_RANDOMIZE` included) with `EINVAL` is a **deviation** (Linux accepts them; row below) |

**Deviations from Linux:**

| Feature | State | Effect and reason |
| --- | --- | --- |
| Unknown flags of legacy `clone()` | Refused (`EINVAL`) | Safe: Linux ignores them |
| `unshare(CLONE_SYSVSEM)` | Refused (`EINVAL`) | Linux accepts it and detaches the caller from the System V semaphore undo list; Renguin does not model that list per process. Safe, and no target uses it. Section 4.1 |
| Raw sockets in a network namespace | `EPERM` | Section 4.4 |
| A `proc` mount's PID namespace; adopted orphans; numbers of threads | The reader's namespace; not waitable by pid 1; given when first named | Section 4.4 (R4 PR A) |
| `pidfd_getpid()` after the wait; `fdinfo` of a pidfd | The team ID; not offered | Section 4.5 |
| Network namespace loopback | No route off the host, but the host's loopback, shared with the host and the other namespaces; abstract names tagged (autobind-form destinations and tag-knowing first-namespace teams excepted). Not equivalent to Linux `--unshare-net` | Section 4.4 (R4 PR B); per-namespace loopback ports are R5's |
| `sethostname()` in the first namespace | `EPERM` for root too | Section 4.4 (R4 PR B) |
| Thread clones with `CLONE_NEW*` | `EINVAL` | Section 4.4 (R4 PR B) |
| `unshare(CLONE_FS)` or `CLONE_FILES` from a multi-threaded team | `EINVAL` | Haiku's teams share the working directory and the descriptors; Linux gives the calling thread its own copies. From a single-threaded team both change nothing, as on Linux. Section 4.1 |
| A user namespace's map read through a descriptor opened before the write | The snapshot from the open | Linux shows the map at read time. Section 4.2 |
| Open `/proc` files | Snapshots in kernel memory, budgeted: 8 MiB per opening team, 64 MiB in all; `ENOMEM` past it | Linux generates the content at read time. Section 4.2 |
| `..` from a descriptor under no mount of the table | Stays at the descriptor's directory | Linux walks up the descriptor's own namespace. Section 4.3 |
| `MS_SHARED`, `MS_UNBINDABLE`; `mount()` in the first table | `EINVAL`; `EPERM` | Section 4.3 |
| `umount2()` of a busy mount | Only mounts on it make it `EBUSY` | Open files are not counted. Section 4.3 |
| `fchdir()` to a `/proc` directory | `EBADF` | Its descriptor has no vnode. Section 4.3 |
| Mount namespace and mount limits | 1024 mount namespaces and 65536 mounts per user namespace (with those below it), 4096 mounts per table, 262144 in all; `ENOSPC` beyond | Linux's defaults are larger; tables are copied whole when they change. Section 4.3 |
| `openat2()` `RESOLVE_BENEATH`/`RESOLVE_IN_ROOT` during renames | `EAGAIN` only when a moved directory took the walk out of the start | Linux says `EAGAIN` after any rename during the walk. Section 4.3 |
| What a walk finds under no mount of a namespace's table | Treated as on a read-only, `nosuid`, `nodev`, `noexec` mount | Fail closed (rule 2.1); Linux knows the descriptor's own mount. Section 4.3 |
| Cost of a walk inside a namespace; volumes under a namespace's mounts | O(depth × mounts); such a volume cannot be unmounted while the namespace exists | Open items of R3a (section 4.3) |
| `capget()` of another process, inside or into a user namespace | Reads as no capabilities | Another team's sets are not modelled across namespaces; the sets are only reported. Section 4.2 |
| Attach by a filtered tracer to a less filtered team | Refused | Section 5.1 |
| `chroot()` in the first table | Unprivileged for the first user namespace's teams (R3b: `CAP_SYS_CHROOT` inside any other) | Section 4.3 |
| `restart_syscall` number | The original number is reissued | Section 6.1; tested both ways in R1c (`restart_block`) |
| `KILL_THREAD` of the main thread | Ends the whole team with `SIGSYS` | Haiku ends a team with its main thread; Linux ends that thread only and the team when it was the last. Section 3.5 |
| No SSBD or STIBP without `SPEC_ALLOW` | Entering filter mode changes no speculation control | Linux's `arch_seccomp_spec_mitigate()` forces them for a thread that enters filter mode without `SPEC_ALLOW`, but only when booted with `spec_store_bypass_disable=seccomp` or `spectre_v2_user=seccomp`. Linux 6.1's default (`auto`) is `prctl`, which does not (`arch/x86/kernel/cpu/bugs.c`, checked). Haiku's mitigations are not per thread. Section 3.2 |
| Core files of Linux teams | None is written; the wait status has no core flag | Section 6.3; an open item |
| `personality()` with unsupported values | Refused (`EINVAL`) | Linux accepts them; section 7 above |
| General protection fault (`#GP`) of a Linux program | Since R13b PR 1: `SIGSEGV`, `si_code` `SI_KERNEL`, `si_addr` 0, `trapno` 13, as Linux; `#SS` stays `SIGBUS` | Before, Haiku's `SIGBUS` (`BUS_OBJERR`, the instruction's address); native programs keep that |
| `int $0x80` from a 64-bit Linux program (R13b) | A general protection fault (`SIGSEGV`), from either code segment and whatever its `personality()`; seccomp never sees it | Linux runs the i386 call table there (seccomp `arch` `AUDIT_ARCH_I386`). Refused because it is the usual way past a 64-bit-only filter; the architect decided it with R13b. `libc-seccomp-i386` (`int80_64`, `persona`) and `libc-ia32` (`int80_persona`, `int80_32_persona`) check it |
| An i386 program's ABI (R13b) | Taken from the image's ELF class at exec (`renguin_team::ia32`) and the 32-bit code segment of the entry; never from `personality()` | As Linux (the compat bit of the task); review of #129, point 1 |
| An i386 program's address space (R13b) | Everything Renguin maps for it lies below `0xffffe000` (`mmap`, `brk`, its 8 MiB stack); the program cannot reach the kernel-only scratch window above 4 GiB | Linux's compat `TASK_SIZE`. The stack does not grow beyond 8 MiB |
| `personality(ADDR_NO_RANDOMIZE)` (and every other flag) | `EINVAL` | Linux accepts it and turns address randomization off. gdb warns that it could not disable randomization and goes on; `setarch -R` does not work. Review of #129, point 4 |
| i386 `sigreturn` and `rt_sigreturn` (R13b PR 3) | Only the 32-bit user code segment for CS and the user data segment for SS; DS, ES, FS and GS null, that segment, or a TLS or LDT entry of the thread in use (PR 4; DS and ES since the review of #133); a 32-bit user EIP. Anything else is `SIGSEGV`. EFLAGS takes the arithmetic flags, DF and AC from the frame, never IOPL, NT, VM, VIF, VIP or ID; TF and RF stay as they were. The FPU state goes through the kernel's sanitizing check | Linux loads any selector with RPL 3 and lets IRET fault (a switch to the 64-bit code segment included), and takes TF and RF too. The ABI is chosen by the ELF class, so a sigreturn never changes it (architect, R13b); `i386-signals` (`eflags`, `badcs`) checks it |
| System V messages of an i386 program (R13b PR 3) | At most 65528 bytes per `msgsnd()` (`EINVAL` above) and per `msgrcv()` (a longer message is `E2BIG`, or cut with `MSG_NOERROR`) | Linux's limit is `msgmax` (8192 by default, settable). The converted message has to fit half of the thread's 128 KiB scratch area (review of #131); `i386-ipc` (`msg`) checks it |
| `shmat` of an i386 program where Haiku places the segment above 4 GiB (R13b PR 3) | The segment is detached again and the call fails with `ENOMEM` | Linux attaches it below the compat `TASK_SIZE`; Haiku's `shmat()` chooses the address itself. Review of #131 |
| `modify_ldt` and `set_thread_area` of an i386 program (R13b PR 4) | Only present, 32-bit, writable data segments; a 16-bit, code, read-only or not-present descriptor is `EINVAL`. No LDT code segment and no 16-bit segment: Win16 programs and code running from LDT segments are ruled out | Linux takes them all (16-bit ones with `CONFIG_X86_16BIT`). Code and 16-bit segments are what Win16 and DOS programs need, out of scope (R16 notes; architect, 2026-12-05); the rest keeps every entry loadable (section 6.1). Wine's 32-bit use, a writable data segment for the TEB loaded into `%fs`, fits (`i386-ldt`: `read`, `thread`, `switch` load `%fs` from an LDT entry). `i386-tls` and `i386-ldt` (`refused`) check the refusals |
| An i386 program clearing a segment it has loaded (R13b PR 4) | FS or GS naming a TLS entry the thread clears become null, as Linux; SS (or an LDT selector anywhere) keeps a one-byte data segment, so the next access faults in user mode | Linux lets the return to user mode fault and sends `SIGSEGV`. `i386-tls` and `i386-ldt` (`stack`) |
| An LDT entry another thread changes (R13b PR 4) | A thread that has the selector loaded keeps the old descriptor until it loads it again or is switched | Linux sends an IPI so that every thread reloads at once |
| i386 `sigreturn` with a bad DS, ES, FS or GS (R13b PR 4) | `SIGSEGV` | Linux loads a null selector instead. `i386-tls` and `i386-ldt` (`signal`, `dses`) |
| `/proc` and `/sys` inode numbers seen by an i386 program (R13b PR 4) | Folded to 32 bits in `stat64`, `fstatat64`, `stat`, `statx`, `getdents` and `getdents64`; since R13b PR 5 only on `/proc` and `/sys` (follow-up (a) of the #133 approval: by `st_dev`, statx's device numbers, the directory's device for `getdents`); a real volume's numbers stay as they are; 64-bit programs see the full 63-bit path hashes | Linux allocates 32-bit `/proc` inode numbers uniquely. A fold makes collisions likely past about 77,000 nodes, which fts, `find -samefile`, du and tar notice, so only i386 programs (whose 32-bit `stat()` and `readdir()` fail with `EOVERFLOW` above 32 bits) get it (architect, review of #133). `libc-procfs` and `i386.libc-procfs` (`inodes`) |
| `set_robust_list` from an i386 program (R13b PR 3) | `ENOSYS` | Linux keeps a 32-bit robust list; glibc goes on without one, so a robust mutex whose owner dies is not recovered. Temporary: R16 (robust lists, with `futex_waitv`) brings it (architect, 2026-12-05) |
| `SYSENTER` and 32-bit `SYSCALL` of an i386 program (R13b) | Still refused (R13a's fault) | Linux runs them; i386 C libraries use `int $0x80` when there is no `AT_SYSINFO`, and since R13b PR 5 call the i386 vDSO's `__kernel_vsyscall` (`AT_SYSINFO`), which is `int $0x80; ret` |
| The i386 vDSO's clock functions (R13b PR 5) | `__vdso_clock_gettime(64)`, `__vdso_gettimeofday`, `__vdso_time`, `__vdso_clock_getres(_time64)` and `__vdso_getcpu` make the system call | Linux reads the time data in user mode. Renguin's time data is the team's commpage, above 4 GiB; mapping it below 4 GiB for i386 teams is a later step. `i386.libc-vdso` does not check "faster" |
| Placement in an i386 team (R13b PR 5; ASLR in batch 18 after #136) | Randomized from the kernel's secure random, 8 bits of page offset each (Linux's `mmap_rnd_compat_bits` default): a PIE program from `0x56555000`, the `mmap()` range and the interpreter from `0x40000000`, the 8 MiB stack's top from `0xffffe000` down, the vDSO in the MiB below the stack's lowest place. Everything stays below `0xffffe000` | Linux randomizes the mmap base over its compat bits too and the stack with more bits (and a sub-page offset). `renguin.i386.aslr` checks that the five bases change between runs, stay below the top and do not overlap |
| An i386 program's signal context and ptrace's view of it | The sigcontext shows the selectors the CPU has (Haiku's numbers: `cs` `0x1b`, `ss`, `ds`, `es` `0x23`); ptrace shows Linux's (`0x23`, `0x2b`, section 5.2) | On Linux both are the hardware's and equal. The sigcontext keeps the hardware numbers because the program reads the same registers itself (`mov %cs`, `mov %ds`) and `sigreturn` loads them back: Wine, for one, compares the context's `cs` and `ds` with its own `get_cs()`/`get_ds()` to tell its 32-bit code from 16-bit code, so other numbers there would make every context look foreign. ptrace's view is read by tracers only (gdb takes a tracee for 64-bit when `cs` is `0x33`), and writes are translated back (review of #136) |
| A 64-bit program running 32-bit code (it can switch to the 32-bit code segment, by `sigreturn` or a far jump) seen by a tracer | `cs` reads `0x33` | Linux reports `0x23` then. Renguin's 64-bit register view always shows the 64-bit selectors (the team's ABI is its image's class; its `int $0x80` faults) (review of #136) |
| Dynamic i386 programs (R13b PR 5) | Claimed when their interpreter is `ld-linux.so.2` (`/lib`, `/usr/lib`, `/lib/i386-linux-gnu`, `/usr/lib/i386-linux-gnu`) or `ld-musl-i386.so.1`; the interpreter must be an i386 image too (an x86-64 one is refused, and the other way round) | As Linux's `binfmt_elf` for a compat task; an i386 program with another interpreter stays unclaimed (Haiku has no 32-bit programs of its own to give it to) |
| A confined team signalling a native team | Refused (`EPERM`) in `kill()`, `tgkill()`, `tkill()`, `rt_sigqueueinfo()`, `rt_tgsigqueueinfo()` and `pidfd_send_signal()`; `kill(0)`, `kill(-pgrp)` and (review fix round 2) `kill(-1)` reach the Linux teams only (Haiku's own `kill(-1)` reaches every team but the kernel's) | A Renguin rule; Linux has no native teams (section 6.2) |
| Strict mode and `RDTSC` | `RDTSC` keeps working | Linux disables it (`TIF_NOTSC`); needs per-thread `CR4.TSD` switching. Section 3.2 |
| Strict-mode kill of the main thread | Ends the whole team | Haiku ends a team with its main thread; Linux ends that thread only. The parent sees `SIGKILL` either way. Section 3.2 |
| `NoNewPrivs:`, `Seccomp:`, `Seccomp_filters:` lines of another team's `/proc/<pid>/status` and `task/<tid>/status` | Shown only to a reader that passes the ptrace read check (`PTRACE_MODE_READ_FSCREDS`); left out for others | Linux does not gate these lines. Since fix/seccomp-status-visible another team's data is read under its Team lock with its data lock only tried, as R7's `renguin_seccomp_may_trace()` reads it (before, they were left out for every other team). `libc-seccomp-ptrace` status. Section 3.2 |
| A descriptor's or working directory's mount flags after a remount | The flags of the mount it was opened (or `chdir()`ed) through stay with it as they were then: a remount to rw does not lift them until the next `open()` or `chdir()` through the mount (R3b). A remount to read-only takes effect at once for walks from it inside the table | Linux keeps the mount and reads its flags at each use. Renguin records the flags in the open file description (spare `open_mode` bits); keeping the stricter ones is fail-closed. Section 4.3 |
| `..` from a descriptor or working directory under no mount of the table | Stays there; the walk down has its own recorded flags, or the first table's (R3b) | Linux walks up the descriptor's own (older) namespace's tree, which Renguin does not keep. Section 4.3 |
| `proc` mounts in a user namespace without a PID namespace of its own | Allowed under `mount_too_revealing()` (R3b) | Linux needs the user namespace to own the PID namespace; Renguin had none before R4, and the new mount shows only what a visible one already does. Since R4 PR A a PID namespace can be made; the rule stays until a `proc` mount records its namespace (section 4.4). Section 4.3 |
| Creating in an `mqueue` or `devpts` mount | `EPERM` for every name (`open(O_CREAT)` too) | Renguin has no POSIX message queues yet (`mq_open()` is `ENOSYS`); Linux's devpts says `EACCES` for `open(O_CREAT)`. Section 4.3 |
| devpts modes and owners | Haiku's devfs modes; `ptmxmode=`, `mode=`, `gid=` are accepted and not shown | The ptys are Haiku's devices. Section 4.3 |
| `tmpfs` size | Counted by file sizes in whole pages (a sparse file counts whole), plus names, attributes and link targets by their length; all of Renguin's tmpfs together are held to half the memory; a remount of a tmpfs's own options is `EPERM` | Linux counts allocated pages, bounds names, links and attributes by `nr_inodes` (which Renguin does not keep: only `nr_inodes=0`), and lets the owner remount `size=`; Renga has no memory cgroup. Section 4.3 |
| The tmpfs budget | One budget, half the memory, for all of Renguin's tmpfs, devpts and mqueue volumes of every user and sandbox together; one user namespace can use all of it, and the others' new files then get `ENOSPC` | Linux charges each tmpfs page to the memory cgroup of whoever wrote it; Renga has no memory cgroups, and a per-user-namespace share would need the owner carried down to ramfs's accounting (security review of R3b: left for the resource-limit work, not R3). Native programs and the rest of memory are not affected. Section 4.3 |
| `openat2()` with `RESOLVE_NO_XDEV` through a `/proc` magic link whose object is in the same `/proc` mount (`/proc/self/fd/<n>` of an open `/proc` file) | `EXDEV` | Linux's `nd_jump_link()` refuses only a jump into another mount; Renguin refuses every magic link under `RESOLVE_NO_XDEV` (stricter, fail-closed; `/proc` files opened by Renguin have no vnode to compare). Security review of R3b. Section 4.3 |
| A devpts slave opened while its master closes | The walk finds `/dev/pts/<n>` and opens Haiku's slave by vnode microseconds later. If in between the master is closed, the entry pruned (once a second, or at the instance's next lookup or `ptmx` open) and the pty taken by another program's `/dev/ptmx` open (a native terminal's included), the open reaches that program's slave and its input and output | Linux's devpts dentry keeps the pty until the open is done. Closing the window means opening the slave through the instance's reference to the master instead of by number, through the walk's result; all three events must fall inside the window. Security review of R3b; until R5's device work. Section 4.3 |
| `pivot_root()` with a `/proc` place | `EINVAL` | `/proc` entries have no vnode for a root position. Since R6 `chroot()` to a `/proc` directory gives an empty root instead (row above; section 9). Section 4.3 |
| `mount()` and `pivot_root()` in the first table | `EPERM` for every caller | It is Haiku's tree. Section 4.3 |
| `chroot()` to a `/proc` directory (R6) | An empty, read-only root in a mount namespace of the caller's own at once | `/proc` entries have no vnode; it is what Chromium's root becomes once its helper ends. Section 9 |
| `clone(CLONE_FS)` (R6) | A change reaches the other teams at their next system call; exec and `setns()` leave the share | Haiku keeps the root and working directory per team. Section 9 |
| `/proc/<pid>/fdinfo/<fd>` (R6) | No `mnt_id:` line; another team's position reads as 0 | Section 9 |
| `/dev/shm` (R6) | A Renguin tmpfs (one budget with every Renguin tmpfs) mounted at `/boot/system/var/renguin/shm`, mode 1777, the sticky bit kept by Renguin's unlink and rename; not listed in `/dev`'s directory, and absent in a mount namespace's devfs `/dev` unless bound | Haiku's devfs holds no files. Section 9 |
| `clone(CLONE_FS)` and another mount namespace (R6) | A multi-threaded team offered its partner's other namespace is killed | Section 9 |
| `chroot()` to a `/proc` directory by a multi-threaded process (R6) | `EINVAL` | Its empty root is a mount namespace of its own, and a Haiku team changes namespace only while single-threaded (its threads read it without a lock; re-review of PR #109, N1). Chromium's helper is single-threaded. Section 9 |
| A refused `unshare()` with `CLONE_FS` (given or implied) (R6) | The `clone(CLONE_FS)` share is left before the permission checks, so a call that then fails (`EPERM`) has still ended the sharing | Linux unshares the `fs_struct` only on success; leaving early is the stricter side and no target relies on sharing after a failed `unshare()`. Section 9 |
| `pwritev2()` with `iovcnt` 0 | Returns 0 before the descriptor is checked | Linux checks the descriptor first (`EBADF`); found by the R6 policy probe |
| `RLIMIT_AS`, `RLIMIT_DATA` | Accepted, not enforced | Haiku enforces `RLIMIT_NOFILE` only; Chromium's renderer limit is a defence in depth. Section 9 |

## 8. Review and testing obligations

**Each PR:**

- quotes the section of this note that it implements;
- adds a regression test for every rule it adds, shown failing on the old code. For an escape route,
  the test tries the escape from a confined team;
- runs the `renguin` suites and one default-profile boot run. R13a runs on every profile;
- is reviewed by a fresh reviewer who reads this note first;
- checks the Linux facts it relies on against the source of the Linux version that Renguin reports.
  The Linux facts in this note were written from the kernel sources and man pages it names. If a
  fact is wrong, the PR corrects this note.

**Linux's own test suites.** libseccomp's test suite (from the Debian root) and the namespace and
seccomp parts of LTP run as soon as they can (R1c and R19). Their pass counts are recorded and never
go down.

- **libseccomp (R1c):** libseccomp 2.6.0's live tests, built statically against Debian 13's
  `libseccomp.a` (`root/build-libseccomp-tests.sh`). `renguin.libseccomp_live` runs them as its
  `tests/regression` does. The count is 9 of 11, at runtime API level 4: the two `USER_NOTIF` tests
  need level 5 and are skipped. On Linux it is 11 of 11. The bpf-sim tests check libseccomp's
  generator against its own simulator and involve no kernel. They are not run, and the default root
  has no bash for their runner.

**Before R6 turns Chromium's sandbox on by default,** one review reads the whole chain end to end:

- entry;
- filter;
- namespaces;
- the exec rule;
- devices;
- `/proc`;
- helpers.

That review is its own PR comment.


## 9. Chromium's sandbox (R6)

Since R6 (batch 17) Linux Chromium runs with its own sandbox, both layers, as on a Linux desktop
without the set-uid helper. `--no-sandbox` is no longer in `/etc/chromium/renguin.conf`.

**What is on:**

| Layer | What Chromium does | What Renguin gives it |
| --- | --- | --- |
| Namespace sandbox (layer 1) | The browser starts the zygote with `clone(CLONE_NEWUSER \| CLONE_NEWPID \| CLONE_NEWNET)`; the child writes `deny` to `/proc/self/setgroups` and `0 <uid> 1` to its ID maps, then execs. The zygote, pid 1 of its PID namespace, forks an init reaper, then drops file system access (`ChrootToSafeEmptyDir()`: a `clone(CLONE_FS)` child `chroot()`s to `/proc/self/fdinfo/` and ends) and its capabilities. Renderers and other children are forked from it | R2's user namespaces and maps, R4's PID and network namespaces, `clone(CLONE_FS)` (`fsshare.cpp`), `/proc/<pid>/fdinfo`, and `chroot()` to a `/proc` directory as an empty root (section 4.3) |
| seccomp-bpf (layer 2) | Each sandboxed process installs its policy (renderer, GPU, utility, network) with `SECCOMP_FILTER_FLAG_TSYNC`; forbidden calls are `SECCOMP_RET_ERRNO` or `SECCOMP_RET_TRAP`, whose `SIGSYS` handler either emulates the call through the broker process (file access) or crashes the process with "seccomp-bpf failure in syscall" | R1's filters, TSYNC and `TRAP` with its siginfo (`si_syscall`, `si_arch`, `si_errno`, `rax` rolled back; section 3.5); R7's `ptrace` for the test |

`chrome://sandbox` reports "Layer 1 Sandbox: Namespace", PID and network namespaces "Yes",
"Seccomp-BPF sandbox: Yes", TSYNC "Yes" and "You are adequately sandboxed." (`renguin.chrome.sandbox_layers`,
read over the DevTools pipe; the same page as on a Linux host). A renderer's forbidden call
(`reboot()`, made through `ptrace`) gets `SIGSYS` with `SYS_SECCOMP`, the call's number and
`AUDIT_ARCH_X86_64`, and Chromium's handler ends the renderer (`renguin.chrome.sandbox_sigsys`).
A renderer that is still starting has not engaged its policy yet (Chromium's renderer does that in
`RendererMain`, after its fork from the zygote, and a spare renderer is made ahead of need), so
a call changed there runs: seen once (run 20261204-165953, a new renderer's `mprotect()`). The
probe then tries again, and every renderer whose call ran must trap 2 s later. That the kernel
re-checks a tracer's change at the syscall-enter-stop (Linux 4.8's order, section 5.2) is held by
`libc-seccomp-ptrace`: eight threads under a filter that traps `reboot()`, 4000 rewrites from
`mprotect()` and `getppid()`, every one trapped with `SYS_SECCOMP` and `si_syscall` 169, none run. The probe also reads the thread's `Seccomp:` line at each change (its tracer passes the read
check): a changed call that runs in a thread already showing `Seccomp: 2` fails
`chrome.sandbox_sigsys` (`RESULT unfiltered_with_seccomp`).

**The switch.** "chromium_no_sandbox" in the Renguin Manager (off by default, with a warning in its
label) puts `--no-sandbox` back, for troubleshooting; the launcher then says so once in the
terminal. The Manager's Settings tab says in one line whether Linux Chromium's sandbox is on, and,
when there is no GPU driver, that the GPU process runs unsandboxed (review of PR #109, finding 6).

**The empty root.** `/proc` directories have no vnode to be a root position. `chroot()` to one
(in the first table or in a mount namespace; `CAP_SYS_CHROOT` in the caller's user namespace as
usual) gives the caller what Chromium's root becomes once the child is gone: a new mount namespace
whose only mount is an empty, read-only, locked `mqueue` instance (nothing can be made in it,
`EPERM`), owned by the owner of the namespace the caller was in, so it gives the caller no new
`mount()` right (`renguin_ns_chroot_empty()`, `mountns.cpp`). The working directory stays where it
was until the program moves it, as on Linux.

**`clone(CLONE_FS)`.** Haiku keeps the root and the working directory per team, so the share is a
record the teams hold (`fsshare.cpp`): `chroot()`, `chdir()`, `fchdir()` and `umask()` of one team
put the state into it; the others take it over at the entry of their next system call. A team in a
system call meanwhile (the zygote waits in `wait4()`) sees it when the call returns. The working
directory is handed over by vnode (`vfs_set_cwd_vnode()`), so a directory of mode 0111 is no
obstacle and no descriptor slot is used. A team moves into another mount namespace this way only
while it is single-threaded, as `unshare()` and `setns()` require (its other threads read the
team's namespace without a lock; review of PR #109, finding 1, a use-after-free reproduced as a
panic). A team that cannot take the change over (multi-threaded and offered another namespace; in
a namespace and offered the first table's state) is killed, and the call that found the change
does not run (fail closed, rule 2.1; findings 3 and 4). Exec, the team's end, `unshare()` with
`CLONE_FS` (asked for, or implied by `CLONE_NEWUSER` or `CLONE_NEWNS`, as Linux's `unshare_fs()`),
and `setns()` into a mount namespace or back to the first table leave the share; `setns()` into a
user namespace is `EINVAL` while the share has another member, as Linux's `userns_install()`
(finding 2: otherwise a partner with every capability in a user namespace of its own could move
this team's root or working directory, the CVE-2013-1858 class). `pivot_root()` publishes its
result, so an older pending change cannot bring the old root back (finding 4).

**Deviations that remain** (also in section 7):

| Linux | Renguin | Why |
| --- | --- | --- |
| `chroot()` to a `/proc` directory roots the caller in that live directory | An empty, read-only directory at once, in a mount namespace of its own (`/proc/<pid>/ns/mnt` differs from the parent's) | `/proc` entries have no vnode; Chromium only needs the empty root it gets once the child ends |
| `clone(CLONE_FS)` shares one `fs_struct` at every moment | The others take a change over at their next system call | Haiku keeps the root and working directory per team; no system call of a sharing team runs in between |
| `fs_struct` stays shared across exec; `setns()` into a mount namespace refuses a shared one (`EINVAL`) | Exec and `setns()` into a mount namespace leave the share | Nothing in the targets shares across exec; leaving is the stricter side |
| A multi-threaded process sharing an `fs_struct` follows its partner into another mount namespace | It is killed instead | Haiku's teams keep one namespace for all threads, read without a lock (finding 1) |
| `/proc/<pid>/fdinfo/<fd>` has `mnt_id:` and the position of any process | No `mnt_id:` line; another team's position reads as 0 | Mount IDs belong to a namespace's table; Haiku does not give another team's position |
| The network namespace has a loopback of its own | Section 4.4: no route off the host, the host's loopback tagged per namespace | R5's per-namespace loopback |
| GPU process | Without a DRM render node: `--disable-gpu` (software compositing) and `--disable-gpu-sandbox`: the GPU process runs without its seccomp-bpf policy and broker | Alpine's Chromium 158 with musl 1.2.6 loses its software GPU process to its own policy on Linux too (checked on a Linux host: the shared memory's `/proc/self/fd` reopen is refused by the broker, the `/dev/shm` fallback's `fallocate()` by the policy, and `pwrite()` is musl's `pwritev2(RWF_NOAPPEND)`, which the policy traps). Web content, the network service and the utility processes keep both layers. Goes with the GPU item of batch 20 (a render node), or with a fixed Chromium package |

**Gaps found and fixed in R6** (each with a regression test):

- `clone()` with `CLONE_FS` for a new process was `ENOSYS` (the zygote's `ChrootToSafeEmptyDir()`):
  `fsshare.cpp`, `libc-chromens` share;
- `/proc/<pid>/fdinfo` did not exist (`ENOENT`, so the `chroot()` failed): `procfs.cpp`, with
  the ptrace read check for another team's (Linux's `proc_fdinfo_access_allowed()`),
  `libc-chromens` fdinfo;
- `chroot()` to a `/proc` directory was `EINVAL` in both kinds of table: the empty root,
  `libc-chromens` empty;
- a `/proc` directory descriptor opened before the move into a table without a `/proc` mount found
  nothing (`ENOENT`; the zygote's `ProcUtil::HasOpenDirectory(proc_fd)` CHECKs it): it reaches
  `/proc` again, inside `/proc` and `/sys` only (`renguin_proc_path()` accepts a joined path that
  normalises into `/sys`, review of PR #109, finding 7; Linux's `..` from an outside descriptor
  reaches the whole tree), a link at the end followed by vnode, one inside the path not found
  (`mountns.cpp`), `libc-chromens` empty;
- windowed Chromium quit after three GPU process crashes ("seccomp-bpf failure in syscall
  nr=0x148"); the same happens on a Linux host with the same package and flags (row "GPU process"
  above), so `renguin.conf` adds `--disable-gpu-sandbox` where it adds `--disable-gpu`
  (`linux_apps.chromium_flags`);
- there was no `/dev/shm`, which Linux always has and Chromium uses for shared memory files
  (`base::GetShmemTempDir()`; its GPU broker allows it and refuses `/tmp`). `/dev/shm` is now a
  Renguin tmpfs, mode 1777, in the one budget of every Renguin tmpfs (half the memory, as Linux's
  `/dev/shm`), mounted at `/boot/system/var/renguin/shm` (`path.cpp`), `libc-chromens` shm.
  Review of PR #109, finding 5, and re-review N2: the kernel makes the mount point and the
  directory above it (0755, root's) in `/boot/system/var`, which only root may change, so no
  other user can swap a name for a link between the check and the mount (the first place, in
  the 0777 `/var/shared_memory`, allowed that); it takes each only if `lstat()` shows a directory
  owned by root and writable by no one else (mode & 022 clear), never changes the mode of what
  it finds, checks after the mount that the name itself (not followed) is the new volume (else
  unmounts it), unmounts a volume only when the name is known to lead to another one (none is
  leaked; a check that merely fails, such as `ENOMEM`, leaves the live `/dev/shm` mounted and
  fails that one call), and otherwise leaves `/dev/shm` absent.
  Renguin's `unlink()`, `rmdir()` and `rename()` keep the sticky bit there, in the first table
  and through a mount namespace's walk (re-review N3): only the owner or root removes or replaces
  an entry, `libc-chromens sticky` (as root, `RENGUIN_ROOT=1`, against uid 65534). In a mount
  namespace whose `/dev` comes from the first table it is not there unless bound (a deviation).

**Review of PR #109** (the section 8 end-to-end review): findings 1-7 fixed as above, with
`libc-chromens` leave, cwd0111, pivot, `libc-chromens uaf 300` (run on `--smp 2`; the old code
panicked in `get_table()`), `libc-chromens sticky` and `renguin_manager.chromium_sandbox`.
The re-review's N1 (the same use-after-free through `chroot()` to a `/proc` directory by a
multi-threaded team, without `CLONE_FS`) is closed in `enter()` itself, which every route into a
mount namespace takes: a multi-threaded team is refused there (`chroot()` returns `EINVAL`),
`libc-chromens uaf2 300`; N2 and N3 as above.

**Checked and found working** (no change): `SIGSYS` delivery with `si_syscall`, `si_arch`,
`si_errno` and the rolled-back `rax`, through Chromium's own handler; TSYNC; the ID maps and
`setgroups`; capabilities kept by an exec as root of a user namespace; `getrandom`, `madvise`,
`statx`, `faccessat2`, `sched_*` (crashpad's "sched_getscheduler: Function not implemented" is
musl's own stub, not a system call); `prlimit64` (see below).

**Deviations found on the way** (also in section 7): `RLIMIT_AS` and `RLIMIT_DATA`, which Chromium's
renderers lower as a defence in depth, are accepted and read back but not enforced (Haiku enforces
`RLIMIT_NOFILE` only); `get_mempolicy` is `ENOSYS` (Chromium falls back).

**Tests.** `libc-chromens` (Chromium's namespace steps, expectations checked on a Linux host),
`renguin.chrome.sandbox_layers`, `chrome.sandbox_sigsys`, `chrome.sandbox_page`, and the existing
`chrome.dump_dom_multi`, `chrome.window_multi` and `chrome.usable_*`, which now run sandboxed
(`chrome.dump_dom`, `--single-process`, keeps `--no-sandbox`: one process has no zygote);
`linux_apps.chromium_flags`, `chromium_launcher` and `renguin_manager.chromium_sandbox` for the
flags, the switch and the Manager's line.

**Not tested in QEMU** (hardware, on the R6 PR's list): a day of browsing, video, downloads.
