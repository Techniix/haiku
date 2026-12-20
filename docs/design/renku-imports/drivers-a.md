# Ledger: drivers-a (RenkuOS scan, relay M-9, 2026-12-13)

Area: kernel add-ons and drivers, older half by date: 130 units from `slice-drivers-a.json`
(RenkuOS PRs #9 to #777 and seven direct commits, 2026-09-19 to 2026-11-30).

How this was compared. Each unit's commits were read one by one (`git show <c>`; merge diffs are noisy here
because Renku's branches start from old bases). For each touched file I checked whether Renga changed it after
its base (`origin/master..origin/ce/main`) and whether upstream did (`origin/master..haiku-upstream/master`).
Renku forked from upstream at `0eb0a29caa` (2026-09-15), so I also checked the upstream commits of 09-15 to
11-08, which Renga already has. Several Renku fixes were done independently upstream in that window; those rows
are `have`.

Renga's own changes in this area are few: `bus_managers/usb/Object.cpp` (0cdb46ac31), `bus_managers/usb/usb.cpp`
and `busses/usb/xhci.cpp`/`.h` (042cbb63a7 usb_audio: `_CopyIsochronous`; a6cb58f597 KDL keyboard),
`drivers/input/hid_shared/MouseProtocolHandler.*` (d3a7887449), `drivers/graphics/virtio/virtio_gpu.cpp`
(a55e2329f8), `network/notifications` (18e25c7d7c), TCP (keepalive 9c6d91571f, linger-0 RST efd6464abe, TCP_INFO
dcb5350b59) and AF_UNIX (fcac2cd7b9, 2f6a1eb766, 20ddccc472). Everything else here (EHCI, UHCI, OHCI, usb_raw,
usb_disk, ahci, mmc/sdhci, pch_i2c, ps2, acpi, virtio bus) is still upstream's code of 2026-11-08 in Renga.

Protected paths, per the brief: `src/add-ons/kernel/drivers/`, `src/system/kernel/`, `src/system/boot/`,
`headers/os/`, `headers/posix/`, `build/jam/`. `busses/`, `bus_managers/` and `network/` are not on that list;
the Protected column says "no" for them, but the Notes flag where Renga's own components (AF_UNIX, TCP) sit.

Licence: all new Renku files are MIT (SPDX header) except `genet.cpp` (BSD-2-Clause, FreeBSD/NetBSD notices) and
the JH7110 `dt-bindings` headers (GPL-2.0 OR MIT: usable under MIT). Edits to existing files inherit those files'
licences: Haiku MIT, except `ntfs/utils/mkntfs.c` (GPL-2, ntfs-3g; already a separate userland tool),
`libnvme` (BSD-3, SPDK) and ACPICA-side files (dual). No CDDL. No GPL enters a kernel module.

## 1. Ledger

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Batch-19 group | Protected | Tests | Licence |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| #14 1d265db8c7 | ahci | Read CAP_S64A and lift the 4 GiB `B_DMA_HIGH_ADDRESS` when the HBA does 64-bit DMA | Renga/upstream `ahci.c:ahci_register_device` still hardcodes 0x100000000 with the TODO | take | a | no | none; QEMU ich9-ahci with `-m 6G` shows "above high address" gone | MIT |
| #13 6b51ae3fa3 | ehci | Validate BAR 0 and the capability registers (HCIVERSION, CAPLENGTH, ports, EECP >= 0x40) before the first write | none: `ehci.cpp:EHCI::EHCI` writes USBINTR/USBCMD unchecked | take | b | no | none (rejection path untested on hardware) | MIT |
| #12 fa42e6302a | usb/ehci | `Stack::TriggerExplore()`; EHCI wakes the explore thread after a companion hand-off | none | take | b | no | none | MIT |
| #9 68b00bd3c2 | usb hub | SuperSpeed hub descriptor 0x2A and SET_HUB_DEPTH | have: upstream b01107d10e (2026-10-05) in Renga `Hub.cpp:Hub::Hub` (`USB_DESCRIPTOR_HUB_SS`, `SET_HUB_DEPTH`) | have | b | no | - | MIT |
| #28 1edff735f0 | pci | PCI fixup for Intel SCH/Poulsbo EHCI BIOS hand-off at scan time (x86-32 only) | none | skip: 32-bit-only Poulsbo hardware; Renga ships x86_64 | - | no | none | MIT |
| #29 f30f2318fc | uhci | UHCI host-controller halt recovery (`RecoverFromHalt`), with a guard for cancelled entries; enabled on x86-32 only | none: `uhci.cpp` has the "ToDo: cancel all transfers and reset" | option: inert on x86_64 (`kHaltRecovery`); take with #737 only if an x86-32 image is built | b | no | none | MIT |
| #44 55ab6f3ecf | ehci | Detach still-linked iTDs before freeing them in the iso finisher (GPF) | none | take (with #78) | b | no | none | MIT |
| #43 3c894c4685 | ehci | Fill packet status/length for isochronous OUT transfers | none: `WriteIsochronousDescriptorChain` is a stub | taken (batch 21, M-22 d): ed2054902c (merge `-m 1`), with its prerequisite d57fdde9de as fbb67e4b97 (iTD slots per service interval, defines itd_slot_stride) | b | no | pointer suite on EHCI (QEMU usb-ehci); built and run, no iso OUT device in QEMU | MIT |
| #42 4fb32a66ea | ehci | Iso: per-pipe chaining anchor, one packet per service interval, no idle frame between transfers | none: global `fNextStartingFrame`, `currentFrame + 1` | take | b | no | none | MIT |
| #41 eba428691d | ehci | Copy isochronous OUT payload into the bounce buffer (was always silence) and map user buffers first | none: `SubmitIsochronous` memsets the buffer, never copies | take | b | no | none; QEMU usb-ehci + usb-audio could show it | MIT |
| #40 dec2051150 | ehci | Run isochronous callbacks with `fIsochronousLock` released (double-lock panic on re-queue) | none: `FinishIsochronousTransfers` calls `Finished()` under the lock | take | b | no | none; usb_audio suite on an EHCI controller would show it | MIT |
| #39 def6a7fbb6 | usb | PhysicalMemoryAllocator waiter count and racy slot check | have: upstream 6e1386dc1c (2026-10-08) | have | b | no | - | MIT |
| #38 120228bef9 | usb | Validate descriptor lengths while parsing a configuration | have: upstream d1111656df (2026-09-25) | have | b | no | - | MIT |
| #36 ca45cf597b | usb | Widen bandwidth arithmetic past 16 bits | have: upstream 79cbbc25b9 (2026-09-26) | have | b | no | - | MIT |
| #37 5c695dab00 | usb | Per-controller interrupt spinlock for EHCI/UHCI | have: upstream 31add1ce44 (2026-10-05, also OHCI) | have | b | no | - | MIT |
| #45 7e3349fb76 | radeon_hd | Bounds-check VFCT, free on error paths, refuse DCN GPUs and unassigned BARs | none (Renga = upstream) | take | a | yes (drivers/graphics) | none | MIT |
| #54 63bebe5924 | xhci | Lay iso packets contiguously in the TD buffer | have: Renga 042cbb63a7 `XHCI::_CopyIsochronous` (per-packet copy, same bug) | have | b | no | - | MIT |
| #51 967196a597 | ohci | Unlink an isochronous transfer before walking its descriptors; unlink cancelled ones too | none | taken (batch 21, M-22 d): c696d91905 (merge) | b | no | pointer suite on OHCI (QEMU pci-ohci); the iso race has no QEMU trigger | MIT |
| #27 6c917bbe53 | usb hub | Bounded per-port setup retries, power-cycle backoff, replug revives an ignored port | none | taken (batch 21, M-22 d): ae8158a7ee (merge): Renga keeps upstream's fPortCount, and a new fCharacteristics member (both hub descriptor kinds) replaces fHubDescriptor | b | no | usb_audio, uvc, kdl, crashlog (xhci); no QEMU fault injection | MIT |
| #26 fdec00e934 | uhci | Skip USBLEGSUP write on Intel SCH companions (by device ID) | none | skip: 32-bit-only Poulsbo hardware | - | no | none | MIT |
| #52 856a5c4ea2 | usb | Give an Object long enough to go idle; fix the off-by-one | have: Renga 0cdb46ac31 `Object::PutUSBID` (2 s, off-by-one fixed) | have | b | no | - | MIT |
| #50 0cad24b74f | ohci | Free an iso TD at its allocated size (allocator corruption) | none | take | b | no | none | MIT |
| #49 7102f190f2 | ohci | Honour per-packet iso request lengths; report the start frame | none | take | b | no | none | MIT |
| #57 ee872e8f3a | usb | High-speed bit-stuffing term added, not multiplied | have: upstream 79cbbc25b9 rewrote `_CalculateBandwidth` with `3.167 + ...` | have | b | no | - | MIT |
| #60 3d9fc44714 | ehci | Reclaim iso transfers on cancel (unlink iTDs, callbacks, no false B_ERROR) | none: `CancelQueuedIsochronousTransfers` only clears is_active | take | b | no | none | MIT |
| #59 54b3193915 | ehci | Honour caller's per-packet iso OUT lengths | none | take | b | no | none | MIT |
| #58 ed6e9e07f1 | xhci | Rate-limit the transfer error log (once per 100 ms per code) | none | take | b | no | none | MIT |
| #72 99eff61faf | usb hub | Enable #27's bounded retries on x86_64 | none | taken (batch 21, M-22 d): eda4d938dd (merge) | b | no | as #27 | MIT |
| #70 883a5e1efc | ntfs | mkntfs: $Info on $UpCase (not $AttrDef), fix value offset; chkdsk clean | none (Renga/upstream mkntfs unchanged) | take | a | no | none; could add a mkfs + ntfsfix check | GPL-2 (existing userland tool) |
| #77 097dd9010f | sdhci | Clock divider rounding, W1C status, bounded waits, no clock change in insert IRQ | partly upstream: 2f862f6c5a (W1C, 2026-11-18); upstream 64cd3ed99d (Host Control 2 class) conflicts | port (rebase on upstream; take the rounding and bounded waits) | a | no | none | MIT |
| #80 ab297a7aab | mmc | Start the 400 kHz clock before CMD0 for hot-inserted cards | none | port (with #77) | a | no | none | MIT |
| #86 5ddbd132c8 | mmc | ADMA2; eMMC devices as disks | none | take (eMMC series #81 #86 #87) | d | yes (drivers/disk/mmc) | none | MIT |
| #84 2688f00c7b | xhci | Reset an endpoint as soon as a STALL halts it (not after a 5 s timeout) | none: Renga resets only in `CancelQueuedTransfers` | take | b | no | none | MIT |
| #81 e66eeecd57 | mmc | eMMC init, CID fix, SDHCI data transfer rework | none | take (eMMC series) | d | no | none | MIT |
| #78 15c8c397d0 | ehci | Keep the iTD at 128 bytes on 32-bit after #44 | regression fix for #44 only | take (with #44) | b | no | none | MIT |
| #91 2f099623b3 | usb_raw | Don't assume interface 0 has an active alternate on removal | have: upstream cf84e925e2 (2026-10-19) | have | b | yes | - | MIT |
| #89 e350e260ef | uhci | Restart the iso finisher at the stream's first frame after idle (GPF) | none | take | b | no | none | MIT |
| #87 2498f7549e | mmc | HS200/HS400 timings, booting from eMMC, write cache | none | take (eMMC series) | d | yes (drivers/disk/mmc) | none | MIT |
| #82 6057d2b04f | xhci | Bay Trail 8086:0f35 quirk: legacy IRQ, stale-TRB recovery thread, quarantine | none | take (gated by PCI ID) | b | no | none | MIT |
| #101 1698f8fda6 | usb | After boot, a late controller's first explore runs on the explore thread (boot hang) | none | take | b | no | none | MIT |
| #100 cb7b626c40 | ohci/xhci | Re-anchor an iso chain whose requested frame has passed | none | take | b | no | none | MIT |
| #146 e7866ee73c | tcp | Keep sender silly-window avoidance with TCP_NODELAY | none: `TCPEndpoint::_ShouldSendSegment` sends any length when NODELAY | taken (batch 21, M-22 a; merge e7866ee73c applied cleanly beside Renga's keepalive/TCP_INFO changes) | a | no | Python model `should_send_segment_test.py` (host-side, not QEMU; fails on the old code) | MIT |
| #144 8fb99d02c4 | unix | One fd-carrying send per stream read; MSG_CTRUNC not EINVAL | have: Renga fcac2cd7b9, 2f6a1eb766, 20ddccc472 (protected AF_UNIX work) | have | a | no | - | MIT |
| #150 34d26c6b43 | tcp | Consistent errno for send() after reset; linger-0 RST | RST: have (Renga efd6464abe). errno: none (`SendData` returns ENOTCONN on CLOSED) | port (errno half only) | a | no | `tcp_reset_send_test.cpp` (runs in the harness) | MIT |
| #172 cb10f908a2 | pch_i2c | Stop waiting for STOP_DET after a timeout (hang) | none: `pch_i2c.cpp:exec_command` loops forever | take | a | no | none | MIT |
| #171 fc1f14b63a | i2c_hid | Read reports only when the GPIO ready line is asserted (Sunrise Point) | upstream 8f5b65a505 + fed59b052f (2026-12-05: interrupts via i2c intr_establish) | upstream; GPIO-level reading stays an option | c | yes (drivers/input) | none | MIT |
| #127 36dacd7970 | pch_i2c | SDA hold time from ACPI FMCN; Skylake default | none | take | d | no | none | MIT |
| #156 aae7d9f7be | xhci/usb | xHCI from ACPI (PNP0D10) on arm64, VL805 padding, cache ordering, uncached DMA | none (Renga x86_64; arm64 tier D) | skip: arm64 Raspberry Pi 4 support, tier D; revisit with an arm64 batch | - | no | none | MIT |
| #157 37676f971d | mmc | BCM2711 EMMC2 host driver | none | skip: arm64 tier D | - | yes (build/jam) | none | MIT |
| #152 c2bed53583 | tcp | Retransmit the SYN-ACK on our own timer and on a duplicate SYN | none | port | a | no | `tcp_shell` cases (harness can run) | MIT |
| #178 5a69ebd835 | h2generic | Load operational firmware on Intel 8260 Bluetooth | none | option (needs Intel ibt firmware files packaged) | d | yes (drivers/bluetooth) | none | MIT (firmware separate) |
| #181 e5af751c4f | pci | Enable bus master on upstream bridges | have: upstream 4662ae40e6 (2026-10-19) | have | a | no | - | MIT |
| #198 a89b4e0d69 | i2c_elan, i2c_hid | Native Elan I2C protocol, clickpad buttons; AMD GPIO ready line | i2c_elan: none. AMD line: upstream interrupt path (8f5b65a505) | taken (batch 21, M-22 c): a9f23126d3, cb22fd5cfe, then 624ccf1c20 reads at a fixed rate (Renku's InputReadyLine is not in Renga). AMD GPIO line (dd62b72f0f) stays an option. Control Panel switch "enabled" | c | yes (drivers/input) | none | MIT |
| #183 4770b0017a | ps2 synaptics | TrackPoint buttons held state; async pass-through guest commands | none (upstream e68925879c is a different fix) | take | c | no | none | MIT |
| #235 a12ec47176 | amd_acp, pch_i2c | Speaker driver for AMD Stoney Ridge Chromebooks; skip ACPI children without I2C resources | amd_acp: none. pch_i2c part: have (upstream 7b1dda4c07) | take (amd_acp, new driver) | d | yes (drivers/audio) | none | MIT |
| #236 fa1ad13b25 | i2c_elan | Finger tracking so drags do not jump | none | take (with #198) | c | yes | none | MIT |
| #158 dbfc52d144 | genet | BCM2711 GENET Ethernet driver | none | skip: arm64 tier D | - | yes | none | BSD-2-Clause |
| #155 7771dabf38 | acpi/arm64, boot | Cacheable ranges from EFI map; ACPI mapping types on arm64; _CLS fallback table | none | skip: arm64 tier D (touches boot and kernel) | - | yes (boot, kernel) | none | MIT |
| #262 2cfd7c91ac | pch_i2c | Zero the _CRS struct in init_device; keep scanning after a failing child | 1st: none (`pch_i2c_acpi.cpp:init_device` stack struct uninitialised). 2nd: partly upstream 7b1dda4c07 | take (1st); port (2nd remainder) | a | no | none | MIT |
| #261 27e82a40f1 | mmc_bus | Do not loop forever on a card that ignores ACMD41 | none: `mmc_bus.cpp` ACMD41 `do/while` unbounded, `ocr` uninitialised | take | a | no | none | MIT |
| #263 86a9851880 | baytrail_gpio | Bay Trail GPIO controller driver | none | take (Bay Trail tablet series) | d | yes | none | MIT |
| #264 98caee2948 | i2c_goodix | Goodix touch screen driver; i2c_hid leaves Goodix to it | none | take (Bay Trail series) | d | yes | none | MIT |
| #268 de515d07e5 | baytrail_gpio | Run ACPI GPIO events (_AEI) | none | take (Bay Trail series) | d | yes | none | MIT |
| #282 12d780cfda | radeon_hd | Device table fixes, Tahiti+ VRAM size | none | take | d | yes | none | MIT |
| #304 d4e7187d99 | ehci | Keep the data toggle of a failed transfer | none | take | b | no | none | MIT |
| #291 b1074c9df7 | intel_energy | Silvermont Atom energy counters | none | take | d | yes | none | MIT |
| #306 e8d122409d | cpuidle | Re-check the deep-idle block with interrupts off | Renga lacks the `cpu_block_deep_idle` API (Renku kernel PRs #269/#307) | skip: depends on kernel-slice #269/#307; decide there | a | no | none | MIT |
| #314 9b5768ff4c | l2cap | A listening socket is readable while connections wait | none: `L2capEndpoint::Receivable` returns queue bytes only | take | b | no | none | MIT |
| #276 74757cea21 | mmc/sdhci | SDIO: detection, CMD52/53, card interrupt, 4-bit, ADMA2 | none | take (SDIO series, with #496) | d | no | none | MIT |
| #312 ddf6b76493 | pch_i2c | ACPI GenericSerialBus opregion; P-Unit semaphore for the PMIC bus | none | take (Bay Trail series; semaphore part needs the deep-idle API, see #306) | d | no | none | MIT |
| #267 6f01d0094a | axp288 | AXP288 PMIC driver: battery, power key, power opregion | none | take (Bay Trail series) | d | yes (+ build/jam images) | none | MIT |
| #383 54dd95fc2c | ps2 synaptics | Pass bytes only to an open TrackPoint guest (use-after-free panic) | none | take | c | no | none | MIT |
| #366 6f8f394a66 | libnvme | Bounded admin pass-through with Abort | none | skip: no consumer in this slice; decide with drivers-b #1020/#982 | a | yes (drivers/disk/nvme) | none (QEMU-tested by Renku) | BSD-3 |
| #385 2374e0d9fe | ps2 synaptics | Six fixes: W/V confusion, reset-announce false positives, finger switch jumps, restore pad | none | take | c | no | none | MIT |
| #380 d2c0ff56ae | i2c | SMBus Host Notify path | none; upstream fed59b052f changes the same files | taken (batch 21, M-22 c): ported onto upstream 9a317bda66, ff66950332, fed59b052f (taken first); 7f05df08ea keeps both intr_establish and Host Notify | d | no | none | MIT |
| #381 5b0b97f9c1 | i801_smbus | Intel PCH SMBus host driver with Host Notify | none | taken (batch 21, M-22 c): 53018b8376. Supports Sunrise Point-LP (0x9d23) only, so not in QEMU (q35 is ICH9) | d | yes (build/jam) | none | MIT |
| #416 f1c49b8285 | tcp | Unlock and wait for timers before destroying the endpoint lock | Renga has upstream 2f2dd59e16; still holds fLock while waiting (deadlock); upstream 13516f549b fixes that | upstream (13516f549b) + port FLAG_DELETING guard + add Renga's fKeepAliveTimer to the waits | a | no | none | MIT |
| #406 e7422153ca | sync | Upstream sync of 43 commits | 39 upstream-identical; 12 already in Renga; ps2 373859902f and libroot_build 38603e7608 are post-11-08 upstream; EL2 and device_manager already in Renga | upstream | a | mixed | - | MIT |
| #432 b2ab3f6a02 | virtio | Re-check the used ring after unmasking a queue's interrupt | none: `VirtioQueue.cpp:VirtioQueue::Interrupt` never re-checks | take | a | no | none; Renga's virtio suites would exercise it | MIT |
| #460 cdaa8cbfca | hyperv | arm64 VMBus backend; full barrier before signalling; SynIC type/payload ordering | none | port the two ordering fixes (a548aa5077, 70638bf6c6); skip the arm64 backend (tier D) | a | yes (build/jam) | none | MIT |
| #473 a30bcf446e | arp | A local address overrides a learned entry | partly upstream 1978db2268 (flags and timer); hardware-address check still rejects | upstream (1978db2268) + port the local-override check | a | no | none | MIT |
| #425 8298041ada | usb_serial | Deselect also after removal | upstream 585d693291 (2026-11-19) | upstream | b | yes | - | MIT |
| #479 928626e681 | usb_disk | Reset recovery after a timed-out bulk phase; bounded retries for block I/O | none: `usb_disk_operation_bulk` returns without reset; no retry in `usb_disk_block_read/write` | take | b | yes (drivers/disk/usb) | none | MIT |
| #476 02203c6f0a | net notifications | Never unload the notifications module | have: Renga 18e25c7d7c | have | a | no | - | MIT |
| #426 5a1e9550bd | usb_raw | Control requests without a data stage need no buffer | none | take | b | yes | none | MIT |
| #496 c2a729d7bb | sdhci | SDIO 32 KiB transfers; clean controller after errors | none | take (SDIO series) | d | no | none | MIT |
| #513 fb702668d7 | i2c_hid | GPIO ready line on Alder Lake-P | as #171 | option (with #171) | c | yes | none | MIT |
| #382 016bb95713 | rmi4_smbus, ps2 | Synaptics RMI4 over SMBus (InterTouch) driver; PS/2 hand-off | none | taken (batch 21, M-22 c), with #877: Automatic (known pads) by default, "intertouch" switch on the Control Panel input page (Automatic/On/Off) | d | yes | none | MIT |
| #491 48933d3724 | plda | PLDA PCIe host bridge (StarFive JH7110) | none | skip: riscv64 tier D | - | yes (build/jam) | none | MIT |
| #498 53c10e079f | net_socket | Stats without the list lock; child re-checks its parent; socket_acquire atomic | 1st: upstream a479fc073a. 2nd, 3rd: none (`net_socket.cpp:socket_acquire`, `socket_aborted`) | upstream (1st) + take (2nd, 3rd) | a | no | none (Renku used a churn probe) | MIT |
| #507 ff9b68e5bc | pch_i2c | Skip ACPI-mode controllers that are disabled or read all-ones | none | take | a | no | none | MIT |
| #492 390c1c8301 | jh7110_clock_reset | JH7110 clock and reset driver | none | skip: riscv64 tier D | - | yes (build/jam) | none | MIT; dt-bindings GPL-2.0 OR MIT |
| #488 af4371a179 | designware_mmc | DesignWare MMC host (JH7110) | none | skip: riscv64 tier D | - | yes | none | MIT |
| #539 92c966b6c6 | jh7110_thermal | JH7110 temperature sensor | none | skip: riscv64 tier D | - | yes | none | MIT |
| #527 b75ef8a203 | cpufreq | JH7110 frequency scaling | none | skip: riscv64 tier D | - | yes (build/jam) | none | MIT |
| #522 2b6e53d135 | acpi_battery | Skip batteries _STA says are absent; leave batteries to AXP288 | upstream 1477c9ada0/3b61c902e8 (bus-level _STA) and 8b9eeeeabf (always publish batteries) overlap | port (_STA part after upstream); AXP288 part with Bay Trail series | a | yes | none | MIT |
| #494 97da1aff9c | pch_i2c | Clear IC_CLR_* by reading; end a transfer on TX_ABRT | read-to-clear: upstream 9a317bda66. Abort: none | upstream (9a317bda66) + port the abort half | a | no | none | MIT |
| #462 8f85271320 | hyperv_kbd | Hyper-V synthetic keyboard; ship hyperv_hid on arm64 | have: upstream cf7389ad85 `drivers/input/hyperv/keyboard` in Renga | have | - | yes | - | MIT |
| #585 db7461d41f | acpi | /dev/acpi/call: root only, copy args/results across the user boundary | none: `Call.cpp:acpi_call_control` hands user `params.args` to ACPICA; `acpi_call_open` has no permission check | take | a | no | none; a harness case is easy (non-root open fails, SMAP) | MIT |
| #593 28f3ef5220 | usb_raw | Unplug mid-transfer no longer hangs every legacy /dev open | none | take | b | yes | none | MIT |
| #529 1c00312833 | hid_shared | Busy bus != new report; store all reports before waking; buttons from every report (MouseReportDecoder) | none; Renga d3a7887449 changed `MouseProtocolHandler` (poll rate) | port (conflicts with d3a7887449) | c | yes (drivers/input) | `MouseReportDecoderTest.cpp` (userland unit test, can run in harness) | MIT |
| #534 7e6b7bcca0 | xhci | High-speed iso with extra transactions: mask packet size, TBC/TLBPC, fail refused endpoint | 3rd part: upstream b60d2dea11. Rest: none (Renga 042cbb63a7 notes the gap) | port (parts 1-2 + header + test) | b | no | `XhciIsochronousTest.cpp` (unit test) | MIT |
| #521 8c33704238 | i2c_goodix, baytrail_gpio | GT9271 reset with INT sync; send config; single-pin module | none | take (Bay Trail series) | d | yes | none | MIT |
| #541 116d237f3e | plda | Bring up a JH7110 PCIe port left off | none | skip: riscv64 tier D | - | no | none | MIT |
| #538 1f23ea3530 | jh7110_trng | JH7110 TRNG driver | none | skip: riscv64 tier D | - | yes (build/jam) | none | MIT |
| #537 aef9b1af5a | dwmac | JH7110 Ethernet driver | none | skip: riscv64 tier D | - | yes | none | MIT |
| #536 2186ffd2e9 | baytrail_gpio | Mask interrupts of pins nothing handles | none | take (Bay Trail series) | d | yes | none | MIT |
| #535 d323aa01d4 | usb_raw | Per-transfer semaphore/status: transfers of one device run concurrently | none | take | b | yes | none | MIT |
| 7b0177e735 | acpi EC | Zero the EC cookie allocated from the ECDT | upstream 4899228375 (2026-11-27) | upstream | a | no | - | MIT |
| c05023ec8b | intel_extreme | Skip the block header in VBT backlight data | upstream b6999bc490 + cf2cd02307 (+ f60dfc88e6) | upstream | a | yes | - | MIT |
| 11d7a64023 | intel_pstates | Westmere (model 0x25) support | none | take | d | no | none | MIT |
| 6f6890faac | acpi_battery | Clear the battery info before filling it | upstream b80e0a80f3 (2026-11-27) | upstream | a | yes | - | MIT |
| d7c04ea70b | virtio_gpu | Attach backing with header and entries in separate descriptors (Parallels) | none; Renga a55e2329f8 rewrote parts of this file | port | d | yes (drivers/graphics) | none | MIT |
| 48a189bb33 | acpi_ac | Read the AC state when the driver starts | none: `acpi_ac_init_driver` never reads it | take | a | yes | none | MIT |
| 3afc44233b | acpi_ac | Re-read status on any notification (Sony 0x81) | none: `acpi_ac_notify_handler` ignores non-0x80 | take | a | yes | none | MIT |
| #560 5ab36413dd | virtio_pci | Legacy registers in a memory BAR | none | take (low priority; harmless on x86) | d | no | none | MIT |
| #558 de2fa7cc53 | acpi | Skip devices whose _STA says not present | upstream 1477c9ada0 + 3b61c902e8 (present or functioning) | upstream | a | no | - | MIT |
| #721 2f2e756970 | jh7110_clock_reset | I2C APB clocks | none | skip: riscv64 tier D | - | no | none | MIT |
| #559 fbc12f2336 | ahci | Attach to AHCI controllers enumerated by ACPI (Parallels arm64) | none | skip: arm64 tier D | - | no | none | MIT |
| #686 c789852c7e | xhci | Wait up to 10 s for HCRST/CNR (Linux value) | none: `ControllerReset` uses the ~250 ms default | take | b | no | none | MIT |
| #717 affd57c741 | virtio_net | user_memcpy for ETHER_ADDMULTI/REMMULTI (SMAP fault) | none | take | a | yes (drivers/network) | none | MIT |
| #594 5375cedfeb | usb_raw | Isochronous streams (driver half) | none; Device Kit half is apps-build-tests #595 | take (with #595) | b | yes | none | MIT (air/OS origin, MIT) |
| #723 b277828cf7 | virtio_pci | Legacy queue PFN: shift before truncating (queues above 4 GB) | none | take | a | no | none | MIT |
| #666 3aeff95ed7 | sony_snc | Sony VAIO Fn keys driver, control device, `sonyctl` | none | take | d | yes (+ build/jam images, src/bin) | none | MIT |
| #777 25c816bd1a | usb_disk | B_SCSI_GET_TOC and B_SCSI_EJECT for CD drives | none | take (CD series #773-#777) | b | yes | none | MIT |
| #776 f75de02af6 | usb_disk | Keep capacity on an illegal-request read; quieter CD refusals | none | take (CD series) | b | yes | none | MIT |
| #775 ed797335ac | usb_disk | Apply a raw command's timeout; rescan after a session closes | none | take (CD series) | b | yes | none | MIT |
| #774 dd0c64b36b | usb_disk | TEST UNIT READY polling; becoming ready is a medium change | none | take (CD series) | b | yes | none | MIT |
| #773 5b4534820b | usb_disk | Retry the capacity read after a medium change | none | take (CD series) | b | yes | none | MIT |
| #737 436c37d144 | uhci | Cancel iso transfers properly in halt recovery | depends on #29 | option (with #29, x86-32 only) | b | no | none | MIT |

Counts (130 rows, one per unit), by the first word of each row's Decision: take 73 (some as a series or in
part), port 11, upstream 11, have 13, option 4, skip 18. A unit whose halves get different decisions is counted
by the first one listed: for example #416 counts as upstream, #498 as upstream (its commits 2 and 3 are take),
#460 as port and #171 as upstream.

