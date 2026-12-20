# Ledger: drivers-b (kernel add-ons and drivers, newer half), RenkuOS scan M-9

Scope: the 130 units in `slice-drivers-b.json`. Renku is scanned up to `25d5ad3271`, Renga is `origin/ce/main` at
`c5368a04de`, and upstream is `haiku-upstream/master`.

Method: I took each unit's combined diff, and each of its commits, and ran `git apply --cached --check` on a
scratch index of `origin/ce/main` and of `haiku-upstream/master`. Nothing was checked out. A = applies, so the
pre-image is still there; R = reverse-applies, so the change is already present; X = conflicts. I then read the
diffs of every bug fix and grepped or opened the function in both trees. For an upstream equivalent I name the
upstream commit, which Renga does not have unless I say so.

Renga's own changes in this area since `origin/master`:

- **USB:** `0cdb46ac31` (idle wait), usb_audio UAC2 (`042cbb63a7`), the KDL and hidraw changes to usb_hid and hid_shared.
- **NVMe:** multi-namespace support (`0758b11654`).
- **ACPI and file systems:** nothing.
- **Network:** TCP keepalive, SO_LINGER, TCP_INFO, QUIC UDP options, ip_mreqn and SO_TIMESTAMP (`976dcccced`), and
  the AF_UNIX batches (`2f6a1eb766`, `20ddccc472`, `a220f5823b`, `fcac2cd7b9`).
- **PCI:** boot splash (`a44b189058`).

Several Renku USB, i2c_hid and intel_lpe units here build on earlier Renku PRs from the drivers-a slice:

- PR 27, the hub port retry and power-cycle backoff;
- PR 82 and PR 84, xHCI endpoint recovery and the STALL reset;
- the i2c_hid `InputReadyLine` series (`5153bac807`, `dd62b72f0f`);
- the intel_lpe, baytrail_gpio, axp288 and rmi4_smbus/i801 imports;
- the earlier usb_disk series (`70a4f67c6e`, `6a6b8fff7f` to `d9f868cc1c`).

## 1. Ledger

Columns:

- **Grp** is the Batch-19 group.
- **Prot** marks a protected path: Y-drv is `src/add-ons/kernel/drivers/`, Y-krn is `src/system/kernel/`, Y-hdr is
  `headers/os/`, Y-app is `src/servers/app/`, Y-jam is `build/jam/`. The bus managers, busses, network and file
  systems are not on the list.

