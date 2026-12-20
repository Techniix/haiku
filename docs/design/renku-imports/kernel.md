# RenkuOS scan: kernel (kernel core, libroot, runtime_loader, boot)

Slice: `slice-kernel.json`, 109 units, RenkuOS up to `25d5ad3271`. Compared against Renga `origin/ce/main`,
upstream `haiku-upstream/master` (2026-12-13) and `origin/batch/18-native-futex` (PR #144, not merged).
Renga is x86_64 only (roadmap, 2026-11-09), so arm, arm64 and riscv64-only units are skipped as one group.

Short names used below: "upstream X" means the Haiku commit X on `haiku-upstream/master`, which is not in
`origin/ce/main` unless said otherwise. Every "bug present" claim was checked in the named function on
`origin/ce/main`.

## 1. Ledger

### 1.1 M-9 special-attention items

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| fe3c32d99b (direct, not in this slice; = upstream 71c5a4464f) | kernel/thread, signal | thread_suspend(): the suspend flag must be prepared under the signal lock in handle_signals(), not after it (lost SIGCONT: a stopped thread never wakes up) | Bug present: `headers/private/kernel/thread.h:thread_suspend(bool alreadyPrepared)` still prepares itself, and `signal.cpp:handle_signals` (line ~1206) checks pending CONTINUE/KILL without `thread_prepare_suspend()`. Same on `origin/batch/18-native-futex` | upstream (71c5a4464f) | a | yes (kernel, headers/private only) | none | MIT |
| 7f28194805 (direct, not in this slice; = upstream 2de4519e49) | kernel/signal | send_signal_to_thread_locked(SIGKILL): clear `going_to_suspend` on the main thread it wakes, not on the target | Bug present: `signal.cpp:send_signal_to_thread_locked` line 1532 `thread->going_to_suspend = false;` (the team path at line 1789 is already right). Same on the futex branch | upstream (2de4519e49) | a | yes | none | MIT |
| #1096 | kernel/vm | unlock_memory_etc() must not take a range another thread is still wiring | Bug present (`VMArea.cpp:VMArea::Unwire`, `vm.cpp:lock_memory_etc`); upstream 0dcba6ca56 is the simpler fix | upstream (0dcba6ca56) + take `mlock_race_test.c` | a | yes | mlock_race_test (runs in harness) | MIT |
| #903 | kernel/slab | object_depot_store() must not wait for memory to get a magazine on free | Bug present (`ObjectDepot.cpp:object_depot_store`, `alloc_magazine(depot, flags)`); upstream 7be82c7b76 is the same fix | upstream (7be82c7b76) | a | yes | none | MIT |
| #1034 | libroot/malloc | 16 OpenBSD malloc pools, MALLOC_OPTIONS, pool mutexes padded apart | Renga: 8 pools, packed `sMallocMutexes[]`, no changes since base; upstream has nothing | taken (batch 21, M-22 a; c3359d597f, 1b28b1f309), after upstream 13af6e77f2; MALLOC_OPTIONS parser kept (relay) | a | no | harness: malloc_pools_test (posix_compat: options, 32 threads with fork) | ISC (malloc.c), MIT |

### 1.2 VM, file cache, slab, swap

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #1144 | kernel/vm | Don't move busy pages when cut_area() splits an area | Bug present; upstream fixes it at the readers: 4ad90fcb23, f00aecf496, ff30a78e5c, a116e0ca14 | upstream (those 4, in order) + take `mmap_cut_busy_test.c`; skip Renku's vm.cpp rewrite | a | yes | mmap_cut_busy_test (harness) | MIT |
| #1084 | kernel/vm | delete_area() writes back only the area's modified pages (O(pages x mappings) on munmap) | Bug present (`vm.cpp:delete_area` `WriteModified()`); upstream 573460036c same idea | upstream (573460036c) | a | yes | none | MIT |
| #1085 | kernel/cache | do_cache_io() writes the pending gap before WaitIfOverQuota() unlocks (InsertPage double-page panic) | Bug present (`file_cache.cpp:do_cache_io` ~850); upstream 3a2a886f5a | upstream (3a2a886f5a) | a | yes | none | MIT |
| #960 | kernel/vm | Page write duration >= 1 us; fair share of the global modified-page quota (USB stall) | Bug present (`vm_page_writer.cpp` unchanged); upstream 562b4f3efb, 3c4dd2a509, 8f0f66a250; fair share not upstream | upstream (3) + port fair-share hunk of 0044fed609 | a | yes | none | MIT |
| #996 | kernel/vm | Page writer completes, not writes, a held-over page the cache removed meanwhile | Bug present (`vm_page_writer.cpp:vm_page_write_modified_page_range` ~858); not upstream | take (after #322) | a | yes | none | MIT |
| #322 | kernel/vm | Look the iterator position up again after writing unlocked | Bug present, same function ~795; not upstream | take | a | yes | none | MIT |
| #966 (6) | kernel/vm | Swap slot and reservation accounting fixes, stress test | Bugs present (`VMAnonymousCache.cpp`: negative reserve, `_MergeSwapPages`, swap commit in pages); upstream has 9d13d662f7, f00aecf496 only | port: take b5c15386dd, b6af0864bf, a04cde1c2c; rebase 0f9de0abe5 on 9d13d662f7; 8ab6421054 via upstream f00aecf496 | a | yes | swap_leak_test (needs swap in QEMU) | MIT |
| #837 | kernel/vm | munmap() split keeps the tail mapped and moves its wired ranges (DMA panics) | Bug present (`vm.cpp:cut_area` unmaps the whole rest); not upstream | port (conflicts with Renga f471d4b730 vm_wire_page changes) | a | yes | mmap_cut_wired_test (harness) | MIT |
| #756 | kernel/vm | reserve_pages() skips locked caches | Bug present (`vm_page.cpp:reserve_pages`); upstream afc9c24540 identical | upstream (afc9c24540) | a | yes | none | MIT |
| #563 | kernel/vm | Page writer writes back on timeout again (data lost at power-off) | Bug present (`vm_page_writer.cpp:_PageWriter` `continue`); upstream 8ee2718f06 identical | upstream 8ee2718f06 taken (batch 21, M-22 a); arm64 boot script skipped | a | yes | arm64 script only | MIT |
| #427 | kernel/vm | resize_area() refuses to shrink a cache another team maps (client can crash app_server) | Bug present (`vm.cpp:vm_resize_area`); not upstream | take, after an app_server area-flow harness run (architect) | a | yes | resize_area_tests additions | MIT |
| #343 | kernel/vm | Shadowed pages leave MODIFIED before being freed on cache merge | Bug present (`VMCache.cpp:RemovePage`); upstream 85b1dea534 fixes it centrally | upstream 85b1dea534 taken (batch 21, M-22 a) | a | yes | none | MIT |
| #55 | kernel/vm | Reserved-area randomisation underflow guard | Present; upstream fe7c26db4d (matters on 32-bit only) | upstream (fe7c26db4d) | a | yes | none | MIT |

### 1.3 VFS, file descriptors, events, IPC, debugger

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #1093 | kernel/vfs | chroot() to a non-directory fails with ENOTDIR | Bug present: `vfs.cpp:_user_change_root` takes any vnode; not upstream | take (4 lines) | a | yes | none (stress-ng) | MIT |
| #1087 | kernel/vfs | publish_vnode() error cleanup walks from the deepest created layer (NULL deref on pipe() under memory pressure) | Bug present: `vfs.cpp:publish_vnode` line ~4226 `while (subVolume->super_volume != volume)`; not upstream | take | a | yes | none (stress-ng) | MIT |
| #1095 | kernel/fd | dup()/F_DUPFD/dup_foreign_fd must not reopen a descriptor closed meanwhile (double close hook) | Bug present: `fd.cpp:dup_fd`, `dup_foreign_fd`, `vfs.cpp:common_fcntl` F_DUPFD. Upstream c828ab397b (+ 448b7c87d5, de0a9cb5a0), written after Renku's report | upstream c828ab397b, 448b7c87d5, de0a9cb5a0 taken (batch 21, M-22 a); F_DUPFD and pidfd_getfd had the same window, closed by Renga (c423494a46); SCM_RIGHTS uses get_open_fd() and is safe | a | yes (VFS fixes component) | harness: fd_dup_race_test (posix_compat; dup, F_DUPFD, pidfd_getfd) | MIT |
| #911 (2) | kernel/debug, port, fd, thread | Profiler only into the debugger's writable area; writev_port zero-fill; close_range CLOEXEC size under lock; unblock_thread same team only | All four bugs present (`user_debugger.cpp:debug_nub_thread`, `port.cpp:writev_port_etc`, `fd.cpp:common_close_range`, `thread.cpp:user_unblock_thread`). Upstream 996f283a6d (team check), c8e9593957 (rejects short iovecs), 919e147527, 1e42d5ca47 | upstream (4 commits) + port the B_WRITE_AREA check of 63f8b92d48; drop the syscall_filter.cpp hunk (Renku-only file) | a | yes | none | MIT |
| #933 (2) | kernel/events, elf | event_queue: bound select/wait buffers, copy back only filled events, refuse semaphores; elf: no symhash use for GNU-hash-only images | event_queue bugs present (`event_queue.cpp:_user_event_queue_select/_wait`: unbounded BStackOrHeapArray, uninitialised infos copied to userland). elf: upstream b31328a073 covers the debugger walks, not `elf_read_kernel_image_symbols` (`symhash[1]`) | port d297cf1571 (event_queue); upstream b31328a073 + port `elf_count_symbols` | a | yes | none | MIT |
| #893 | kernel/vfs, device_manager | get_dir_path_and_leaf() one-byte overrun at max path; DM syscalls trusted user cookies | vfs bug present (`vfs.cpp:get_dir_path_and_leaf`, also upstream). Device manager part: have (Renga and upstream use node IDs, eb20dfd1a5, and take sLock) | port (vfs hunk only) | a | yes | none | MIT |
| #875 | kernel/devfs | A new node replaces an empty directory at its path (USB device on a former hub port invisible to listusb/USB Kit) | Bug present: `devfs.cpp:new_node`; upstream same code | port | b | yes | none | MIT (from Media-OS) |
| #151 | kernel/socket | Take the stack-interface reference before publishing accept/socketpair FDs | Bug present: `socket.cpp:common_accept` (create_socket_fd before get_stack_interface_module), `common_socketpair`; upstream same | port (socket.cpp carries Renga AF_UNIX/Renguin changes) | a | yes | test in Renku | MIT |
| #448 | kernel/module | module_init_post_boot_device() finds pre-loaded file system modules ("failed to normalize path") | Present (`module.cpp`, only kernel/boot searched); log noise and bare module path | port (low) | a | yes | none | MIT |
| #449 (2) | kernel/file_cache | Cache module only from settings ("Search for file_cache/launch_speedup/v1 failed" at every boot) | Present (`file_cache.cpp:file_cache_init_post_boot_device`) | skip: boot log noise only; revisit if a cache module ever ships | - | yes | none | MIT |

### 1.4 Interrupts, scheduler, device manager, legacy drivers, x86 platform

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #608 | kernel/interrupts | Don't update the load of an interrupt vector being freed (panic at 0x1c when a Wi-Fi driver is reloaded while interrupting) | Bug present: `interrupts.cpp:update_int_load` and `free_io_interrupt_vectors`; upstream same | take | a | yes | none | MIT |
| #533 | kernel/legacy_drivers | Fail the open of a device the reloaded driver dropped (hooks of unloaded image) | Bug present: `legacy_drivers.cpp:LegacyDevice::InitDevice` | port (file carries Renga driver_override work) | a | yes | none | MIT |
| #515 | kernel/legacy_drivers | Keep counting users of a published device (driver reloaded under an open file, put_fd panic) | Bug present: `legacy_drivers.cpp:LegacyDevice::UninitDevice` sets fDriver NULL | port (with #533) | a | yes | none | MIT |
| #985 | kernel/legacy_drivers | get_priority(): most specific directory first, whole path components (non-packaged copies get system priority) | Bug present: `legacy_drivers.cpp:get_priority` prefix match; Renga's `add_driver()` gates its older-copy check on `priority > 0`, so `/boot/system/non-packaged` copies get 0 and skip it | **done** (batch 20, driver choice piece 1c: `get_priority()` hunk ported; Renga's older-copy rule replaced by the policy copy rule) | a | yes | driver_choice_test (copies), driver_override_test, wlan_reload | MIT |
| #972 | kernel/acpi irq routing | One PCI function without a _PRT entry no longer disables all IO-APIC routing | Bug present: `acpi_irq_routing_table.cpp:ensure_all_functions_matched` returns B_ERROR | taken (batch 21, M-22 a; merge b49db1ee36, first parent) | a | yes | none (Bay Trail hardware) | MIT |
| #619 (2) | kernel/scheduler, locks, nvmm | Per-thread preemption-disable count for NVMM; rw_lock waiters re-wait when woken without the lock; destroy clears them; no requeue of blocking threads outside their mask | NVMM per-CPU count bug present (`nvmm_haiku.cpp` os_preempt_disable uses `cpu->reschedule_disabled`; `scheduler.cpp:scheduler_reschedule`); requeue part: have (Renga 25c8548df1); rw_lock part present (`lock.cpp:rw_lock_wait`) | port (preemption count + rw_lock parts; not the scheduler mask hunk) | a | yes | h_preempt_race.c (NVMM test) | MIT (airos-works) |
| #622 | kernel/scheduler | Divide by core CPU count only when > 0 (CPU being disabled) | Present (`low_latency.cpp`/`power_saving.cpp:rebalance`, `scheduler_cpu.h:GetLoad`); upstream e12380446d reworks CPU disabling | upstream (e12380446d, 62649c46db) first, then port the guard if still reachable | a | yes | scheduler_cpu_count_test | MIT (airos-works) |
| #430 | kernel/scheduler | Rebalance on uncapped core load | Renga's `CoreEntry::GetLoad` is not capped (the cap was Renku's own) | skip: Renga not affected | - | yes | none | MIT |
| #392 (2) | kernel/scheduler | pack_irqs() stops when an IRQ can't move | Same loop in Renga, but x86 `arch_int_assign_to_cpu` always moves, so it cannot spin on x86_64 | skip: ARM-only hazard | - | yes | none | MIT |
| #244 | kernel/x86 ioapic | IO-APICs with more than 64 pins | upstream ba9ac2e42e (FixedSizeBitmap, 120) | upstream (ba9ac2e42e) | a | yes | none | MIT |
| #269, #307 | kernel/cpu idle | cpu_block_deep_idle() for Bay Trail P-Unit I2C | No caller in Renga (needs Renku's pch_i2c) | skip: no consumer; take with a Bay Trail I2C driver later (d) | d | yes | none | MIT |
| #191 | device_manager | get_next_child_node() loop | have (base 4aae8640c9) | have | - | - | - | - |
| #85 | device_manager | No driver probe while the node tree is being built | have (base 4ba146f868, `device_manager_probe` returns B_NO_INIT until the root is registered) | have | - | - | - | - |
| #346 (2) | nvme_disk | B_GET_DEVICE_NAME/SERIAL from trimmed copies (Renga reads unterminated, space-padded Identify fields and cuts the last character) | Renga = upstream 8564207c29 (`nvme_disk.cpp:nvme_disk_ioctl` user_strlcpy from `cdata.mn`/`cdata.sn`) | port nvme_disk.cpp hunk; skip UPSTREAM.md | a | yes (drivers) | none | MIT |

### 1.5 x86_64 arch, signals, exec, debugging

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #1086 | kernel/thread | Forked thread's TLS written through user_memcpy (failed CoW copy panicked) | Bug present: `thread.cpp:enter_userspace` fork branch (inside `if (!foreignABI)`); upstream 2a49522286 (lock_memory) | upstream (2a49522286, adapted to the `!foreignABI` block; also free `forkArgs` on its early return, which upstream leaks) | a | yes | none (stress-ng) | MIT |
| #974 (2) | kernel/debug, team, thread | Ignore set-id bits on exec while debugged; send_data semaphore leak; copy_user_process_args string lower bound | All present: `usergroup.cpp:update_set_id_user_and_group`, `user_debugger.cpp:_user_install_team_debugger` (uid checked before lock), `thread.cpp:send_data_etc`, `team.cpp:copy_user_process_args` (`stringBase` in bytes). Upstream 405b14174e, 174c954ead; stringBase still wrong upstream | upstream (405b14174e, 174c954ead) + port the stringBase one-liner | a | yes | none | MIT |
| #949 | kernel/thread | User-supplied stacks: ignore guard size, stack must end in userland | Missing (`thread.cpp:create_thread_user_stack`); upstream 705c64820a + 374ddf4723 | upstream | a | yes | none | MIT |
| 47d0f76538 (direct) | kernel/signal, vm, x86 | Range checks for signal frames and sigaltstack; kill team on unwritable frame; B_ALREADY_WIRED from userland; exact-address wrap; transfer_area/clone/map_file checks | Present: `x86/64/thread.cpp:arch_setup_signal_frame` (no check on user rsp), `signal.cpp:_user_set_signal_stack` (ss_sp only), `vm.cpp:vm_create_anonymous_area` (ASSERT only), `VMUserAddressSpace::InsertArea`. FPU sanitize: have (`x86_sanitize_user_fpu_state`); Renguin frames safe (`renguin_copy_out`). Upstream cc201c7295, dffa397b10, 6aede0afb0, e5b8d62aff | upstream (4) + port the rest (kill on setup failure in handle_signals, transfer_area protection restore, map_file check, kernel B_EXACT_ADDRESS refusal) | a | yes | none | MIT |
| #691 | kernel/team, signal | Any thread may exec (hand-over to the main thread via SIGKILLTHR) | Gap: `team.cpp:exec_team` returns B_NOT_ALLOWED for non-main threads; Renguin `renguin_sys_execve` refuses on purpose. Not upstream | port later (touches Renguin exec and the futex branch's `thread_reset_for_exec`) | d | yes | exec_from_thread_test (harness) | MIT |
| #696 | kernel/team | Delete the team when fork()/load_image() fail (fd and pipe leak) | Bug present (`team.cpp:fork_team`, `load_image_internal` error paths); upstream c5dc98046f | upstream (merge around Renguin hunks in fork_team) | a | yes | none | MIT |
| #631 | x86_64 debug, signal | Native int3/single-step raise SIGTRAP when handled; SIGTRAP non-deferrable; fork child clears TF | Renga has it only for foreign-ABI threads (d08b600ed3, 82b5d5fc8a); `NON_DEFERRABLE_SIGNALS` lacks SIGTRAP | port (native branch beside Renguin's), after #629 | d | yes (+ headers/posix comment) | x86_64_trap_signals_test | MIT |
| #629 | x86_64 debug | Per-thread DR0-3/DR7 (THREAD_SET_DEBUG_REGISTERS); RF only on faults; dr6 in signal frame byte 488 | Missing; Renguin ptrace refuses DR7 enables (`ptrace.cpp:poke_user`); Renga sets RF on every user entry | option (also unlocks Renguin ptrace hardware breakpoints) | d | yes (headers/posix signal.h spare bytes) | x86_64_debug_registers_test | MIT |
| f8e6f71321 (direct) | x86_64 | Per-team LDT for native WoW64 Wine | Renga has team LDTs and per-CPU GDTs for foreign i386 threads (9fde389d05, 834af409cd), different design | skip: have the infrastructure; native API only if native Haiku Wine becomes a goal | d | yes | x86_64_segments_test | MIT |
| #627 | x86_64 | Per-thread FS/DS/ES and FS base for 32-bit code | Renga keeps them for foreign i386 threads (9fde389d05, 834af409cd) | skip: as above | d | yes | x86_64_segments_test | MIT |
| #543 | kernel/debug | `_kern_kernel_debugger("@!cmds; continue")` runs the commands and leaves KDL | Bug present: `debug.cpp:_user_kernel_debugger` passes the message as prefix, commands never run; not upstream | port (debug.cpp has Renga KDL keyboard/F-59 changes); useful for the harness | a | yes | none | MIT |
| c5d9f35d4f (direct) | x86_64 | Refuse a non-canonical THREAD_SET_GS_BASE (WRMSR #GP in kernel) | Bug present: `x86/64/thread.cpp:arch_thread_control` writes any base (verified); upstream 118a0878cd + 5fe869c351 (also in #763) | upstream | a | yes | none | MIT |
| 64e83ef433 (direct) | x86_64 signal | Handler runs with 64-bit CS/SS | have (R13a, `arch_setup_signal_frame`); upstream 16283ed860 | have | - | - | - | MIT |
| e811fa41d4 (direct) | x86_64 | CSTAR always points at a SYSCALL handler | have (c6bd8a79ad); upstream c856d8a3d6 | have | - | - | - | MIT |
| 14e215e639 (direct) | x86_64 sigreturn | Validate CS/SS/RIP on sigreturn and debugger writes | have (0fd54526ee, `x86_is_valid_user_ip`); upstream 57c84c0f5c/4dc8b54690 (do not take 4dc8b54690) | have | - | - | - | MIT |
| #374 (4) | x86_64 signal | (a) slow syscall exit keeps restored FPU state; (b) never rewind a frame that did not stop at a syscall | (a) have (d7f5924922). (b) bug present: `arch_setup_signal_frame` keeps restart flags for interrupt frames, `interrupts.S:intr_bottom_user` does not clear RESTART_SYSCALL; upstream ef47e4adbb related, also missing | port (b) + signal_suspend_resume_test; add signal_fpu_test as regression test | a | yes | 2 signal tests (harness) | MIT (airos-works, Haiku Inc.) |
| #186 | kernel syscalls, libroot, OS.h | restrict_syscalls(): native per-team syscall-group filter (pledge-like) | Renga: seccomp for Renguin teams only | option (architect: native pledge API vs seccomp for native teams) | d | yes (headers/os, x86_64 entry asm) | follow-up only | MIT |

### 1.6 libroot, runtime_loader, headers

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #1091 | headers/posix/arch/x86 | 32-bit feclearexcept() stores MXCSR in a 32-bit variable (stack overwrite) | Present in Renga and upstream (`fenv.h` `short __mxcsr`); x86_64 header fine | take (trivial; for the planned 32-bit layer) | a | yes | none | BSD |
| #763 (51) | mixed | Upstream cherry-picks; the 3 non-identical ones are cherry-picks of upstream 4899228375, 5fe869c351, 118a0878cd | Renga lacks 48. Kernel ones: 118a0878cd + 5fe869c351 (GS base checks), 396fd78244 (page run inversion), 97e989a94c (xsi_sem), a3e31ee8e2, 10de8dc5e2, 83a89f3ba7, b3dc1ec46a, 3f75804949, fd31306519, 4d3d5870a3, 03d04be7d6, 83ed9ab813, KMessage sizes, CR4 series, runtime_loader TLS 6a03976b77 + 4ba7c73f20. Renga better: 051657410e (db469347b8), 238aaace09 | upstream (except 051657410e, 238aaace09: have) | a | yes | fd31306519 test | MIT |
| #731 | libroot/wchar | btowc() thread-safe | Bug present; not upstream | take | a | no | wchar_thread_test | MIT |
| #667 | libroot/wchar | mbstowcs()/wcstombs() thread-safe | Bug present; not upstream | take (with #731) | a | no | wchar_thread_test | MIT |
| #692 | libroot/malloc | malloc_usable_size(): guarded heap hook, NULL | Not in Renga; upstream dfd2aae8fa does the NULL-hook part | upstream (dfd2aae8fa) + port NULL return and guarded-heap hook | a | no | malloc_usable_size_test | MIT |
| #674 | libroot | exit() does not run pthread key destructors | Bug present (`exit.cpp:exit` calls `_thread_do_exit_work()`) | port (keep Renga's `__cxa_thread_call_dtors`, 82cd465465) | a | no | pthread_key_exit_test | MIT |
| #673 (2) | libroot fork/vfork | Env lock across fork/vfork; heap locks across vfork | Present (`fork.c:vfork` bare `_kern_fork()`); upstream de8ccdbaa9 covers vfork heap locks only | taken (batch 21, M-22 a): upstream de8ccdbaa9, then Renku b6b848651c (vfork, superset of upstream) and 4cd3400d39 (fork env lock) | a | no | 3 tests; harness: fork_env_test (posix_compat) | MIT |
| #767 | libroot/syslog | Clamp vsnprintf length (stack overflow) | Present (`syslog.cpp:send_syslog_message`); upstream dc16dab659 fuller | upstream (dc16dab659, fae7e50c29, 1200d7580c) | a | no | none | MIT |
| #676 | runtime_loader | Accept lld's segment layout | x86_64 MAX_PAGE_SIZE 2 MiB makes it unreachable | skip: arm64-only in practice | - | yes | manual | MIT |
| #519 (5) | libroot/locale | Locale tables published after init; thread locale slot cleared | Present (`LocaleBackend.cpp:LoadBackend`, `ICUCtypeData.cpp`, `LocaleInternal.cpp:DestroyThreadLocale`); upstream e5f4971526, 8fafa9a9d8, 2a1f37c632 | upstream (3) + take the 2 tests | a | no | locale_startup_race_test, locale_thread_exit_test | MIT |

### 1.7 Boot loader (x86_64 and shared EFI)

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #885 | boot/efi x86_64 | Load the final page tables before starting the other CPUs (MacBookPro14,1 hangs with SMP) | Missing: `efi/arch/x86_64/arch_start.cpp:arch_start_kernel` calls smp_boot_other_cpus() on firmware tables; upstream same | take (8 lines) | a | yes | hardware only | MIT |
| #154, 455beb14c9 only | boot/efi | EfiDevice::ReadAt() reads through a 256 KiB bounce buffer, not a stack VLA sized after the request | Present: `efi/devices.cpp:EfiDevice::ReadAt` `char readBuffer[numBlocks * BlockSize()]` on the firmware stack | port (devices.cpp carries Renga 4b26e67763); the other 4 commits are arm64 | a | yes | none | MIT |
| #133 | boot/efi, drivesetup | Apple EFI (MacBook7,1): load-option parser loop, network only on request, boot disk first, 30 s boot-volume rescan, loader syslog buffer, DriveSetup layout | Renga has its own boot-disk choice (4b26e67763) and boot counting | port selected parts (parser loop, network on request) after review; skip DriveSetup layout | d | yes | hardware only | MIT |
| #182 (3), #245, #489 | boot/efi x86 (32-bit) | 32-bit EFI loader starts a 64-bit kernel, with its APs (Bay Trail, old Macs) | Renga ships only the x86_64 EFI loader | option: lets x86_64 Renga boot on 32-bit-only UEFI; large, architect to decide | d | yes (boot, build/jam) | QEMU hybrid workflow in Renku | MIT (davidkaroly/haiku) |
| #516 | boot/efi | Boot menu switch for dual 32/64-bit Bay Trail firmware | none | skip: device-specific (Teclast/Wisky); revisit with #182 | d | yes | none | MIT |
| #33 (2) | boot/x86 | Bounded AP start-up on 32-bit Atom Z520 | gated to a no-long-mode CPU | skip: 32-bit only | - | yes | none | MIT |
| #83 | boot/efi x86 (32-bit) | Identity VirtualStart for runtime descriptors before SetVirtualAddressMap | 32-bit EFI loader only, no commit message, unsigned title | skip: 32-bit loader only; the x86_64 loader already does it (`efi/arch/x86_64/arch_mmu.cpp` line 119) | - | yes | none | unknown header (MIT file) |
| #138 (2) | headers/private/kernel/boot | 2176-line images.h and its preprocessor removal | generated header | skip: generated content, no description | - | no | none | n/a |

### 1.8 Grouped rows

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
|---|---|---|---|---|---|---|---|---|
| #573, #574, #579, #552, #709, #566, #564, #577, #576 (4 of 5), #562, #486, #575, #540, #523, #490, #510, #511, #461, #478, #477, #459, #417, #403, #394, #161, #160, #154 (4 of 5), #196, #677, #720, #487 | arm, arm64, riscv64 kernel, boot, libroot | arm64 memcpy, TLB batching, PinePhone/JH7110/A64/Tegra bring-up, GIC, PSCI, icache, TLSDESC, swap_float, commpage ASSERT, debug UART | Renga is x86_64 only | skip: architecture Renga does not build. Keep for a future arm64 port | - | yes | several arm64 tests | MIT |
| #572 | build, kernel | HAIKU_KDEBUG_LEVEL build variable; arm64 nightlies at level 1 | Renga sets its level in its own build profile | skip: arm64 profile; the variable could be an option later | - | yes (build/jam) | none | MIT |

Decision counts (one primary decision per slice unit, 109): take 12, upstream 25, port 19, option 5, have 5,
skip 43 (31 of them arm, arm64 and riscv64 units). The two M-9 upstream signal fixes in 1.1 are extra rows
outside the slice.

## 2. Ranked list (highest value at the lowest risk first)

1. **Upstream cc201c7295 + dffa397b10 (from 47d0f76538): signal frame range checks.** A native program can point
   its stack (or sigaltstack) at kernel memory and the kernel writes the signal frame there. Evidence:
   `src/system/kernel/arch/x86/64/thread.cpp:arch_setup_signal_frame` (no user check on the frame address),
   `src/system/kernel/signal.cpp:_user_set_signal_stack` (checks `ss_sp` only). Small.
2. **Upstream 118a0878cd + 5fe869c351: non-canonical GS base.** Any program can make the kernel take a #GP in
   WRMSR. Evidence: `src/system/kernel/arch/x86/64/thread.cpp:arch_thread_control`, THREAD_SET_GS_BASE writes
   `IA32_MSR_KERNEL_GS_BASE` with any value (lines 147-161). About 5 lines.
3. **Upstream 405b14174e (#974): set-id exec under a debugger.** Privilege escalation through the debugger API.
   Evidence: `src/system/kernel/usergroup.cpp:update_set_id_user_and_group`,
   `src/system/kernel/debug/user_debugger.cpp:_user_install_team_debugger`.
4. **Upstream 71c5a4464f + 2de4519e49 (M-9): thread_suspend race, SIGKILL wake-up.** Lost SIGCONT leaves a
   stopped thread asleep; SIGKILL to a secondary thread may leave the main thread suspended. Evidence:
   `headers/private/kernel/thread.h:thread_suspend(bool alreadyPrepared)`,
   `src/system/kernel/signal.cpp:handle_signals` (no `thread_prepare_suspend()` under the lock) and
   `signal.cpp:send_signal_to_thread_locked` line 1532. A few lines; no overlap with PR #144.
5. **Upstream 7be82c7b76 (#903): slab depot store without waiting.** Out-of-memory deadlock with the page
   writer. Evidence: `src/system/kernel/slab/ObjectDepot.cpp:object_depot_store` (`alloc_magazine(depot, flags)`).
   One line.
6. **Upstream 0dcba6ca56 + Renku `mlock_race_test.c` (#1096).** Kernel use-after-free reachable from userland.
   Evidence: `src/system/kernel/vm/VMArea.cpp:VMArea::Unwire`, `src/system/kernel/vm/vm.cpp:lock_memory_etc`.
   The test runs in the harness.
7. **Take #608: interrupt vector load after free.** Panic when a driver frees its vector while its interrupt is
   being handled, exactly Renga's Wi-Fi reload case. Evidence: `src/system/kernel/interrupts.cpp:update_int_load`
   reads `assigned_cpu` that `free_io_interrupt_vectors` clears without the load lock. 9 lines.
8. **Upstream 8ee2718f06 (#563): page writer writes on timeout.** Modified pages were not written back on idle
   systems, so data is lost at power-off. Evidence: `src/system/kernel/vm/vm_page_writer.cpp:_PageWriter`.
9. **Take #1087 and #1093: publish_vnode cleanup and chroot ENOTDIR.** NULL dereference on `pipe()` under memory
   pressure; chroot to a file succeeds. Evidence: `src/system/kernel/fs/vfs.cpp:publish_vnode` (cleanup loop at
   line ~4226), `vfs.cpp:_user_change_root`. Small.
10. **Upstream c828ab397b (+448b7c87d5, de0a9cb5a0) for #1095, and the #911 set (996f283a6d, c8e9593957,
    919e147527, 1e42d5ca47 + Renku's B_WRITE_AREA check).** Double close hooks (raw socket list panic), a
    profiler writing into any team's area from the timer interrupt, uninitialised port message bytes, and
    `unblock_thread` writing into another team's `user_thread`. Evidence: `src/system/kernel/fs/fd.cpp:dup_fd`,
    `dup_foreign_fd`; `debug/user_debugger.cpp:debug_nub_thread`; `port.cpp:writev_port_etc`;
    `fd.cpp:common_close_range`; `thread.cpp:user_unblock_thread`.
11. **Port #933 event_queue.** Unbounded kernel allocation and uninitialised kernel memory copied to userland.
    Evidence: `src/system/kernel/events/event_queue.cpp:_user_event_queue_select/_user_event_queue_wait`.
12. **Upstream 3a2a886f5a (#1085), 85b1dea534 (#343), afc9c24540 (#756).** Panics in the file cache and cache merge,
    lock waits in `reserve_pages`. Evidence as in table 1.2.
13. **Port #533 + #515: legacy driver reload under an open device.** Jump into an unloaded image. Evidence:
    `src/system/kernel/device_manager/legacy_drivers.cpp:LegacyDevice::InitDevice/UninitDevice`.
14. **Take #885 and port 455beb14c9 (EFI loader).** CR3 switch before AP start-up; firmware stack overflow from
    a request-sized VLA. Evidence: `src/system/boot/platform/efi/arch/x86_64/arch_start.cpp:arch_start_kernel`,
    `src/system/boot/platform/efi/devices.cpp:EfiDevice::ReadAt`.
15. **Upstream c5dc98046f (#696), 2a49522286 (#1086), 174c954ead + stringBase port (#974), 705c64820a +
    374ddf4723 (#949).** Team leak on fork failure, fork TLS panic, send_data semaphore leak, user stack checks.
16. **Take #1034 after upstream 13af6e77f2.** Malloc scaling; Renga's `wrapper.c` still packs the pool mutexes
    and uses 8 pools.
17. **Take #322 + #996, port #966, #960 fair share.** Page writer and swap accounting.
18. **Take #972, #1091; port #893 (vfs hunk), #151, #875, #985, #346, #543, #374(b), #674, #673.**

Later, as new capability (d): #691 exec from any thread, #631/#629 native SIGTRAP and debug registers, #186
restrict_syscalls, #182/#245/#489 32-bit EFI loader for a 64-bit kernel, #837 cut_area tail mappings (high value
but large).

## 3. Notes

- **Upstream got there first for most VM and fd bugs.** Waddlesplash fixed many of Renku's reports upstream
  ("discovered via Renku"). Take those from upstream; they apply cleanly to Renga in upstream order
  (85b1dea534, afc9c24540, fe7c26db4d, 8ee2718f06, 3c4dd2a509, 562b4f3efb, 8f0f66a250, 7be82c7b76, 9d13d662f7,
  573460036c, 3a2a886f5a, 0dcba6ca56, ff30a78e5c, 4ad90fcb23, f00aecf496, a116e0ca14), checked with
  `git apply` on copies. Renku's #966, #322, #996 apply on top. About 19 more upstream VM fixes outside these units
  are also missing from Renga (251b436c45, f8113cf4c7, e39eecbccd, 5b0ce816de, 87a2ae6caf, 2386043b45, 5168f1fcdd,
  b09c8a95b2, a187aa2370, 6aede0afb0, e5b8d62aff, 4eb5b8aa4b, 34e4ad257d, aa95118a71, 0ef00bf2f4, 75cc08f4ee,
  8f96442cb9, 91410713bc, ac96c1de42): worth one upstream-sync item. 5b0ce816de touches `discard_area_range`,
  which Renga changed for MADV_DONTNEED.
- **Futex branch (PR #144) overlaps.** It changes `thread.cpp` (`thread_exit`, `thread_reset_for_exec`,
  `allocate_thread_id`), `thread_types.h` (new Thread fields) and `vm.cpp:vm_clone_area`. Conflicts: #691
  (exec hand-over runs `thread_reset_for_exec`), #619 (adds `Thread::preemption_disabled` at the end of Thread,
  textual only), #1086/#949 (context only), upstream 3f75804949 in #763 (`clone_area`). It does not touch
  `signal.cpp`, `team.cpp` or `thread.h`'s suspend helpers, so the M-9 suspend fixes are independent of it.
- **Renga's own components.** #985 interacts with Renga's driver_override logic in `legacy_drivers.cpp:add_driver`:
  that check runs only for `priority > 0`, and today `/boot/system/non-packaged` copies get priority 0 through the
  prefix bug, so Renga's "older non-packaged copies give way" does not apply to them. Fixing `get_priority` turns it
  on for them; re-run Renga's driver_override and wlan_reload tests. #1095 and #151 touch the fd and socket code
  that Renga's AF_UNIX/VFS fixes and Renguin (pidfd_getfd, SCM_RIGHTS) changed: merge, and check those paths for
  the same dup-after-close window. #543 touches `debug.cpp` (KDL keyboard work). #374(b) is in `interrupts.S`
  beside Renga's R13a sigreturn hardening; do not take upstream 4dc8b54690 (userland sigreturn).
- **Architect decisions:**
  1. #427 resize_area: refuses a shrink whenever another team maps the cache, including app_server clones. Run an
     app_server area-flow check first, or skip.
  2. #182/#245/#489: a 32-bit EFI loader that starts the x86_64 kernel (Bay Trail tablets, old Macs). Large
     boot-loader option; Renga ships only the 64-bit EFI loader.
  3. #186 restrict_syscalls (native pledge-like API) against extending Renguin's seccomp to native teams.
  4. #629/#631 native debug registers and SIGTRAP: uses the signal-frame spare bytes 486/488; keep Renku's offsets
     if taken.
  5. #691 exec from any thread: Renguin refuses that on purpose (chroot keep race); the native change must not open
     it for Renguin teams.
  6. #1034: keep the MALLOC_OPTIONS parser (it enables OpenBSD option letters that were compiled out) or take only
     the pool count and padding.
- **Uncertain.** #619's per-thread preemption count is only used by NVMM in Renga; check that the
  `interrupts.cpp` uses of `cpu->reschedule_disabled` stay as Renku's second commit leaves them. #622's divide
  guard may be unreachable after upstream e12380446d. #346's over-read in `nvme_disk_ioctl` stays inside the
  Identify data, so it is a cosmetic truncation, not a crash.
- **Tests.** Harness-runnable userland tests worth taking with their fixes: mlock_race_test, mmap_cut_busy_test,
  mmap_cut_wired_test, swap_leak_test (needs swap), resize_area additions, signal_suspend_resume_test,
  signal_fpu_test, exec_from_thread_test, wchar_thread_test, locale tests, fork env tests,
  pthread_key_exit_test, malloc_usable_size_test. They are plain POSIX programs and need CE-TEST wrappers.
- **Licences.** All examined files are MIT, except OpenBSD malloc.c (ISC) and fenv.h (BSD). Units marked
  "airos-works" carry `Ported-from-license: MIT`. #83 and #138 have no description or sign-off and are skipped anyway.
- Every candidate touches protected paths (kernel, boot, headers); pushes there are left to the
  maintainer.