## 2. Ranked list (highest value at the lowest risk first)

1. **#585 acpi_call user boundary.** A security bug. `src/add-ons/kernel/bus_managers/acpi/Call.cpp:acpi_call_control`
   copies `params` from userland, then passes `params.args` (a user pointer to user objects) straight to
   `evaluate_method()`. ACPICA dereferences it in kernel mode: it faults under SMAP and lets a caller hand in
   kernel addresses. `acpi_call_open` has no `geteuid()` check, and `Module.cpp` publishes `acpi/call` on every
   machine. One self-contained file.
2. **#432 virtio lost completions.** `bus_managers/virtio/VirtioQueue.cpp:VirtioQueue::Interrupt` masks, calls back
   and unmasks, but never looks at the used ring again. Renga's virtio-blk, virtio-sound, virtio_gpu and
   virtio_net all go through it, and every harness run uses virtio. The change is 24 lines.
3. **#40 + #41 EHCI isochronous OUT.** `busses/usb/ehci.cpp:FinishIsochronousTransfers` calls
   `transfer->Finished()` between `LockIsochronous()` (line ~2153) and `UnlockIsochronous()` (~2228). A driver
   that queues the next buffer from its callback re-enters `SubmitIsochronous` and double-locks: a panic.
   `WriteIsochronousDescriptorChain` is a `// TODO implement` stub, and `SubmitIsochronous` only memsets the
   bounce buffer, so every OUT stream sends silence. Renga's usb_audio (042cbb63a7) is tested on xHCI only; on
   EHCI machines it cannot work. Take the whole EHCI iso series with them: #42, #43, #44+#78, #59, #60.