| Renku PR/commit | Area | What it does (one line) | Renga/upstream equivalent | Decision | Grp | Prot | Tests | Licence |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **NVMe** | | | | | | | | |
| #1020 `c1d694db63` | nvme | nvme_time_nsec() returned µs, so the CSTS.RDY waits were 1000x too long (hours) | Renga has the bug (`libnvme/nvme_common.h`); upstream `bd50312466` fixes it with system_time_nsecs() | upstream (`bd50312466`) | a | Y-drv | none | MIT (Haiku) |
| #1020 `0be4cb7965` | nvme | Gives each command 30 s, then resets the controller and resubmits I/O; the polling path no longer hangs forever | Renga `nvme_disk.cpp:await_status()` polls without a deadline once `polling>0`, and `(1<<timeouts)` overflows; upstream has the same code | port: adapt to Renga's multi-namespace `0758b11654` (reset lock and resubmit per *controller*, shared by namespaces) | a | Y-drv | none (VM debugger command used by the author) | MIT |
| #1020 `7571261094` | libnvme | reset and fail walk only the active I/O qpairs (avoids a NULL qpair->ctrlr panic) | same loop in Renga `nvme_ctrlr.c:nvme_ctrlr_reset/fail`; applies cleanly | take (only needed together with the reset above) | a | Y-drv | none | BSD (libnvme) |
| #956 `d01d385cb1` | nvme | NVME_QUIRK_NO_APST for SK hynix PC300 (1c5c:1285), which hangs under APST | Renga has none (`nvme_quirks.c`) | take | a | Y-drv | none | BSD/MIT |
| #982 `45e0e63e12`, `61a9d34414` | nvme, driveinfo | B_GET_DEVICE_FIRMWARE_REVISION ioctl, and driveinfo prints name, serial and firmware | absent in Renga and upstream | port (new constant in `headers/os/drivers/Drivers.h`); driveinfo part take | d | Y-hdr, Y-drv | none | MIT |
| **ACPI** | | | | | | | | |
| #987 `23c3373499` | acpi EC | EC query loop: `atomic_test_and_set` result misread, so one extra query runs and duplicate handlers queue | Renga `EmbeddedController.cpp:EcGpeQueryHandler` has the bug; upstream `bcd74640f0` | upstream (`bcd74640f0`) | a | – | none | MIT |
| #987 `07b6461231` | acpi | report a full DPC queue once, with AE_NO_MEMORY not AE_BAD_PARAMETER | upstream `ee29f08759` (B_NO_MEMORY becomes AE_LIMIT) | upstream (`ee29f08759`); Renku's "once" rate-limit is optional | a | – | none | MIT |
| #987 `4e8331b3cc` | acpi | Notify handlers on their own DPC queue `acpi_notify` (as Linux kacpi_notify) | Renga `ACPICAHaiku.cpp:AcpiOsExecute` uses a single `acpi_task` queue; upstream the same | port (small; fits after `ee29f08759`) | a | – | none | MIT |
| #987 `a30f8c40a3` | acpi EC | EC query handler yields after 16 queries so GPE methods behind it run | absent in Renga and upstream; applies to both | take | a | – | none | MIT |
| #780 `f0b75f658b` | acpi_thermal | ACPI name as fallback when _STR is missing (stops the ActivityMonitor log spam) | Renga lacks it; applies | take | a | Y-drv | none | MIT |
| #883 `133f64d7b1` | acpi_thermal | drives the Intel DPTF sensors (INT3403/INTC1043) as thermal zones | Renga lacks it; applies | take | d | Y-drv | none | MIT |
| #988 `644e70c552` | acpi_als | turns tracing off | Renga has acpi_als with tracing on; applies | take | a | Y-drv | – | MIT |
| **USB host controllers, bus manager, HID** | | | | | | | | |
| `0f06921162` (#986) | usb ehci/xhci | lets a high-bandwidth (Mult>0) isochronous packet be MaxPacketSize*(MaxBurst+1) | Renga has upstream `23150796f7` (MaxBurst split) but still rejects: `xhci.cpp:SubmitNormalRequest` checks `packetLength > pipe->MaxPacketSize()` and `ehci.cpp:SubmitIsochronous` checks the same; Renga's usb_webcam caps packets at `&0x7ff` (CamDevice.cpp:596) | taken (batch 21, M-22 d): 089f292470: only the ehci and xhci size checks; Renga already had upstream's Pipe split (23150796f7) and the multiplier from MaxBurst() | b | – | usb_audio, uvc; QEMU has no high-bandwidth endpoint | MIT |
| #940 `975930154f` | xhci | do not configure zero-bandwidth isochronous endpoints (alternate 0) | upstream `5ddb291568` (no pipe for MaxPacketSize 0) does the same in the bus manager | upstream (`5ddb291568`) | b | – | none | MIT |
| #1011 `c8e56ab62b` | xhci | Max ESIT Payload for full- and low-speed periodic endpoints (VL805 "Bandwidth overrun") | upstream `8848e73cbb`, the same one-line change | upstream (`8848e73cbb`) | b | – | none | MIT |
| #1014 `e9a60681e3` | usb | InitSuperSpeed before InitCommon | in Renga (in-renga list) | have | b | – | – | MIT |
| #1014 `dc214819ac` | xhci | caps the SS isochronous Max ESIT Payload at one burst (Mult is not programmed) | Renga `xhci.cpp:ConfigureEndpoint` uses bytesPerInterval uncapped; upstream the same | port (2 lines; context differs only by the comment from `8848e73cbb`) | b | – | none | MIT |
| #995 `76d2df5b26`, `b4c10cca3f` | xhci | builds physical bulk TDs per fragment, so 512 KiB DVD reads no longer Babble; 64 KiB TRB boundary | upstream `dae49a3b0c` forbids fragmented physical transfers and caps usb_disk (not in Renga) | upstream (`dae49a3b0c`); Renku's 64 KiB TRB-boundary split is optional | b | Y-hdr (`USB3.h`, upstream part) | none | MIT |
| #1043 `034342d487` | xhci | detects a controller gone from the bus (all-ones registers, Thunderbolt): ports report disconnect, I/O fails at once | absent in Renga and upstream; Renga's `xhci.cpp:GetPortStatus` reads all-ones as connected, over current, all change bits | port | b | – | none (Dell XPS 15 hardware) | MIT |
| #751 `6e40453585`, `87911d9240` | xhci | resets an endpoint halted by a transaction error or babble, rate-limited; skips endpoints being torn down | Renga has no `_RecoverHaltedEndpoint` at all; needs drivers-a PR 82 and PR 84 first | port after drivers-a PR 82 and PR 84 | b | – | none | MIT (AirOS) |
| #751 `3cb475c129` | usb | reset_port() re-enumerates the device, as USB3.h documents | Renga `usb.cpp:reset_port` only resets the port, and the device stays at address 0 | taken (batch 21, M-22 d): 4b6ea6abff, plus 7d23316fb8 (Stack::TriggerExplore(), which upstream dropped) | b | – | built; usb_hid calls it only after transfer errors QEMU cannot cause | MIT |
| #751 `b9e0ffe758`, `80a1b411f4`, `1158ff3066` | usb_hid | retries the report descriptor 4 times, waits after an error, resets the device after 1 s of failures | absent in Renga; Renga's usb_hid carries the KDL and hidraw work, protected | taken (batch 21, M-22 d): b8f6051a46, ce01a9c90e, 357b946e70, applied cleanly onto Renga's usb_hid (its KDL and hidraw work kept) | b | Y-drv | kdl, crashlog, pointer; the retry paths need a failing device | MIT |
| #687 `ea2e7149f0`, `5ddd190a93` | usb hub | powers a port again after over-current, at most 3 times | absent in Renga and upstream | taken (batch 21, M-22 d): f831daeea6, f3a00c9db6 | b | – | built; no QEMU over-current | MIT |
| #1018 `7c67b8cea1`, `687c171094` | usb hub | sets up again a hub that stopped answering (VL805), and gives back its reset budget | absent | port after PR 27 | b | – | none | MIT |
| #795 (5 commits) | usb | upstream imports: spinlock per controller, hub class requests, ehci alignment; plus a Renku rename | `65900162d8`, `ebd333ce09`, `e709086758` are in Renga (R/R) | have; skip `cf0752454e` (Renku naming), skip `8738660b3f` (UPSTREAM.md) | b | – | – | MIT |
| #1104 `8427a5bfb6` | ehci | finish thread at urgent priority | upstream `fc4c4cc7aa` | upstream (`fc4c4cc7aa`) | b | – | – | MIT |
| #1067 `baf7087a02` | ehci | fixes a double free of the stray descriptor in FreeQueueHead | absent; applies | taken (batch 21, M-22 d): 36a50b093a | b | – | pointer suite on EHCI | MIT |
| #1069 `543afa4435` | ehci | cleanup thread no longer stops at a freed QH address, which leaked queue heads, descriptors and buffers | absent; applies | taken (batch 21, M-22 d): 240b70b5d9 | b | – | pointer suite on EHCI | MIT |
| #1069 `9946aba0bf` | ehci | rings the async-advance doorbell once per burst (performance) | absent; conflicts with Renku's earlier ehci context | optional, not taken in batch 21 (performance; conflicts with Renku's earlier ehci context) | b | – | none | MIT |
| #1071 `173286d007` | ehci | clears the isochronous bounce buffer only for OUT | absent; small conflict | port | b | – | none | MIT |
| #1258 `c7fd5c38ea` | ehci | sets the iTD next-page pointer for the last packet too (it wrote to physical address 0) | absent in Renga and upstream; applies | take | b | – | none | MIT |
| #1170 `22f9d73865`, `a2a232806a` | ohci | clears a halt caused by the last TD (a stalled endpoint stayed dead) | absent; applies | take | b | – | none | MIT |
| #1298 `ad48bcb870` | usb | frees usb_isochronous_data with its Transfer (leak per isochronous transfer; webcams, audio) | absent in Renga and upstream (`Transfer.cpp` destructor); applies | taken (batch 21, M-22 d): 03e9308ead | b | – | usb_audio, uvc (isochronous on xhci); the leak is a few bytes per transfer, no practical check | MIT |
| #690 `68cfb2ba5a`, `f6b5beb465` | xhci, device_manager | StarFive JH7110 xHCI glue, and FDT lookup in busses/usb | absent | option (board-specific, RISC-V) | d | Y-krn | none | MIT |
| **usb_disk and storage** | | | | | | | | |
| #759 `788d92d7ac` | usb_disk | reads the CSW after a short data stage (no reset or retry storm) | absent; applies | take | b | Y-drv | none | MIT |
| #759 `88be4eb3b4`, `351e4b6f97` | usb_disk | B_RAW_DEVICE_COMMAND and B_SCSI_READ_CD (libdvdcss, cdda on USB drives) | absent | port, with the earlier Renku usb_disk series (`70a4f67c6e`..`d9f868cc1c`) | d | Y-drv | none | MIT |
| #973 `de27b39ac9`, `ad44f4f36b` | usb_disk, partitioning | CD block sizes as Linux takes them; bounded walks and range checks in amiga/apple/atari/gpt/sun maps; nesting limit | partitioning hardening absent in Renga (upstream has only gpt `a3cf479c3a`) | port: the partitioning and KDiskDeviceManager part first (group a), then usb_disk | a | Y-krn, Y-drv | none | MIT |
| #1070 `4622b6965a` | usb_disk | queues the IN data stage together with the CBW (throughput) | absent | port (after the series) | b | Y-drv | none | MIT |
| #1155 `c8db82a544` | IOSchedulerSimple | ends a request after a partial transfer (the caller got a length past the gap) | absent in Renga and upstream; applies cleanly | take | a | Y-krn | none | MIT |
| #1155 `4b39f9e0e7`, `fcdaa0e457`, `094be62524` | usb_disk | clamps transfers to the medium size (dd on raw device), only while the size is known | absent | port (after the series) | b | Y-drv | none | MIT |
| #1171 `b5109479ef` | usb_disk | queues the CBI (UFI floppy) status interrupt once per command | absent | port (after #973) | b | Y-drv | none | MIT |
| #955 `7cb88e1a12` | scsi_periph | a failed transfer is not reported as done (stale bytesTransferred) | upstream `fffb06fb2e` (initializes bytesTransferred to 0), plus `c2549d2b6e` | upstream (`fffb06fb2e`, `c2549d2b6e`) | a | Y-drv | none | MIT |
| **File systems** | | | | | | | | |
| #734 `90eb381116` | fat | mounts a volume larger than its partition read-only instead of refusing it | absent; applies to both | take | a | – | none | MIT/BSD |
| #736 `cdb5255b92` | fat | FAT UTF-8 filename handling (upstream import) | in Renga | have | a | – | – | BSD |
| #736 `5a1fa54b6b` | fat | buffer overflow fix | upstream `6778d8b7c8`, not in Renga | upstream (`6778d8b7c8`) | a | – | – | MIT |
| #736 `bddf5be0b6` | fat_tools | fatfixname builds without libkernelland_emu | Renga has fat_tools; applies | take | a | – | – | MIT |
| #897 `026457c461` | fat | label handling (upstream import) | upstream `f5a64ce619`, not in Renga | upstream (`f5a64ce619`) | a | – | fat_label test (upstream) | MIT |
| #897 `db95d0a1ff` | fat | frees the block cache and lock when read_label fails at mount | applies to upstream, not Renga (needs `f5a64ce619`) | take after `f5a64ce619` | a | – | – | MIT |
| #923 `3f9640cd46` | fat | validates converted labels before strncmp (negative length) | needs `f5a64ce619` | take after upstream | a | – | – | MIT |
| #908 `64bf7ced00` | fat | 64-bit BPB geometry check; label entry offset within its sector; calloc NULL check | Renga `support.cpp:check_bootsector` underflows; upstream `2093b94ac0` covers other bugs | port after `f5a64ce619` and `2093b94ac0` | a | – | none | MIT |
| #957 `0e97018663` | fat | long name fallback, label sector, user_memcpy in ioctls, BPB checks | absent; overlaps #908 (label offset) | take (merge the label-offset hunk with #908) | a | – | none | MIT |
| #922 `d48e25bc96` | xfs | validates device capacity and root inode lifetime | absent; applies | take | a | – | none | MIT |
| #921 `7f1551be77` | btrfs | superblock validation, integer arithmetic | absent; applies | take | a | – | none | MIT |
| #907 `a5fc6d489a` | ntfs | scanner and mount lifetime hardening | absent; applies | take | a | – | none | GPL (ntfs-3g module; edits only) |
| #969 `408cfa34a8`, `021a28a3c6` | xfs, btrfs | checks on-disk values, stops endless walks, no double free of the root inode, keeps all system chunks | absent; conflicts on Renku context | port (after #921 and #922; also take upstream xfs `cfbd932dfc`, `558d7d61e4`, `9f2d872bd6`) | a | – | none | MIT |
| #968 `1d252e8c0a` | ext2, exfat, ufs2 | checks on-disk values instead of panicking | absent; applies to both | take | a | – | none | MIT |
| `a25473a1ad` | iso9660, udf | checks lengths and positions read from disk | absent; applies to both | take | a | – | none | MIT |
| #715 `39a0bfc699` | bfs | keeps index keys shorter than the key type out of trees; checkfs rebuild | upstream `78ec2c46f2` (rejects wrong-size index values) + `3f0168315b` | upstream 78ec2c46f2 + 3f0168315b taken (batch 21, M-22 a); checkfs/_ValidateChildren part and the old-key removal ported (exact key size, as upstream) | a | – | bfs_index_key_size_test; harness: bfs_index_keys_test (storage) | MIT |
| #981 `b21e125dc3`, `03c0d4e944` | bfs | log entries that fill the log or end at its end; refuses a zero-length log | absent; whole unit applies | taken (batch 21, M-22 a) | a | – | bfs_journal_test (storage) | MIT |
| #553 `b37d5e6d5d`, `2b6f77ded5` | bfs | a write no longer zeroes data another write put into its gap (concurrent grow) | absent; conflicts in `Inode.cpp` | ported (batch 21, M-22 a) | a | – | bfs_concurrent_grow_test, run by bfs_grow_test (storage) | MIT |
| #800 `a4de0b3166` | cdda | saves CD names when they change, not only at unmount | absent; applies | take | a | – | none | MIT |
| #1161 (7 commits) | bindfs | include/exclude name filters on mounts | absent; applies | option (new feature; Renguin namespaces do not use it) | d | – | none | MIT |
| **Network** (`src/add-ons/kernel/network`) | | | | | | | | |
| #765 `31d7e383c6`, #772 `f319793488`, #766 `606e54f568` | arp | frees unsent queued and announcement buffers; syncs the reply header | upstream `f852b69310`, `666c8a1bf6`, `4c7c771540` | upstream | a | – | none | MIT |
| #769 `449a69f17b` | arp | lifts a temporary reject once the address is learned | upstream `1978db2268` (update replaces the flags) | upstream (`1978db2268`) | a | – | none | MIT |
| #778 `784e22e531` | arp | the timer no longer removes an entry updated while it ran | absent in Renga and upstream; applies | take | a | – | none | MIT |
| #793 `ee564e81e1`, `7dcc6d8efc` | arp | unregisters handlers if init fails; drops entries on uninit (ifconfig --delete lockup); reads protocol once | absent; applies | take | a | – | none | MIT |
| #790 `91482bb3b1` | udp | queues the incoming buffer itself for unicast | upstream `df86bc8e53` | upstream | a | – | – | MIT |
| #1191 `219cd65d2c` | udp | validates datagram length; IPv6 zero checksum | length: upstream `63e9bae932`; the IPv6 zero-checksum rejection is absent | upstream + port the IPv6 zero-checksum hunk | a | – | none | MIT |
| #1114 `ecbb4ca046` | udp/ipv4 | leaves multicast groups at udp_free (deliver_multicast use-after-free) | upstream `74d820f3ab` (references in deliver_multicast) + `b7a879960e` | upstream | a | – | – | MIT |
| #1040 `bdc79c6760` | udp | default 128 KB receive buffer | absent; applies (check against Renga's QUIC options `836867b51a`) | take | a | – | none | MIT |
| #783 `854cdd374d` | tcp | aborts the spawned child if _Spawn() fails | absent; applies | take | a | – | none | MIT |
| #1097 `bfbe20eacc` | tcp | drops broadcast and multicast input | absent; applies | take | a | – | none | MIT |
| #1033 `05c3de63c8` | tcp | reopens TIME_WAIT on a new SYN; keeps SYN-SENT on a stale RST | absent; applies over Renga's TCP work | take | a | – | none | MIT |
| #1079 `7b1453cd3e` | tcp | grows the send buffer with the connection | absent; conflicts (Renku TCP throughput PRs) | port (performance; after the Renku TCP throughput PRs in the network slice) | d | – | none | MIT |
| #784 `a87b3b4a42` | ipv4 | fragment ranges checked in 32 bits; keeps buffers on merge failure | partly upstream `1274f9f191`, `80efdad9de`, `649025b545`; Renku's hunk still applies to both | upstream, then take | a | – | none | MIT |
| #802 `c0f6a748ac` | ipv4 | releases multicast interface references outside the groups lock (lock inversion) | absent; needs Renku #971 | port after #971 (network slice) | a | – | none | MIT |
| #1098 `bca7a5f1bf`, `1aa328992d` | ipv4 | rejects invalid source addresses (martians), loopback only from loopback | absent | port (behaviour change: check Renguin and loopback users) | a | – | invalid_source_test.py (host) | MIT |
| #1177 `bcd987de2d` | ipv4, ipv6 | rejects fragmenting below the minimum fragment size (infinite loop) | absent; applies to both | take | a | – | none | MIT |
| #894 `6b67a1a97e` | ipv6 | walks extension headers by their real length (endless loop); NULL protocol; multicast source | absent | port | a | – | none | MIT |
| #910 `b79b0fdc8b` | ipv6 | full-size payloads (TCP on ::1 stalls) | upstream `51e9192da6` | upstream | a | – | – | MIT |
| #1176 `2142d8cb6e` | ipv6 | fragment reassembly hardening (RFC 8200, RFC 5722, resource caps) | partly upstream `80efdad9de` (stale-timer race, MAX_HASH_FRAGMENTS) | port the rest after `80efdad9de` | a | – | none | MIT |
| #1187 `dce7d495f0` | ipv6 | releases the interface reference after a membership change | upstream `0fa4a75180` | upstream | a | – | – | MIT |
| #1187 `b46e1f100c`, `baa5890da2` | ipv6 | routed interface for index-0 joins; syncs the multicast template with the hardened IPv4 | partly upstream `52ab6d46fa` (delivery) | port | a | – | none | MIT |
| #1194 `7b6ba7bc9f` | ipv6 | MCAST_JOIN_GROUP/LEAVE_GROUP (RFC 3678) | absent; conflicts with Renga `976dcccced` (ip_mreqn) | port (merge with Renga's ip_mreqn code) | d | – | none | MIT |
| #932 `9b947fdb27`, #1196 `be172acfd7` | icmp6 | right quoted length in errors; error mapping | upstream has both (R on upstream; `c2cb37c586`, `3b56080974`) | upstream | a | – | – | MIT |
| #1188 `278cda32f5` | icmp6 | echo reply checksum over the reply; missing break | absent in Renga and upstream; applies | take | a | – | none | MIT |
| `2cc87bba56` | ipv6_datagram | drops NDP from off-link (hop limit 255) | upstream `f1426a84ad` | upstream | a | – | – | MIT |
| #801 (8 commits) | ipv4 multicast | upstream multicast imports | all in Renga | have | a | – | – | MIT |
| #1080 `d5a846bcab` | unix | a blocking stream send completes in full; EPIPE after the peer closed | bug in Renga: `UnixFifo.cpp:_Write` stops once BytesTransferred >= minimumWrite and `UnixStreamEndpoint::Send` writes once | port into Renga's AF_UNIX (protected Renga work: keep the SCM_RIGHTS and credentials on the first chunk) | a | – | unix_stream_send_test (runs in guest) | MIT |
| `3a5b82931c` | ppp | copies ioctl data from user; checks peer lengths | absent; applies | take | a | – | none | MIT |
| #1182 `bf33f8d8fd`, #1271 `2d97763756` | dns_resolver | validates request messages; aligns serialized sockaddrs | absent; applies | take | a | – | none | MIT |
| **virtio** | | | | | | | | |
| #718 `849b43a3e5` | virtio_net | control-queue commands time out (no endless spin) | absent; applies | take | a | Y-drv | none | MIT |
| #1058 `dcfae68061` | virtio_net | ETHER_NONBLOCK no longer inverted | absent; applies | take | a | Y-drv | – | MIT |
| #1059 `cf0b6baa54` | virtio_net | ETHER_SET_LINK_STATE_SEM, link changes | absent | take (after #718) | d | Y-drv | – | MIT |
| #1060 `d3a7ff25bf` | virtio_net | validates RX used length (overflow from the device) | absent; applies | take | a | Y-drv | – | MIT |
| #1061 `86492bcd0e` | virtio_net | unwinds init failures | absent | take (after #718) | a | Y-drv | – | MIT |
| #1054 `ca3f3654c6` | virtio-pci | programs queue_size on modern virtio-pci (smaller queues, e.g. virtio-scsi) | Renga `virtio_pci.cpp` never writes queue_size; upstream the same | port (check Renga's virtio-sound and virtio-blk queue sizes) | a | – | none | MIT |
| #1054 `2299fcbcd3` | virtio-mmio | rewrites virtio-mmio onto the bus-manager transport | Renga has the old legacy driver | option (ARM/RISC-V only) | d | – | none | MIT |
| **PCI, SMBIOS** | | | | | | | | |
| #785 `19fde3a2f1` | pci | keeps BARs the firmware placed outside the host-bridge windows | absent; applies | take (test on Renga hardware) | a | – | none | MIT |
| #1042 `8aee756704` | pci | leaves the PCI name table out of the kernel module (boot floppy size) | n/a | skip: only for a floppy-size problem Renga has not reported | – | – | – | MIT |
| #1116 `493889e3ee` | smbios | validates the entry point and frees the table copy (726 MiB leak under SeaBIOS) | Renga `smbios.cpp` never frees and does not validate; upstream `b1a07659d2`, `2b706d72c9`, `5d9bbd9492` | upstream; port the checksum check (upstream still says "TODO: Validate checksum") | a | – | none | MIT |
| **Input** | | | | | | | | |
| #958 `b3f3191402` | usb_hid, ps2, input_server | checks key repeat values and keycodes (bitmap bounds) | absent; applies over Renga's KDL changes | taken (batch 21, M-22 d): b08c29cdb5 | c | Y-drv | kdl_keyboard_repeat_test (fails on the old handler) | MIT |
| #884 `7f1a39f68b` | ps2_synaptics | finger width for packets without a finger (taps cancelled, false right clicks) | absent; applies | take | c | – | none | MIT |
| #877 `6e9cc6dfde` | ps2, rmi4_smbus, i801 | InterTouch by default | Renga has no rmi4_smbus or i801 | taken (batch 21, M-22 c, after the rmi4/i801 import): 2df49046cf | d | Y-drv | – | MIT |
| #1019 `869c70abfb` | hid_shared, i2c_hid | Precision Touchpad protocol handler | absent | taken (batch 21, M-22 c): 80c79e1323, applied cleanly onto Renga's hid_shared (i2c_hid only). Control Panel switch "precision_touchpad" | d | Y-drv | none | MIT |
| #805 `6785eba4af`, #807 `60c07ba137`, #806 `b009578439`, #1010 `cad288eadd` | i2c_hid | reset and power fixes; read thread; Tiger Lake-LP and plain-IRQ input-ready line | Renga lacks Renku's InputReadyLine base; upstream `8f5b65a505` adds interrupts differently | port after deciding upstream `8f5b65a505` against Renku's InputReadyLine (drivers-a) | d | Y-drv | none | MIT |
| #779 `b7f0b646e1`, #804 `50a842c45f` | pch_i2c | recovers the bus after a timeout; waits again after an early wake-up | absent; upstream `77df5e3921`, `9a317bda66` touch the same code | port after the upstream pch_i2c commits | a | – | none | MIT |
| #542 `d6902b734e` | pch_i2c | clears interrupts by reading; ends a transfer on an abort | clear-by-read is upstream `9a317bda66` | upstream; port the abort hunk | a | – | – | MIT |
| #542 (6 other commits) | pch_i2c, fdt | device-tree front end for DesignWare I2C; get_node_prop() | absent | option (FDT boards) | d | Y-hdr (`FDT.h`), Y-jam | dw_i2c_timing_test (host) | MIT |
| #684 | soc_buttons, baytrail_gpio | Bay Trail tablet volume buttons | Renga has no baytrail_gpio | skip until baytrail_gpio is imported | d | Y-drv, Y-jam | none | MIT |
| #1259 `3efccf532d` | kionix_accel, pch_i2c | Kionix accelerometer driver | absent | option | d | Y-drv, Y-jam | none | MIT |
| **New drivers and platforms** | | | | | | | | |
| #815 (3 commits) | intel_cpu_thermal | per-core and package temperature of Intel CPUs from MSRs | Renga has pch_thermal and amd_thermal only | take | d | Y-drv, Y-jam | none | MIT |
| #556, #680, #650, #1008 | intel_lpe | SOF IPC, DSP IRQ, microphone, 32/48/96 kHz | Renga has no intel_lpe | defer with the base intel_lpe import (drivers-a) | d | Y-drv | none | BSD-3 (sof), MIT |
| #1030 `4a83f829aa` | axp288 | clears the power up/down reason | Renga has no axp288 | defer with the axp288 import | d | Y-drv | – | MIT |
| #739, #741–#749 | radeon_hd | GFX8 render node: VRAM allocator, GPU VM, IRQ fences, command submission, BOs, user fences | absent in Renga and upstream | option (large, about 15k lines, needs a userland/Mesa consumer; AMD headers MIT) | d | Y-drv, accelerant | VramAllocatorTest (host), gpunodetest (needs GFX8 GPU) | MIT |
| #712, #719 | powervr_jh7110 | PowerVR BXE-4-32 GPU driver for JH7110 | absent | option (RISC-V board) | d | Y-drv, Y-jam | powervr_test (board) | MIT; rogue/ files GPL-2.0 OR MIT (use under MIT) |
| #578 | sunxi_mmc | Allwinner SD/MMC host (from air/OS) | absent | option (ARM board) | d | Y-jam | none | MIT |
| #580 | goodix_touch | Goodix GT9xx touchscreen (A64) | absent | option (ARM board) | d | Y-drv, Y-jam | none | MIT |
| #997 | axp15060 | read-only AXP15060 PMIC | absent | option (RISC-V board) | d | Y-drv, Y-jam | none | MIT |
| #689 | jh7110_cpufreq | PLL0 and CPU scaling, USB PHY clock | absent (no jh7110 cpufreq in Renga) | option, with the JH7110 base | d | – | none | MIT |
| **nvmm** | | | | | | | | |
| #1223 `56c9aaef98` | nvmm vmx | hides CPUID leaf 0x15 from guests (APIC timer storm) | absent; applies to both | take | a | Y-drv | none | BSD/MIT |
| #1224 `964f44a427` | nvmm | address-space and cache lock order | upstream `88ede2e78c`, identical | upstream | a | Y-drv | – | MIT |
| #1225 `8830c56a88` | nvmm | deletes the guest address space (leak per VM) | Renga calls RemoveAndPut() but never deletes it | port (the `delete` part) | a | Y-drv | none | MIT |
| #1226 `3fe3625bae` | nvmm | FXSAVE on CPUs without XSAVE | upstream `6956f1e7bd` (mask always X87+SSE uses fxsave) | upstream | a | Y-drv | – | MIT |
| #1262 `1ab639046a` | nvmm | kicks only the CPUs running the guest on EPT/NPT change | applies to upstream, not Renga | upstream nvmm commits first, then take | d | Y-drv | none | BSD/MIT |
| **Out of scope or grouped** | | | | | | | | |
| #1047 (71 commits) | upstream sync | Renku's merge of upstream Haiku (endian.h, cppunit, kernel thread/signal, BFS, sdhci, …) | 67 are upstream commits; 4 are already in Renga | upstream (Renga takes them in its own upstream sync); take `9ae32680c6` (broadcom43xxn htole16) only if the endian.h import breaks Renga's build; skip `6d68d302f0` (Renku build reverts) | – | many | upstream cppunit | mixed upstream |
| #603 | app_server | "glass" blur behind windows on a composited desktop | Renga has its own app_server work and the Wayland compositor (protected) | skip: Renku-specific UI effect; Renga's compositor stays | c | Y-app | – | MIT |
| UPSTREAM.md, docs and Renku naming commits in #736, #795, #801, #897 | docs | Renku's ledger notes | – | skip: Renku-specific | – | – | – | – |

## 2. Ranked list (highest value at lowest risk first)

1. **#1258 ehci iTD next page** (`c7fd5c38ea`, take). An isochronous packet that crosses a page at the end of a
   transfer is DMA'd to physical address 0. In Renga's `ehci.cpp:SubmitIsochronous` the fill loop sets
   `buffer_phy[n+1]` only when more data follows. 10 lines; applies.
2. **#1298 usb isochronous data leak** (`ad48bcb870`, take). `Transfer.cpp:~Transfer` on Renga frees only control
   request data. Renga's usb_audio and UVC work queue hundreds of these transfers a second. 4 lines.
3. **#1116 SMBIOS leak** (upstream `b1a07659d2`, `2b706d72c9`, `5d9bbd9492`). Renga
   `generic/smbios/smbios.cpp:smbios_scan` does `malloc(tablePhysLength)` with no free and no validation. Under
   SeaBIOS the bogus "_SM3_" string gives a 726 MiB allocation, which matters for Renga's QEMU harness.
4. **#1020 NVMe hang** (upstream `bd50312466`, then port `0be4cb7965`, take `7571261094`). In Renga
   `nvme_disk.cpp:await_status()`, once `info->polling > 0` it waits `min(5 s, (1<<timeouts) ms)` with no
   deadline, so a stalled controller hangs all I/O. `nvme_common.h:nvme_time_nsec` returns µs. The port must
   follow Renga's per-namespace devices (`0758b11654`).
5. **#956 NVMe APST quirk** (take). Renga has no NO_APST quirk (`nvme_quirks.c`), and the SK hynix PC300 hangs.
   12 lines.
6. **#987 ACPI EC** (upstream `bcd74640f0` and `ee29f08759`, take `a30f8c40a3`, port `4e8331b3cc`). Renga
   `EmbeddedController.cpp:650` still has `while (atomic_test_and_set(...))` with no `!= pending`, and
   `ACPICAHaiku.cpp:AcpiOsExecute` uses one queue that Notify() floods.
7. **#1080 AF_UNIX blocking stream send** (port). Renga `UnixFifo.cpp:_Write` breaks out once
   `BytesTransferred() >= minimumWrite`, so a 4 MiB blocking write() returns about 64 KiB. This breaks record
   framing for Linux programs under Renguin. The test runs in the guest. It touches protected Renga AF_UNIX code,
   so it is merged, not replaced.
8. **#793 and #778 ARP** (take). `arp.cpp:arp_uninit_protocol` on Renga deletes the protocol while cache entries
   still point at it, and `ifconfig --delete` during resolve locks up. `arp_timer` removes re-updated entries.
   Both apply cleanly.
9. **#1043 xHCI controller removal** (port). In Renga `xhci.cpp:GetPortStatus`, all-ones PORTSC reads as
   connected, over current and changed, so a Thunderbolt-hosted xHCI causes endless phantom re-enumeration and a
   stuck mount.
10. **`0f06921162` high-bandwidth isochronous** (port). Renga `xhci.cpp:SubmitNormalRequest`
    (`packetLength > pipe->MaxPacketSize()`) and `ehci.cpp:1173` reject packets above 1024. Renga's usb_webcam
    caps at `&0x7ff` (`CamDevice.cpp:596`), so UVC cameras get 1/3 of their bandwidth. Pair it with
    `dc214819ac` (SS Max ESIT cap).
11. **File-system hardening:** #968, `a25473a1ad`, #921, #922, #907, #981 (take); #969 and #553 (port). Renga has
    no own changes in these file systems, so they are low conflict.
12. **FAT:** take upstream `6778d8b7c8`, `f5a64ce619` and `2093b94ac0`, then Renku #734, #908, #923, #957 and
    `db95d0a1ff`. Renga `support.cpp:check_bootsector` computes `dataSectors` in 32 bits with no underflow check,
    and `dosfs_write_fs_stat` indexes the sector buffer with the directory-relative offset.
13. **#1155 IOSchedulerSimple partial transfer** (take `c8db82a544`; protected kernel path). The request's
    transfer size goes past a gap of unread data.
14. **#1067 and #1069 `543afa4435` EHCI** double free and queue-head leak (take). **#1170 OHCI** halt after the
    last TD (take).
15. **Network bounds** (take): #1177 (an infinite loop on a tiny MTU), #894 (an endless IPv6 extension-header
    loop, port), #784, #1188, `3a5b82931c` (ppp user copies), #1182 and #1271 (dns_resolver), #783, #1097, #1033.
