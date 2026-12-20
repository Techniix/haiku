# RenkuOS imports: ledger and first scan

M-9 (maintainer, relay, 2026-12-13) makes RenkuOS (github.com/RenkuOS/Source) a source under M-6, with nine rules
(roadmap, section 1.2). This document is the ledger rule 8 asks for. It has one row per candidate, with the
comparison and the decision for each. Rows are in the per-area files listed below. Rescan from the last commit
scanned as the first piece of every batch.

| Item | Value |
| --- | --- |
| Last Renku commit scanned | `25d5ad3271` (`renku/main`, 2026-12-14 02:34 UTC, Renku PR #1273 merged; highest PR #1298) |
| Compared with | Renga `origin/ce/main` `c5368a04de`; upstream Haiku `haiku/master` `9f2d872bd6` (2026-12-13) |
| Renku's fork point from upstream | `0eb0a29caa` (2026-09-15) |
| Renga's upstream base | `4197d30fc1` (2026-11-08, hrev60381) |
| Renku licence | Haiku's: MIT unless a file's header says otherwise; checked per file in the rows |

## Method

1. **Fetch.** `renku/main` and upstream `master` were fetched as read-only remotes, with no tags.
2. **Commits.** Renku-only commits are `haiku/master..renku/main`: 1,765 non-merge commits.
   - `git cherry` found 352 that are patch-identical to upstream commits. Rule 5 says those are taken from
     upstream.
   - 160 are already in Renga.
3. **Units.** Commits were grouped into 925 units, one per merged PR or direct commit. They were split into
   seven areas.
4. **Area review.** Each area was compared with Renga and upstream at the function level. The units were
   dry-run applied to `origin/ce/main` and upstream on scratch indexes. Licences and protected paths were
   checked.
5. **Architect checks.** The architect checked the security findings below and the highest-ranked claims
   in Renga's code. Rows not marked "verified" are the area reviews' findings, to be confirmed when ported.
   Nothing was built or run for this scan.

| Area | File | Units | Take | Port | Upstream | Option | Have | Skip |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Kernel core, libroot, runtime_loader, boot | [kernel.md](renku-imports/kernel.md) | 109 | 12 | 19 | 25 | 5 | 5 | 43 (31 non-x86) |
| Kernel add-ons and drivers, older half | [drivers-a.md](renku-imports/drivers-a.md) | 130 | 73 | 11 | 11 | 4 | 13 | 18 |
| Kernel add-ons and drivers, newer half | [drivers-b.md](renku-imports/drivers-b.md) | 130 | 45 | 34 | 27 | 11 | 4 | 5 (+2 deferred) |
| Network, Wi-Fi, Bluetooth, compat layers | [network.md](renku-imports/network.md) | 115 | 47 | 38 | 16 | 8 | 4 | 6 |
| Media Kit, audio, video | [media.md](renku-imports/media.md) | 130 | 36 | 50 | 1 | 2 | 24 | 17 |
| app_server, accelerants, Interface Kit, input | [graphics-ui.md](renku-imports/graphics-ui.md) | 105 | 36 | 30 | 16 | 37 | 5 | 10 |
| Apps, kits, build, tests, docs; already-upstream units | [apps-build-tests.md](renku-imports/apps-build-tests.md) | 190 + 16 | 54 | 19 | 25 | 4 | 17 | 71 (43 out of scope) |

The counts come from the area files, one per row and by each row's first decision. Mixed rows in
graphics-ui are counted under each of their decisions.

## Finding 1: Renga lacks upstream's fixes since 2026-11-08

Upstream Haiku has 471 non-merge commits after Renga's base, and Renga has never merged upstream. Many of
Renku's audit findings were fixed upstream in early December: 27 app_server commits dated 2026-12-02 to
12, TCP/IP sizing checks, and kernel signal and VM fixes. In those rows the decision is `upstream`, plus a
small port of what Renku adds on top.

Taking Renku's versions instead would conflict with upstream at every sync. The plan is therefore:
- the security fixes below now;
- a full upstream merge as the first piece of batch 19 (relay Q-14).

## Finding 2: security fixes to take now (verified in Renga's code)

| Fix | Source | Renga today (`origin/ce/main`) |
| --- | --- | --- |
| A user stack pointer or signal stack can point into the kernel, so the kernel writes a signal frame there | upstream `cc201c7295`, `dffa397b10` | Missing |
| A non-canonical or kernel `user_gs_base` causes a `#GP` in the kernel | upstream `118a0878cd`, `5fe869c351` | Missing |
| Debugger permission checks ignore SUID/SGID | upstream `405b14174e` | Missing |
| `/dev/acpi/call`: any user can open it, and the caller's argument pointers go straight to ACPICA | Renku #585 | `bus_managers/acpi/Call.cpp`: `acpi_call_open` checks nothing; `acpi_call_control` passes `params.args` unchecked |
| A file name injects a shell command through Expander's placeholders | Renku #1192 `399337a774` | `ExpanderThread::ReplacePlaceHolders` still replaces in several passes, with `%s` last |
| TCP SACK option length; IPv4, IPv6 and TCP header and buffer sizing | upstream `1a24ddffa6`, `649025b545` | Missing |
| TCP receive-buffer divide by zero; window shift not capped | Renku #912, #931 (the parts upstream does not cover) | Area review: `TCPEndpoint.cpp:_UpdateReceiveBuffer`, `tcp.cpp:process_options` |
| app_server: view tokens of other teams are accepted; client bitmap and picture sizes are unchecked | upstream's 2026-12 series (`fc2bb90afe`, `aa1a2e466a`, ...), Renku `bfc5f326ca` (GHSA-f2rm-2xcr-gm9f) and #916 | Missing |

These go to one `fix/` branch: cherry-picked with `-x` from upstream, or ported with the Renku commit named.
Each fix gets a regression test, shown failing on the old code where practical. The app_server part is also
tested against Renga's unattended app_server restart.

## Batch 19 plan (M-9's groups, low risk first)

The ranked lists, with their evidence, are at the end of each area file. Leading items:

- **(a) Bug fixes in shared code.**
  - Kernel: the `thread_suspend` prepare/block race (upstream `71c5a4464f`), `send_signal_to_thread`
    unsuspend (`2de4519e49`), the `unlock_memory_etc` wiring race (`0dcba6ca56` plus Renku's
    `mlock_race_test`), slab depot wait on free (`7be82c7b76`), malloc pool scaling (Renku #1034).
  - Storage and buses: NVMe stall recovery (#1020), the SK hynix PC300 APST quirk (#956), the ACPI EC queue
    (#987), the SMBIOS table leak (#1116), lost virtio completions (#432), the virtio_pci address above
    4 GB (#723).
  - Network: the mbuf tag leak on every received frame (upstream `bb992ef3e1`), `socket_aborted` races
    (#153, #498).
  - AF_UNIX: a blocking stream send returns after about 64 KiB, in Renga's own `UnixFifo::_Write` (#1080,
    a port).
- **(b) USB and audio.**
  - USB: EHCI isochronous fixes (#40, #41, #1258), the isochronous transfer leak (#1298), high-bandwidth
    isochronous on EHCI and xHCI (#986, #534), xHCI STALL recovery (#84), controller removal (#1043),
    usb_disk retry (#479).
  - Audio and MIDI: the usb_audio ioctl checks (#682, #258; Renga's checks are only partial), the
    `multi.c` stack leak (#654), the hda input selector (#386), media_server notifications sent under its
    lock (#600), the use-after-free in Renga's own `DefaultManager::SaveState` (#551).
- **(c) app_server and input_server hardening.** Whatever upstream's series leaves uncovered:
  `Painter::_IterateShapeData` (#916), `ServerBitmap::HasValidSize` and the area-owner check in
  `BitmapManager::CloneFromClient` (#891, #948), counts in `ServerWindow` messages (#953), and the
  input_server lock leak (#871).
- **(d) New capability, each an option with a switch.**
  - mwx(4) beside mt7921e. It needs a binding policy first, because all four of its IDs are mt7921e's
    (network.md).
  - Bluetooth HID with stored bonds. Unfinished in Renku: there is no HID host in bluetooth_server.
  - Bay Trail and eMMC/SDIO, the Intel Bluetooth firmware, and the translators' bounds checks (#896).
- **Tests.** About 15 Renku POSIX tests to port into `3rdparty/ce/tests/posix_compat` (madvise, mlock
  races, fork, tty, UDP), and a crafted-file translators suite.

## Decisions for the architect (from the area files)

1. **Kernel.**
   - `resize_area` refusing to shrink a cache another team maps (#427).
   - A 32-bit EFI loader for the x86_64 kernel (#182, #245, #489).
   - Native `restrict_syscalls` (#186), or extend Renguin's seccomp to native teams.
   - Native debug registers in signal-frame spare bytes (#629, #631).
   - `exec` from any thread (#691; Renguin refuses this on purpose).
   - The `MALLOC_OPTIONS` parser (#1034).
   - `get_priority` and the non-packaged driver override (#985).
2. **ABI (add-only rule).** Public additions upstream has not adopted:
   - `BSolver` pure virtual (#485), `BTextView` overload (#951), #289, #271, #361, #357, #69: recommend
     skip;
   - B_TRANSPARENT_WINDOW, `is_composited_desktop()`, `DecorStyle.h`, `B_CONTROL_LOOK_UPDATED`,
     `BInputServerMethod::SetIcon`, BMarkdownView, BTextControl masking: add-only, to judge with their
     features.
   - Upstream `1143c74b2d` renames a private BLooper method (a symbol removal).
3. **Renku's in-server compositor and effects** (about 30 units, about 8k lines, protected) as an option.
   Its window previews must respect Renga's CapturePrivacy.
4. **Media.**
   - Renku's usb_audio, its multi-output mixer and its multi_audio model are a different design: port fixes
     only.
   - Never take #941 whole: it would remove Renga's HDMI/DP audio.
   - Separately decide: the hda mixer control id change, the USB audio buffer-length opcode, Renku's USB
     isochronous stream API.
5. **Network.**
   - TLS 1.2 as the minimum for every BSecureSocket user (#880).
   - Socket copy constructors: a port, or upstream `6e8d1d0fc8` (a `headers/os/net` change).
   - The iwm/iwx roaming change (#597).
   - New firmware packages: QCA6174, rtw88, bcm43xx, Intel ibt.
   - One Apache-2.0 file in broadcom43xxn.
6. **Package guard.** #241, #242, #485 and #354 are merged by hand into RengaBoundary as one project.
   #1100 (a cascade that uninstalls `haiku`) is a port now.
7. **Architectures.** arm64, riscv64 and x86-32 units are skipped (tier D). Confirm, or plan a batch for them.
8. **Never take:** #231 (double close), #302, #941 whole, the brk() removal (upstream #1089) before
   checking Renguin, or Renku's firmware mirror as a download source.

## GPU (batch 20, relay M-9)

At `25d5ad3271`, `renku/main` has only a radeon-specific GFX8 render node: `radeon_gpu.h`,
`render_node.cpp`, `gfx8/`, MIT plus AMD's MIT headers, about 15k lines (#739, #741-#749).

That revision has no vendor-neutral GPU interface, no RADV or Zink on it, and no `VK_RENKU_surface`. Those
must live in another Renku repository, which is still to be found and read, licence first, before
[gpu-stack.md](gpu-stack.md) decision 2. Details: graphics-ui.md, section 4.

## Other projects (design references, nothing imported)

| Project | Licence | Verdict | Use |
| --- | --- | --- | --- |
| VitruvianOS (github.com/VitruvianOS): Haiku's userland on the Linux kernel, with Linux modules for node monitoring and messaging and an app_server backend on Linux KMS/DRM | GPL-2.0 (its own code) | Nothing to import (relay M-33, 2026-12-18): it goes the opposite way from Renga, its own code cannot enter the MIT app_server (M-6), and its Haiku code is what Renga already has | Reference only for F-26's DRM bridge: how app_server maps onto KMS (modesetting, page flips, cursor planes, hot-plug). Renga writes its own code |

## Rescan

The next scan starts from `25d5ad3271`:

```
git fetch renku
git log --first-parent 25d5ad3271..renku/main
```

Units are grouped and compared the same way.