4. **#416 TCP destructor (upstream 13516f549b + ports).** `network/protocols/tcp/TCPEndpoint.cpp:~TCPEndpoint`
   takes `fLock` and keeps it through `wait_for_timer()`. A timer hook already dequeued blocks on `fLock`, and
   the destructor waits for that hook: a deadlock. Also a Renga-only gap: `fKeepAliveTimer` (Renga 9c6d91571f)
   is cancelled in `_CancelConnectionTimers` but never waited for in the destructor.
5. **#498 net_socket (commits 2 and 3).** `network/stack/net_socket.cpp:socket_acquire` checks the count and then
   acquires: two steps, so a dying socket can come back. `socket_aborted`/`socket_connected` read `parent`
   before taking its lock. Renku reproduced panics within seconds with a connect/reset churn. Commit 1 is
   upstream a479fc073a.
6. **#534 xHCI high-bandwidth isochronous.** `busses/usb/xhci.cpp:ConfigureEndpoint` keeps bits 11-12 in
   `maxPacketSize`, and `SubmitNormalRequest` leaves TBC/TLBPC at zero ("TODO: We do not currently take Mult
   into account"). Renga's own UVC commit 64f9fbad1e records "high-bandwidth endpoints are not handled". It
   ships with a unit test. Part 3 is upstream b60d2dea11.
7. **#84 xHCI STALL reset.** In Renga a halted endpoint is reset only from `XHCI::CancelQueuedTransfers` (line
   ~1200), so the next transfer after any STALL waits out the 5 s timeout. +71 lines.