16. **virtio:** #718, #1058, #1060, #1061, #1059 (take); `ca3f3654c6` (port; Renga's `virtio_pci.cpp` never
    programs queue_size).
17. **Small fixes:** #780 and #883 acpi_thermal, #958 key and keycode bounds, #884 synaptics width, #1223 nvmm
    CPUID 0x15 (take).
18. **#815 intel_cpu_thermal** (take, new driver, self-contained).

## 3. Notes

- **Prerequisites in drivers-a.** #751, #687 and #1018 (xHCI halt recovery, hub over-current and hub recovery)
  sit on Renku PR 27, PR 82 and PR 84. The i2c_hid units (#805, #806, #807, #1010) need the Renku InputReadyLine
  series. The intel_lpe units (#556, #650, #680, #1008), #1030 axp288, #684 baytrail_gpio and #877 rmi4/i801 need
  imports from the earlier slice. The usb_disk units here (#759 except `788d92d7ac`, #973, #1070, #1155, #1171)
  need Renku's earlier usb_disk series. Decide them together with the drivers-a ledger, and keep the order.
- **Overlap with upstream.** Haiku has taken many Renku findings in its own form, often "Problem discovered via
  RenkuOS" (ARP, UDP, ICMPv6, IPv6 payload, NDP, NVMe time, ACPI EC, xHCI ESIT, zero-size pipes, nvmm lock
  order). Renga should take the upstream versions, so that a later upstream sync does not conflict, and port
  only the Renku-only remainders listed above.
- **Protected-path conflicts.**
  - #1080 touches Renga's AF_UNIX work (SCM_RIGHTS boundary, credentials and F-58 message semantics). Renku's
    chunked send must keep ancillary data on the first chunk only, which Renga's `UnixFifo::Write` now
    guarantees.
  - #958 and the usb_hid parts of #751 touch files that carry Renga's KDL keyboard and hidraw work: merge them,
    do not replace.
  - #1155 `c8db82a544` and #973 `ad44f4f36b` touch `src/system/kernel/`.
  - #982 and #995 (upstream `USB3.h`) touch `headers/os/`.
  - The architect must approve these.
- **NVMe reset with multi-namespace.** Renku's reset lock and its "set features again after reset" are per
  device. In Renga several namespace devices share one `nvme_ctrlr`, so the reset state must move to a
  per-controller structure. Otherwise two namespaces could reset the same controller twice.
- **#1098 (IPv4 martian filtering)** changes behaviour. Renguin and any loopback-sourced traffic over
  non-loopback devices must be checked before it lands.
- **#1042 (PCI names)** is only worth it if Renga's x86_64 boot floppy is near its limit. I did not check
  Renga's image size.
- **Licences.** All new files are MIT or BSD-3. The powervr `rogue/` files are "GPL-2.0-only OR MIT" and are
  fine under MIT. ntfs edits sit inside the existing GPL ntfs module. There is no CDDL.
- **Not in this slice.** I found no units here for HDA, Bluetooth HID with stored bonds, UVC driver code,
  amd_acp or usb_audio driver code. M-9 named them, so they must be in drivers-a or media. Several units here
  still affect those Renga components indirectly: `0f06921162`, #1298 and #1258 for UVC and usb_audio, and
  #1011 for USB headsets on VL805.
- **Uncertain.**
  - #769 against upstream `1978db2268`: upstream sets `entry->flags = flags` on update. I judged this
    equivalent for the #18816 case, but did not test it.
  - #995: upstream `dae49a3b0c` avoids fragmentation instead of handling it. Renku's 64 KiB TRB-boundary rule is
    a separate spec point that upstream does not address. Its value is low while vectors are page-aligned.
  - #1176 is about 170 lines of reassembly rework. It needs review against upstream `80efdad9de`.