8. **#479 usb_disk recovery.** `drivers/disk/usb/usb_disk/usb_disk.cpp:usb_disk_operation_bulk` returns on a
   failed CBW or data phase without `usb_disk_reset_recovery()`, and `usb_disk_block_read/write` never retry.
   One transient timeout becomes an I/O error in the file system.
9. **#723 + #717 virtio_pci and virtio_net.** The legacy PFN is truncated before the shift
   (`virtio_pci.cpp`). `virtio_net.cpp` ETHER_ADDMULTI/REMMULTI use `memcmp`/`memcpy` on user memory, which
   faults under SMAP. Both are one-liners.
10. **#14 ahci 64-bit DMA.** `busses/scsi/ahci/ahci.c:ahci_register_device` hardcodes
    `B_DMA_HIGH_ADDRESS = 0x100000000` with the TODO, so every machine with RAM above 4 GiB bounces disk I/O
    through one buffer. QEMU with more than 4 GiB can test it.
11. **#261 mmc_bus ACMD41 loop.** `bus_managers/mmc/mmc_bus.cpp`: `do { ... } while ((ocr & (1 << 31)) == 0)` is
    unbounded and `ocr` is uninitialised, so an SDIO card hangs boot.
12. **#172 + #262(1) + #507 pch_i2c.** In `busses/i2c/pch/pch_i2c.cpp:exec_command` the `while (bus->busy)` loop
    only logs a timeout and waits again. `pch_i2c_acpi.cpp:init_device` leaves `struct pch_i2c_crs crs` on the
    stack uninitialised and may map garbage. Take upstream 9a317bda66 first (#494).
13. **#593 + #426 + #535 usb_raw.** An unplug mid-transfer wedges `legacy_driver_rescan`, which hangs every
    legacy /dev open (/dev/null, ptys). #535 is a prerequisite for #594 and Renga's UVC/usb_webcam user-space
    streams.
14. **48a189bb33 + 3afc44233b acpi_ac.** `drivers/power/acpi_ac/acpi_ac.cpp:acpi_ac_init_driver` never reads
    `_PSR`, so a machine booted on AC shows "offline". `acpi_ac_notify_handler` drops every value but 0x80.
15. **#686 xHCI reset timeout**, **#13 EHCI BAR validation**, **#12 TriggerExplore**, **#304 EHCI toggle**,
    **#89 UHCI iso finisher**, **#51/#50/#49 OHCI iso**, **#100 iso re-anchor**: small USB host fixes for bugs
    that are in Renga's unchanged code.
16. **#150 (errno half), #152 SYN-ACK, #146 NODELAY SWS**: TCP behaviour. Merge by hand into Renga's TCP, which
    has keepalive, TCP_INFO and linger-0. #150 and #152 bring harness-runnable tests.
17. **#529 HID reports**: real phantom-click race, but a port against Renga's d3a7887449. Has a unit test.
18. **#383, #385, #183 ps2_synaptics**: one use-after-free panic and several decode bugs in unchanged upstream code.
19. **#27 + #72 bounded port retries**, **#82 Bay Trail xHCI quirk**, **#101 late-controller explore**: larger hub
    and xHCI changes; medium risk.
20. New x86 capability (group d), after the fixes: #235 amd_acp; the eMMC series (#81, #86, #87, #77, #80) and
    SDIO (#276, #496); the Bay Trail tablet series (#263, #268, #536, #521, #264, #267, #312, #291, #522 AXP part,
    #127); #380/#381/#382 SMBus and RMI4; #198/#236 i2c_elan; #666 sony_snc; 11d7a64023 Westmere; #45/#282
    radeon_hd; #178 Intel BT firmware (option); d7c04ea70b and #560 for Parallels.

## 3. Notes

- **Renga-only bug found on the way:** `TCPEndpoint::~TCPEndpoint` does not `wait_for_timer(&fKeepAliveTimer)`.
  The keepalive timer is Renga's (9c6d91571f). Fix it together with #416.
- **Conflicts with Renga's own work:**
  - #529 conflicts with d3a7887449 (`MouseProtocolHandler` polling rate) and Renga's usb_hid hidraw/KDL changes.
  - d7c04ea70b conflicts with a55e2329f8 (virtio_gpu multi-output).
  - #150 and #152 overlap efd6464abe (linger-0 RST), 9c6d91571f (keepalive) and dcb5350b59 (TCP_INFO);
    `FLAG_*` values must be renumbered.
  - #144 is fully covered by Renga's AF_UNIX work. Do not import it: AF_UNIX is a protected component.
  - The xHCI units (#58, #84, #82, #100, #534, #686) all touch the file that holds Renga's `_CopyIsochronous`
    and debug-transfer changes; apply them in date order.
- **Conflicts with newer upstream (after 2026-11-08), to take first:** sdhci 2f862f6c5a and 64cd3ed99d (before
  #77/#81/#86/#87/#276/#496); i2c fed59b052f, ff66950332 and i2c_hid 8f5b65a505 (before #380 and the i2c_hid
  options); pch_i2c 9a317bda66 (before #494, #312); ACPI 1477c9ada0, 3b61c902e8 and 8b9eeeeabf (before #522);
  usb_disk 165cf8279a and dae49a3b0c (before #479 and #773-#777); xhci b60d2dea11, e19932f00a, 8848e73cbb (max
  ESIT payload for all devices, "discovered via Renku"); arp 1978db2268 (before #473).
- **Dependencies on other slices:** #306 and the P-Unit semaphore in #312 need Renku's `cpu_block_deep_idle`
  (kernel slice #269/#307). #594 needs the USB Kit half (apps-build-tests #595). #366 has no consumer here; judge
  it with the NVMe units in drivers-b (#1020 reset on timeout, #982).
- **EHCI iso series order:** #42 then #41, #40, #43, #44, #59, #60, #78. #78 fixes #44's 32-bit iTD size
  regression and must not be separated from it. Upstream 2308089774 (EHCI padding asserts) is already in Renga.
  Check the `static_assert`s still hold after #44 + #78.
- **Testing gap:** none of the USB host-controller fixes come with tests. QEMU offers `usb-ehci`, `pci-ohci` and
  `piix3-usb-uhci`, and Renga's harness already attaches usb-audio to its own xhci. Running the usb_audio suite on
  an EHCI and an OHCI controller would cover #40-#44, #49-#51, #59, #60 and #100. That is the cheapest way to make
  group b QEMU Tested.
- **Uncertain:**
  - #146: the RFC reading is sound, but holding runt segments on NODELAY sockets could add latency for some
    interactive programs. The persist timer bounds it at 1 s. Measure with the harness's network suites.
  - #460: I judged the two ordering fixes relevant on x86 (a store-load ordering needs a full fence there too),
    but did not confirm that the x86 path lacks it.
  - #426: `IS_USER_ADDRESS(NULL)` on x86_64 may already pass, so the fix may matter only on arm.
  - #82: large (+422) and tested on one Bay Trail tablet only; gated by PCI ID.
- **Architect decisions needed:**
  - (1) arm64/riscv64 board drivers (RPi4 #156/#157/#158/#155, Parallels #559/#560, JH7110 #488/#491/#492/#527/
    #537/#538/#539/#541/#721, Hyper-V arm64 #460) are skipped as tier D. Confirm, or open an arm64 batch.
  - (2) x86-32-only Poulsbo/SCH work (#26, #28, #29, #737): skip unless Renga builds an x86 image.
  - (3) Whether the Bay Trail tablet series (about ten units) and the eMMC/SDIO series go into batch 19 as group
    d, or into a later hardware batch. They are large and touch `drivers/` and `build/jam/`.
  - (4) #178 needs Intel Bluetooth firmware files in a package (licence: Intel redistributable).
