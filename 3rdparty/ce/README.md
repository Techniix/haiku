# Renga: test harness and fork tooling

Renga is an operating system based on Haiku®, an open source operating
system. It is not the official Haiku distribution, which is available at
https://www.haiku-os.org. Haiku® and the HAIKU logo® are registered
trademarks of Haiku, Inc. and are developed by the Haiku Project; Renga uses
neither its name nor its logo for itself.

This directory holds tooling specific to the Renga fork.
Upstream's `3rdparty/Jamfile` picks it up only when the build is run with
`HAIKU_INCLUDE_3RDPARTY=1`, so ordinary builds are unaffected. No upstream
build file had to change for any of it.

## Layout

| Path | Purpose |
| --- | --- |
| `harness/ce-test.py` | Host-side harness: build, boot in QEMU, collect and judge results |
| `harness/selftest.py` | Tests the harness's own analysis with known-good and known-bad input |
| `harness/guest/runner.sh`, `harness/guest/ce-harness` | In-guest runner and the launch_daemon job that starts it (harness images only) |
| `tests/<suite>/` | In-guest test programs, one directory per suite |

## Running

From the root of the Haiku tree, after `configure` has created
`generated.x86_64`:

```sh
3rdparty/ce/harness/ce-test.py --compile-only   # seconds: compile test targets
3rdparty/ce/harness/ce-test.py                  # build image, boot, report
3rdparty/ce/harness/ce-test.py --no-build       # boot the last image again
3rdparty/ce/harness/ce-test.py --verbose        # drivers built with TRACE() on
3rdparty/ce/harness/ce-test.py --screenshots 2,4,8   # save the screen then
3rdparty/ce/harness/ce-test.py --stall 45       # quicker hang detection
3rdparty/ce/harness/ce-test.py --smp 4          # several CPUs
3rdparty/ce/harness/ce-test.py --firmware uefi  # OVMF, anyboot image
3rdparty/ce/harness/ce-test.py --media cdrom    # anyboot as a CD (El Torito)
3rdparty/ce/harness/ce-test.py --firmware uefi --two-installs   # pick the right disk
3rdparty/ce/harness/ce-test.py --boot-menu-timeout 2   # boot menu countdown
3rdparty/ce/harness/ce-test.py --other-systems  # boot other systems from the menu
3rdparty/ce/harness/ce-test.py --installer-upgrade  # upgrade an old install in place
3rdparty/ce/harness/ce-test.py --restore-points --only bootstate_test,restore_point_test
3rdparty/ce/harness/ce-test.py --loader-writes  # boot loader writes stay in the state file
3rdparty/ce/harness/ce-test.py --displays 2 --only displays_multi_test  # several screens
3rdparty/ce/harness/ce-test.py --profile renga-raw --mesa-upgrade --only mesa_upgrade  # network
3rdparty/ce/harness/ce-test.py --profile renga-raw --package-integrity --only package_integrity  # network
3rdparty/ce/harness/ce-test.py --usb-controller ohci    # USB tablet on OHCI
3rdparty/ce/harness/ce-test.py --pointer-devices virtio # only the virtio tablet
3rdparty/ce/harness/ce-test.py --only epoll,signalfd  # quick, PARTIAL run
3rdparty/ce/harness/ce-test.py --list-tests     # test programs in the image
3rdparty/ce/harness/selftest.py                 # check the harness itself
```

`--only <tests>` is for quick checks while developing. It boots a copy of
the image, changed with `bfs_shell` to carry a selection file
(`system/non-packaged/data/ce-harness/only`); the guest runner then runs only
the named test programs. Names are those `--list-tests` prints, with or
without `_test`. The QEMU machine, its devices and the image's other files
stay exactly as in a full run, so a test behaves the same either way. Host
checks of programs that did not run (the audio recording of `vsnd_test`, the
scratch disks of `vblk_test` and `nvme_test`, the pointer devices of
`pointer_test`) are skipped. The verdict reads **PARTIAL** and the exit
status is 2 when the selection passed (1 when it failed), never 0: a partial
run does not count. Before a commit, the full runs are still required
(default, `--smp 2`, `--firmware uefi`).

Every run, full or partial, checks `harness.tests_ran`: every program that
should have run (all of them, or the selection) printed its start and exit.
A program missing from the image, or one that never returns, fails it
instead of only showing as fewer checks. The **Timing** section of
`summary.md` lists the seconds from QEMU start to the runner, the runner's
total, and each program's run time and exit status, slowest first, taken
from `serial.timed.log`.

`--firmware uefi` and `--media cdrom` switch the image to `minimum-anyboot`
(only anyboot images have an EFI system partition and a CD boot catalog);
`--profile` overrides that. The four combinations cover every way a release
image boots: BIOS from disk or USB (MBR), BIOS from CD (the El Torito floppy
image), and UEFI from either. UEFI runs use a fresh copy of the OVMF variable
store each time.

`--two-installs` (UEFI, hard disk only) checks that the EFI boot loader boots
the install on the disk the firmware started it from. The harness attaches a
second copy of the image in front of the test image, first on the bus and
first in the boot order. The copy, the decoy, has its BFS volume renamed to
"Decoy", and its EFI system partition entry and El Torito boot record
removed, like an install made for BIOS booting: OVMF cannot start it, goes
on to the test image, but still lists the decoy's disk first. The check
`boot.two_installs` passes if the guest's `/boot` is the test image's volume.
A loader that takes the first disk in firmware order boots "Decoy" instead.
Works with `--disk-bus virtio` too.

`--boot-menu-timeout <seconds>` boots a copy of the image whose kernel
settings file (`home/config/settings/kernel/drivers/kernel`, written with the
build's `bfs_shell`) sets `boot_menu_timeout`. The boot loader then shows its
menu, counts down and continues booting on its own. The boot loader logs the
countdown ("boot menu: ..." lines) on the serial console; the `boot.menu`
check wants the configured start, one line per second and the timeout, after
about the configured time. Every other run checks that no boot menu appears.
Works with either firmware.

`--boot-menu-script driver_safe_mode` (with `--boot-menu-timeout`) presses
keys at the menu instead: `s` (safe mode options), `d` ("Default drivers"),
Escape, `b`. `boot.menu` then wants the loader's "boot menu: safe mode option
driver_default_drivers" line, and `driver_choice_test` runs only its
`safe_mode_*` checks:

    3rdparty/ce/harness/ce-test.py --only driver_choice_test --profile renga-raw \
        --boot-menu-timeout 3 --boot-menu-script driver_safe_mode

Every run attaches two absolute pointing devices next to QEMU's PS/2 mouse
for the `pointer` suite: a USB tablet (`usb-tablet`, on a `qemu-xhci`
controller unless `--usb-controller ehci|uhci|ohci` picks another) and a
virtio tablet (`virtio-tablet-pci`). `--pointer-devices usb`, `virtio` or
`none` attaches fewer. The USB tablet was also checked on `ehci`, `uhci`
and `ohci`. For each attached device, `host.pointer_<device>_tested`
fails if the guest did not test it, and `host.pointer_requests` fails if QEMU
did not carry out a pointer request.

Every run also checks the branding: `branding.boot_loader` wants "Welcome to
the Renga boot loader!" on the serial console, and for anyboot images
`branding.iso_volume_id` reads the ISO 9660 volume ID with `xorriso
-pvd_info` on the host and wants `renga-<version>-<arch>`.

### Other operating systems in the boot menu

`--other-systems` (BIOS or `--firmware uefi`, hard disk only) tests the
boot menu's other systems (roadmap F-22). The harness builds test media in
the results directory (with `nasm` and mtools) and attaches them:

- a second disk (BIOS drive 0x81) with an MBR whose boot code is a test
  record, an EFI system partition holding `\EFI\Microsoft\Boot\bootmgfw.efi`,
  `bootmgr.efi`, `\EFI\ubuntu\shimx64.efi`, `grubx64.efi`, `mmx64.efi` and
  `\EFI\BOOT\BOOTX64.EFI`, an active partition whose boot record looks like
  Windows' (NTFS OEM name, "BOOTMGR") and an inactive one with the same
  record (a data volume);
- a USB drive (throttled) with `\EFI\BOOT\BOOTX64.EFI` and an empty CD
  drive; on UEFI a slow, empty second USB drive (QEMU's `null-co` with a
  400 ms delay per read), on BIOS a bootable floppy in A: and a floppy
  drive B: without a disk. (A delayed floppy B: was tried first: keys sent
  while it was being read never reached the menu. QEMU's floppy controller
  reads synchronously; the cause was not pinned down further, and real
  hardware is untested.)

The `.efi` files are `harness/otheros/efi_test_app.asm`, a 8 KiB PE32+
application that writes `CE-OTHEROS started <marker>` to the serial port,
says whether its Loaded Image protocol has a device handle, and returns.
The boot records are `harness/otheros/boot_record.asm`: they write
`CE-OTHEROS started <marker> dl=<DL> lba=<start of the DS:SI entry>` and
boot BIOS drive 0x80 (Renga's disk) again, so one QEMU session sees several
boot loader starts.

The image's kernel settings get `boot_menu_timeout 3` (and on UEFI
`boot_menu_default "Windows Boot Manager"`). A `BootMenuDriver` thread
plays the user: it reads the menu's "boot menu:" serial lines and presses
keys through the monitor (UEFI: let the countdown start Windows Boot
Manager, then arrow keys while drivers are still being connected, the
shortcuts of Ubuntu and the USB drive, then `b`; BIOS: the shortcuts of the
Windows partition, the other disk's MBR and the floppy in three successive
boot loader starts, an arrow key while the empty floppy drive B: is read,
and the fourth start continues booting). Checks (`other_systems.*`,
`other_media.*`): the right entries and names (shim over GRUB, no MOK
manager, no fallback copy, no inactive NTFS volume, no EFI system partition
on BIOS), the default started by the countdown, the started loader got its
device handle, the menu came back after a loader returned, the boot records
got DL and DS:SI, the removable media were found in the background and
started, the empty CD drive answered within 3 s, every key was answered
within 1.5 s and no search step took over a second, and Renga booted
afterwards. They replace `boot.menu` in such a run.

### Restore points and automatic recovery

`--restore-points` (hard disk, BIOS or UEFI) tests boot loader batch A:
boot counting, restore points and the recovery menu. A copy of the test
image is booted five times with its writes kept (no `-snapshot`), with
`restore_point_test` enabled by a flag file
(`data/ce-harness/restore-points`); pass `--only
bootstate_test,restore_point_test`:

1. `update`: the start is confirmed; the test drops a small package into
   `/boot/system/packages`, and package_daemon's restore point (a new
   `state_<date>` directory with its `restore-point` note) becomes the
   boot state's last working state.
2. `stopped1`, `stopped2`: QEMU is stopped as soon as the boot loader
   logs `boot state: start N ... recorded`, like a power cut before the
   desktop.
3. `recovery`: the boot loader opens the menu by itself ("The last 2
   starts did not reach the desktop") and its countdown starts "Start the
   last working system (Before the update of ...)"; the test checks that
   the package is not active and sets `bootstate next menu`.
4. `picked`: the one-shot choice shows the menu without a countdown; the
   harness picks the restore point marked "last working" under "System
   restore points".

In the `update` boot the test also installs a Renga-marked test package
and replaces it with a foreign one (`pkgman --allow-non-renga`, M-4 PR 4),
so the menus list a restore point "Before replacing Renga packages, ...".

Host checks `restore_points.*` read each boot's `boot state:` and `boot
menu:` lines: the counts (1, 1, 2 unconfirmed), alternating slots, the
recovery menu and its choice, the plain-date labels (including
`restore_points.listed_renga_replacement`), and the pick.
`bootstate_test` (every run; M-4 PR 5 also `list_home`, `remove_state`
and `remove_refused` for `bootstate list --home` and `bootstate remove`)
covers the file format, torn writes and the
labels, and that the boot loader counted and `bootstate boot` confirmed the
start of the run itself.

### Several screens

`--gpu virtio` replaces the VGA card with a virtio-gpu card with one
output of 1024x768, whose accelerant has `GpuPresent` version 2: GPU
surfaces can be scanned out (`gpu_surface_test`).

`--displays N` (N > 1) replaces the VGA card with a virtio-gpu card with N
outputs of 1024x768 (`virtio-gpu-pci,max_outputs=N`). The image gets
`all_outputs true` in the virtio_gpu driver settings, since QEMU enables
only the first output without a window. The guest can ask for a picture
of one output with `CE-HOST screenshot_head <name> <head>`.
`displays_multi_test` checks app_server's desktop across the outputs
(`MultiHead.h` version 2), Deskbar on the primary output, a window on the
second output, Zoom and CenterOnScreen per output, and the Displays page's
mirroring, primary and placement. The host checks the window's colour on
head 1 only and the two mirrored heads. With one output the test checks
the single-screen path.

### Boot loader write safety

`--loader-writes` (BIOS or UEFI; batch 6) checks that the boot loader
writes nothing but the boot state file's own blocks. Each case boots its
own copy of the minimum anyboot image with a 16 MiB "other system"
partition (MBR type 0x07, a fixed pattern) appended to the same disk, and
QEMU is stopped as soon as the loader logs `boot state: start N ...
recorded`, `start not recorded` or `cannot write`, before the kernel
touches the disk. The host finds the file's inode and blocks in the image
itself (inode scan, parent "boot", 8 KiB) and compares the disk with its
copy from before the boot byte for byte. The loader logs every device
write (`loader write: ... offset N size M`, whole-disk offsets).

| Case | Disk | Expected |
| --- | --- | --- |
| `lw-disk`, `lw-usb` | hard disk, USB stick | one 4 KiB write, inside the file |
| `lw-virtio` | virtio-blk disk | one 4 KiB write, inside the file (under UEFI the loader crashed here while `FlushBlocks` lacked `EFIAPI`) |
| `lw-cdrom` | CD | nothing written (CD boot or read-only medium) |
| `lw-off` | `boot_state false` | nothing written (Boot menu preferences switch) |
| `lw-free-run` | file's run moved to free blocks | refused by the bitmap check |
| `lw-superblock-run` | file's run moved to block 0 | refused (not our data, or the file system's own area) |
| `lw-foreign-data` | slot 1 holds other data | refused, the file is left alone |

Checks per case: `stopped_in_loader`, `no_firmware_exception`, `nothing_outside_file`,
`foreign_unchanged`, `logged_writes_inside_file`, and `written_and_counted`
or `nothing_written` (with the loader's reason logged).
`--loader-writes-cases lw-disk,...` runs some of them. With the batch 5
loader, `lw-free-run` and `lw-superblock-run` fail: it wrote into free
blocks and over the BFS super block.

### Installing over an existing installation

`--installer-upgrade` (BIOS, hard disk) tests the Installer's in-place
modes (roadmap F-23). The image is built at 1200 MB
(`-sHAIKU_IMAGE_SIZE`), so that an upgrade that keeps the old system fits.
Two copies of it, the volumes renamed "OldHaiku" and "OldHaiku2", are
made to look like an older stock Haiku installation with the build's
`bfs_shell` and host `package` tool: the system package re-packed as
`haiku-r1~beta5_hrev57937-1-x86_64.hpkg` (cached in
`generated.x86_64/ce-installer-cache`), a user-installed package
`ce_userapp-1.0-1-any.hpkg` (`data/ce_userapp/README`), an
`activated-packages` file and an older state `state_2025-01-01_12:00:00`
without the user package. They are attached as IDE disks (written, not
snapshots), and the run boots three times:

1. The test image: `installer_test` adds user files with attributes and
   settings to both (and a line of its own to a settings file the source
   has too), checks `Installer --list-targets`, runs `Installer
   --unattended --target OldHaiku --mode upgrade` and checks the result on
   disk, then prepares OldHaiku for the next boots (a phase file, the
   harness's selection file, and a 5 s boot menu). On OldHaiku2 it runs `--mode replace`, then
   `--mode erase` without and with a wrong `--confirm-erase` (both must be
   refused, nothing changed) and with the right one.
2. OldHaiku itself (`upgraded/`): Renga's system package is the one in use
   (packagefs' `SYS:PACKAGE` attribute of `libroot.so`), the user package
   is active, files, attributes and settings are there. Since batch 17
   OldHaiku also has a Renga repository config next to its Haiku one, and
   the source carries the repository migration's marker
   (`system/settings/renga/haiku-repository-migrated`): the Installer must
   not copy it, so the upgraded system's boot job removes Haiku's config
   (`installer.upgraded_repository_migration`).
3. OldHaiku again (`oldstate/`; phase A set `boot_menu_timeout 5` in it,
   and the harness changed its phase file): a `BootMenuDriver` script chooses "Select boot
   volume/state", the volume, the state below "Latest state", Escape,
   `b`; the old system package must be the one in use.

The second and third boot write into their own subdirectories; their
serial logs are appended to `serial.log`, so their `installer.*` checks
count like the others. Host checks: `installer.setup`,
`installer.boot_upgraded`, `installer.boot_oldstate` (each ran to the
end) and `installer.old_state_chosen` (the boot loader logged a package
state other than "Latest state" as chosen). In any other run
`installer_test` finds no OldHaiku volumes and reports nothing.

### The Installer's Destination layouts

`installer_destination_test` (every run, roadmap F-23) checks the
Destination layouts planned for the Installer's wizard, on the shared
disk engine, through the command line (the only caller so far),
`Installer --plan-disk <disk> --layout erase|free [--name] [--apply]`. Its
disks are image files (three of 4 GiB, one of 1 GiB, attached as file
disks) on the harness's spare disk: `SPARE_DISK`, a sparse 16 GiB file
attached as one more virtio disk after the scratch disks, with a marker in
its first block. It is attached only to the test image's own boot of a
full run or of one that selects `installer_destination_test`, never in
`--two-installs`, `--other-systems`, `--installer-upgrade`,
`--restore-points` or `--loader-writes` boots, and removed after the boot
(also on an error or Ctrl-C). Where the results directory's file system
makes no sparse files, it is not attached and `host.spare_disk` fails.
The test formats it as BFS "CESpare" only when the marker is there, and
reports `attach` as failed when there is no spare disk. The boot volume
has no room for such images, and ramfs commits memory for a file's whole
size. No real disk is written. Checks: `attach`, `erase_preview` (nothing
written), `erase_apply` (GPT, FAT32 "EFI" of type "EFI system data",
256 MiB, and BFS "Renga", or "Renga 2" when the boot volume is "Renga"), `erase_backup` (a table and a journal ending "complete" in
`~/config/settings/Renga/disk-backups`, removed again afterwards),
`refuses_boot_disk` (a preview only, so no write path to the boot disk
is ever taken), `refuses_small`, `refuses_taken_name`, `refuses_free_without_table`,
`free_after_partitions` (a deleted first partition leaves a hole, the new
volume goes behind the kept partition), `free_space_at_start` (the
largest free space starts at block 34 of the table; the new volume goes
there) and `install` (`Installer --unattended --target <name>` onto the
new volume: packages, first boot flag, log, home).

Each run writes to `generated.x86_64/ce-test-results/<timestamp>/`, and
`ce-test-results/latest` always points to the newest run:

| File | Contents |
| --- | --- |
| `summary.md` | Verdict, every check, audio segments, kernel problems, driver log |
| `results.json` | The same data, for scripts |
| `serial.log` | Full serial console of the guest (kernel log + test output) |
| `serial.timed.log` | The same, each line prefixed with host seconds since boot |
| `qemu.log`, `qemu.stderr.log` | QEMU diagnostics, including guest errors its device models detect |
| `build.log` | Full build output |
| `audio.wav` | What the guest played on the first virtio sound card |
| `sdl-out.raw` | What it played on the second one (raw s16le, stereo, 48 kHz) |

The exit status is 0 only for a full run in which the build succeeded, the guest ran to the end
without a kernel crash, and every check passed.

## How a run works

1. `jam` compiles the test targets first, for fast feedback, then builds the
   image (`@minimum-raw` by default) with `CE_HARNESS=1`. That variable makes
   `3rdparty/ce` add the test programs and the runner to the image.
   With `--firmware uefi` the harness then reads the image's EFI system
   partition and stops at once with `harness.esp_loader` if
   `EFI/BOOT/BOOTX64.EFI` is missing, empty or not a PE image (OVMF would
   otherwise wait out the boot timeout).
2. QEMU boots the image headless with a snapshot disk, the serial console on
   a pipe, and two virtio sound cards: one records into `audio.wav` (QEMU's
   `wav` backend, which has no input), the other runs on QEMU's SDL
   backend with SDL's `disk` driver, which writes its output to
   `sdl-out.raw` and reads its capture input from a file the harness keeps
   filled with a test tone (see "Audio capture" below).
3. Once the boot volumes are mounted, a system launch_daemon job starts the
   runner (no desktop session needed). It
   writes all output to `/dev/dprintf`, which goes to the serial console, and
   powers the guest off when done.
4. If the kernel drops into its debugger, the harness asks for a backtrace
   and the thread list, then stops the VM and puts that output in the report.
5. The harness parses `CE-TEST <name> PASS|FAIL <detail>` lines, analyzes the
   recorded audio, and writes the report. Recordings are mapped, not loaded
   (an hour of renga-raw audio is about 850 MB); `harness.peak_rss` fails if
   ce-test.py itself goes over 2 GB.

Restart-safe runs (batch 13): the runner kills a test program still running
after 1200 s (`--suite-timeout`) and reports `harness.watchdog.<program>`;
the host keeps `run.json`, `progress.json` (finished programs per boot) and
`boot.json` in the results directory. `ce-test.py --resume <dir>` continues a
killed run: the interrupted boot moves to `<dir>/part-<n>/`, the same image
boots with only the unfinished programs, and the parts are analysed together
(a run killed after the guest finished is only analysed again). `ce-gates.sh`
does this by itself after a restart (`<state>/<config>.running`).

## Debugging aids

- **Independent checks.** Besides the tests' own results, a run fails if a
  watched driver printed an error (its `ERROR()` lines), if QEMU's device
  models logged a guest error for the device under test (e.g. a malformed
  virtio request), or if the kernel panicked.
- **`--verbose`** compiles the drivers listed in `TRACE_SOURCES` with their
  `TRACE()` output enabled (`jam -sCE_TRACE=1`; the drivers' Jamfiles define
  the trace macro then). The next normal run rebuilds them without it.
- **`serial.timed.log`** shows when each line arrived, for timing problems,
  without any change to the guest.
- **Kernel debugger.** When the guest drops into KDL (a panic), the harness
  runs a debugger session: `bt`, `threads`, `mutex <address>` for every
  mutex a thread waits on (it names the holder), `bt` for every waiting,
  running or ready thread and every mutex holder, and `running`. The whole
  session is saved as `kdl.log`; `summary.md` shows its start.
- **Hangs.** With no serial output for `--stall` seconds (default 90) from
  the boot loader's welcome line on, the harness presses Alt+SysRq+D through the QEMU monitor socket, Haiku's
  emergency key for the kernel debugger, and runs the same session, so a
  deadlock comes with every backtrace and lock holder. The run is reported
  as `stall-kernel-debugger` (or `stall` if KDL does not answer, which means
  interrupts are off). Silence before the welcome line is the firmware
  phase; on BIOS it includes the loader's output before the welcome line,
  so a hang there is caught at 180 s. OVMF under KVM on some hosts spins
  while loading the loader until an input event arrives (believed to be
  the host's nested KVM: QEMU-only, not a Renga bug), so after
  `--firmware-nudge` seconds (default 20) of silence the harness presses
  Shift once (`firmware_nudge`) and keeps waiting, up to `--firmware-stall` (default 600 s with UEFI, 180 s
  with BIOS). Then QEMU is stopped without Alt+SysRq+D, the boot is
  reported as `firmware-stall` and `harness.firmware_stall` fails.
  `summary.md` names the phase that stalled.
- **Host load.** QEMU without KVM runs the guest at the host's mercy. The
  harness samples the host's one-minute load average every 10 s while the
  guest runs and `summary.md` shows the highest and the mean next to the
  host's CPU count, marked when the host was busier than the guest needs
  (another build or QEMU). The timing checks of the Media Kit tests
  (`media.click_free_volume`, `media_latency.*`) fail first on a busy host;
  the line tells such a run from a regression.
- **Screenshots.** `--screenshots` saves `screen-<t>s.png` at the given
  seconds after QEMU starts, through the monitor's `screendump`: the boot
  splash, or any UI a test brings up.

## Writing a test suite

A suite is a program in `tests/<suite>/` that prints one line per check:

    CE-SUITE <suite> START
    CE-TEST <suite>.<check> PASS|FAIL <short detail>
    CE-METRIC <suite>.<name> <value> [<unit>]
    CE-SUITE <suite> DONE failures=<n>

`CE-METRIC` lines (batch 21) are measured numbers, not checks: they never
pass or fail a run, `results.json` keeps them under `metrics` and
`summary.md` lists them. `tools/renga/renga-perf-compare` compares two sets
of runs (see `docs/design/desktop-perf-gate.md`).

Add it to `tests/Jamfile` and install it from its own Jamfile under
`if $(CE_HARNESS)`; `harness/guest/runner.sh` runs every program installed
in `ce-tests`. Checks that
need host-side evidence, like the audio analysis, go in `ce-test.py`. Each
should get a known-bad case in `selftest.py`, so a broken check can't pass
silently.

## Renga images

`jam -q @renga-raw` (or `@renga-anyboot`, `@renga-vmware`) builds a full
Renga desktop image: the regular image plus the volume label "Renga", the
Techniix package repository and `HAIKU_RENGA_EXTRA_PACKAGES`. The profiles
are defined in `build/RengaBuildProfiles`; Jamrules includes that file. To
test one:

```sh
3rdparty/ce/harness/ce-test.py --profile renga-raw
```

The harness then also checks the volume name and the repositories, and
that Techniix has a better (lower) priority than HaikuPorts
(`image.repository_priority`, from `pkgman list-repos`).

### Repository priorities

When Techniix and HaikuPorts both offer a package with the same name, the
Techniix one is installed, even if HaikuPorts has a newer version. The
package solver prefers the repository with the lower configured priority
(libsolv gets `-1 - priority`; a better repository beats a higher version).
`0` means "unset", so Techniix (priority 1, from its `repo.info`) cannot go
lower; instead Renga images configure HaikuPorts with priority 2
(`HAIKU_RENGA_HAIKUPORTS_PRIORITY`). Haiku itself stays at 1. The Renga
config is generated by `3rdparty/ce/Jamfile` from a copy of HaikuPorts'
repository info into `objects/.../packaging/repositories/renga/`; the
minimum images keep upstream's.

Upstream's package kit read the priority only from a repository's cache
(the server's own `repo.info`), so a configured priority was shown by
`pkgman list-repos` but ignored when installing.
`BPackageManager::_AddRemoteRepository` now uses the configured priority
when it is set; this is what pkgman and HaikuDepot use. The
`pkg_priority` suite tests it in every run.

The `repo.info` of github.com/Techniix/haiku-packages itself still says
priority 1, the same as HaikuPorts' server. That only matters for someone
who adds the repository by hand with `pkgman add-repo` on another system:
the config then gets 1 and ties with HaikuPorts (higher version wins).

## Branding

Haiku, Inc.'s distribution guidelines reserve the name "Haiku" and the HAIKU
logo for the official distribution, so every build that is not
`HAIKU_DISTRO_COMPATIBILITY=official` shows itself as Renga, whatever the
profile (the harness's minimum images included):

- The display name is one macro, `DISTRO_NAME` in
  `headers/private/shared/distro_name.h` ("Renga", or "Haiku" in official
  builds). The boot loader (welcome line, menu title, help texts),
  AboutSystem (window title, "Renga hrev...", a note in the credits that
  Renga is based on Haiku), the Deskbar menu's "About Renga" and the
  Installer's texts use it.
- AboutSystem and the Installer show the Renga wordmark instead of the HAIKU
  logo: `artwork/renga_logo_*.png`, made from the boot splash logo by
  `artwork/make_app_logos_renga.py`.
- CD and anyboot images get the ISO volume ID
  `$(HAIKU_CD_VOLUME_ID_PREFIX)-<version>-<arch>`, `renga-...` by default
  (`build/jam/BuildSetup`).

Everything software uses to recognise the platform stays Haiku: `uname -s`,
`__HAIKU__`, `B_HAIKU_*`, package and repository names, MIME signatures,
paths, and the revision ("Haiku revision: hrev...", the Haiku sources the
system is built from). A string that names the system is a new catalog key
in Renga builds and shows in English until it is translated; FirstBootPrompt
keeps upstream's translated, name-free texts for that reason, since it is
where the user picks a language.

## Shortcut key: Ctrl

Renga builds (every build that is not `HAIKU_DISTRO_COMPATIBILITY=official`)
use Ctrl as the shortcut key, like Windows and Linux; BeOS and Haiku use
Alt. It is Haiku's own "Windows/Linux mode": the keymap puts
`B_COMMAND_KEY` on the Ctrl keys and `B_CONTROL_KEY` on the Alt keys.
`headers/private/shared/ShortcutKeyStyle.h` recognises and sets the two
styles; Renga's default is `kDefaultShortcutKeyStyle` there.

- **Default keymap.** input_server's built-in keymap (US-International,
  used when `~/config/settings/Key_map` does not exist, and by Keymap
  preferences' "Defaults") gets the Ctrl style, so fresh images and new
  installs start with it. The keymap files in `/boot/system/data/Keymaps`
  are unchanged (Alt style).
- **Keymap preferences** shows "Shortcut key: Ctrl (Windows/Linux) /
  Alt (Haiku)" radio buttons under the keyboard instead of the "Switch
  shortcut keys" button. Picking a keyboard layout from the System list
  keeps the shortcut key in use; maps from the User list keep their own.
  Keymaps that assign the keys some other way (the Mac keymaps) disable the
  buttons. FirstBootPrompt's keymap choice also keeps the shortcut key.
- **Terminal.** With Ctrl as the shortcut key, Ctrl+<key> sends the control
  character (Ctrl+C interrupts, Ctrl+D, Ctrl+R, Ctrl+W, Ctrl+Z reach the
  shell) and Ctrl+Shift+<key> runs Terminal's shortcut (Ctrl+Shift+C copy,
  Ctrl+Shift+V paste, Ctrl+Shift+T new tab, Ctrl+Shift+W close tab,
  Ctrl+Shift+N new window, Ctrl+Shift+Q quit, Ctrl+Shift+F find), like the
  Linux terminals. Ctrl+digits, Ctrl+arrows, Ctrl++/- stay shortcuts.
  Upstream Terminal ran the shortcuts on Ctrl+letter in this mode, so
  Ctrl+C copied and never interrupted. Alt+<letter> still sends the control
  character there (Alt is the Control modifier in this style).
- **Elsewhere** the keys follow from the swap: window switcher Alt+Tab
  (Haiku mode: Ctrl+Tab), workspaces Ctrl+F1...F12 (Alt+F1...), previous
  workspace Ctrl+grave accent, input method Ctrl+Space, Ctrl+Q quits
  applications.
  Unchanged: Ctrl+Alt+Del (Team monitor), Ctrl+Alt+Shift+Esc (safe video
  mode), the kernel debugger's Alt+SysRq (raw scan codes in the keyboard
  driver) and the boot loader's keys.

The `shortcut_keys` suite checks it: the active keymap, the saved
`Key_map`, a system keymap converted the way Keymap preferences does it,
and typing through QEMU: the test prints `CE-HOST sendkey <keys>` and the
harness presses them with the monitor's `sendkey` (only modifier+letter,
digit, ret, tab or esc; never sysrq or delete). Ctrl+V must paste into a
BTextView and Alt+V must not; in Terminal, Ctrl+C must interrupt a `sleep`
(a trap records SIGINT) and Ctrl+Shift+V must paste a line the shell reads.

## Mouse integration in virtual machines

With an absolute pointing device the pointer moves into and out of the VM
window freely, is never captured, and lands exactly on the host pointer.
Renga handles these:

| Hypervisor | Setting |
| --- | --- |
| QEMU | `-device qemu-xhci -device usb-tablet` (or `-usb -device usb-tablet`), or `-device virtio-tablet-pci` |
| VirtualBox | Settings > System > Pointing Device: *USB Tablet*, with a USB controller enabled (Settings > USB); the same driver path as QEMU's USB tablet, but not tested in VirtualBox here |
| VMware | a USB controller and its virtual USB mouse (`mouse.vusb.enable = "TRUE"` in the .vmx), which is absolute unless `mouse.vusb.absDisabled = "TRUE"`; not tested here, its HID descriptor may differ from QEMU's |

Not supported: VMware's vmmouse backdoor (QEMU `-device vmmouse`) and
VirtualBox's PS/2 mouse integration, which needs the guest additions'
VMMDev driver.

The USB tablet goes through `usb_hid`'s `TabletProtocolHandler` and
input_server's `tablet` add-on, the virtio tablet through the
`virtio_input` driver and the `virtio` add-on. Both hand input_server
positions from 0 to 1; input_server spreads them over all W pixels of the
screen (0..1 times W, rounded, the last pixel for 1). Hypervisors send pixel
px as px * 32767 / W, so that lands on px again; scaling to W - 1, as before,
put the pointer one pixel left of the host pointer on the right half of the
screen and one above it on the lower half. The virtio add-on takes the axis
ranges from the device's configuration instead of assuming 0..32767.

The `pointer` suite tests it: for each attached device it prints
`CE-HOST pointer <device> <x> <y>` with the device coordinates QEMU's display
sends for a pixel, and the harness sends them through QMP
(`mouse_set` to make the device the active one, then `input-send-event`).
The pointer (`get_mouse()`) has to land exactly on that pixel, for the
corners, the center and points between, and for device coordinates 0 and
32767. A PS/2 move afterwards (`CE-HOST pointer_rel <dx> <dy>`) has to start
from where the tablet left the pointer. After a switch to 800x600 (BIOS
images; the UEFI framebuffer has one mode) the corners are checked again.
`CE-HOST screenshot <name>` saves `screen-<name>.png`; the suite saves one
per device with the pointer at 12.5 %, 87.5 % of the screen. Without a
desktop the suite prints an INFO line and reports nothing.
`CE-HOST pointer_button <device> down|up` (F-59) presses or releases the
left button on that device (QMP `input-send-event` with a `btn` event,
after `mouse_set`), so tests can start real drags from `MouseDown()`.

## Audio capture

The second sound card's capture input is a file the harness writes,
`capture-in.raw` (removed after the run). SDL's disk driver only takes a
regular file, reads it in real time (it sleeps one 10 ms period per read),
starts again at its beginning each time QEMU opens the input voice (on
every `PCM_PREPARE`), and goes silent for good at its end. So the harness
(`AudioFeeder`) keeps the whole file filled with the current tone, a stereo
sine at whole-Hz frequencies, which repeats seamlessly every second, and
keeps it 30 s longer than QEMU has read (its position comes from
`/proc/<qemu>/fdinfo`). A test chooses the tone with
`CE-HOST audio_in <left Hz> <right Hz> <amplitude>`; the harness rewrites
the file from QEMU's read position on, so the new tone arrives after QEMU's
and SDL's buffering, well under half a second. The default is 700/1300 Hz
at amplitude 12000. `results.json` lists every tone written and how far QEMU
read (`boot.capture_feed`).

## USB driver choice reader

Every run also attaches a second xhci controller (`ccidusb`, PCI slot 1b)
with no devices on it. The driver_choice suite plugs QEMU's `usb-ccid`
smartcard reader (08e6:4433) into its port 1 with `CE-HOST usb_ccid add` and
pulls it out with `CE-HOST usb_ccid remove`. The fixed port keeps the
reader's port path the same across plugs (QEMU hands out free ports
round-robin), so a policy rule `at <port path>` matches it every time. Two
harness-only test drivers want it: `usb_ccidtest` (default, by IDs) and
`usb_ccidtest_alt` (alternative, by interface class).

## USB audio

Every run attaches an xhci controller (`audiousb`) with no devices on it,
and ten QEMU `wav` audio backends, `usbsnd0` to `usbsnd9`
(`USB_AUDIO_DEVICES`: `usb_audio_test` plugs in twice, `media_devnotify_test`
four times, `media_sound_test` once, `media_usb_test` twice). A test plugs a
QEMU `usb-audio` device in with `CE-HOST usb_audio add` and pulls the one
plugged in last out with `CE-HOST usb_audio remove` (the harness uses the
monitor's `device_add` and `device_del`). The n-th device plugged in plays
into `usb-<n>.wav`, since QEMU closes a backend's file when its device goes
and would start it again on the next plug-in. QEMU's `usb-audio` is a USB
Audio Class 1 device: 48 kHz, 16-bit stereo playback, a feature unit with a
master mute and a volume per channel. QEMU maps that volume linearly
from -128 dB to +8 dB onto 0..255 and plays at that / 255, so 0 dB is
240/255 (`qemu_usb_audio_gain()` in `ce-test.py`). It has no capture, no
other rates and no Audio Class 2 mode (checked in QEMU 8.2's
`hw/usb/dev-audio.c`).

The minimum images get the `usb_audio` driver in
`system/non-packaged/add-ons/kernel/drivers` (the Renga images have it in
the system package), so the driver tests run on every boot path.

Audio Class 2 is tested without hardware by `usb_audio_uac2_test`: the
driver's own sources, built into a userland program against a mock USB
stack (`tests/usb_audio/shim/` stands in for the few kernel headers they
include) with one synthetic high-speed UAC2 device (see "Current
suites").

## Media Kit tests

The harness image keeps media_server from starting at boot (the driver tests
need the sound cards to themselves). After every program in `ce-tests/` has
run, the runner starts media_server by hand and runs the programs in
`ce-tests-media/` (Jamfiles install them with `bin ce-tests-media :`). They
need the Media Kit, which only the `renga-*` images have: on the minimum
images the runner says "media tests skipped" and the harness does not
expect them (`installed_tests()` leaves them out for those profiles). So
the Media Kit checks run with `--profile renga-raw`, which is required for
any desktop or Media Kit change anyway. `--only media` works there too.

`media_test` plays two applications (child processes with their own
signatures, A on the left channel, B on the right, each with a tone of its
own per phase), records through the loopback in the guest, and the harness
finds the same phases in `audio.wav` and `sdl-out.raw` (`MEDIA_PHASES` in
`ce-test.py`): per-application volume and mute, a stream moved to the
second card and back, settings remembered after the applications and the
media services restart, and the default output switching to the second
card. `media_audio.route_click_free` checks that moving a stream to and from
the second card left no step between two samples larger than the tone
itself makes. The mixer's gain values follow its bent "dB" scale
(`mixer_gain()`).

QEMU's recording of the second card is not reliable enough to judge by: its
sound sometimes also lands in `audio.wav`, and `sdl-out.raw` sometimes misses
it (relay Q-24). So where the sound went is judged in the guest instead
(A-26). Each card's node counts the buffers it played, and how many of them
were audible on the left and on the right: MultiAudioNode's hidden
read-only parameter `renga:played_buffers`, read by `PlayedBuffers.h`.
Those counts give the checks `media.played_*` and
`sound_settings.played_*`. The harness still lists the phases it finds in
`sdl-out.raw`, and `media_audio.route_click_free`, but marks them INFO: they
count neither as a pass nor as a failure.

## Crash reports and planned reboots

Programs in `/boot/system/non-packaged/bin/ce-tests-final` (Jamfiles:
`bin ce-tests-final :`) run last, after the media tests, on every image,
with `--crash`: they may end the boot. `crashlog_test` does: it prints
`CE-INFO crashlog: entering the kernel debugger on purpose` and
`CE-HOST kdl_reboot`, then panics through upstream's `kdl` test driver
(added to harness images only). The harness answers that one debugger
entry instead of stopping the run: it waits for the prompt, lets QEMU
reset the machine on a guest reboot (QMP `set-action reboot=reset`; the run
uses `-no-reboot` otherwise), types `reboot`, and turns `-no-reboot` on
again. The debugger output is saved as `kdl-expected-<n>.log`. The test
keeps its phase in `data/ce-harness/crash-phase`; while it exists, the
runner runs only `crashlog_test` (as `running`/`exited`, which
`harness.tests_ran` counts) and powers off. The second boot checks the
saved report and enters the debugger again with `kernel_debugger()`; the
harness answers that second entry with Alt+SysRq+B (monitor `sendkey
alt-sysrq-b`) instead of `reboot` (F-59); the third boot checks that
report. `crashlog.debugger_hint` (host) wants every entry's output to end
with the closing lines that say how to keep the report ("To keep this
report, restart with "reboot" (or Alt+SysRq+B, or Ctrl+Alt+Del)") and
one entry answered with Alt+SysRq+B.

Between the marker line and the next `CE-HARNESS START`, only the expected
panic and the debugger's welcome are not kernel problems; any other panic
there still is. `crashlog.debugger_reboots` (host) wants all three entries
answered and four runner starts. Boots after such a reboot get a stall
limit of at least 240 s (they are slow in QEMU without KVM).
`--other-systems` and `--installer-upgrade` put
`data/ce-harness/no-final-tests` into their image copy, so these programs
do not run there.

## LinuxKPI

LinuxKPI (`src/libs/compat/linuxkpi`, from LinuxKPI_HaikuOS) runs Linux
drivers on Renga; its first driver, `mt7921e`, needs a MediaTek card, and
QEMU has no Wi-Fi device. To test the core anyway, every run attaches QEMU's
educational PCI device, `-device edu,dma_mask=0xffffff` (MMIO registers,
MSI, a DMA engine, a computation that interrupts when done; QEMU
`hw/misc/edu.c`), and harness images carry `lkpi_pcitest`, LinuxKPI_HaikuOS'
test driver written against the Linux API only (it would match MediaTek
cards too, so it is never in release images). Matched against edu, its
probe runs a functional test through LinuxKPI and prints `edu: <check>
PASS|FAIL` lines: MMIO, an MSI interrupt raised on request and one at the
end of a computation, a coherent DMA buffer to the device and back,
`dma_map_single()` of buffers above the device's DMA mask in each direction
(bounced by the DMA API) with `dma_sync_single_for_cpu()`, `timer_list`,
delayed work and an `hrtimer` (each fired, and each cancelled before it
fired). Then it declines the device, so Haiku unloads it again.

`linuxkpi_test` loads it four times by changing the binary's modification
time (devfs reloads updated drivers none of whose devices is open, once a
second; writing a driver name to `/dev` as `src/bin/rescan.c` does is
refused by today's devfs), reads the driver's lines back from the syslog
and reports the edu checks, LinuxKPI's own load-time self-test
(`selftest_*`), that every load ran and the later ones passed too, that the
kernel's area count stays put from the second load on, and that the system
package has `mt7921e`, its firmware and the Manager's data. The host check
`linuxkpi.edu_no_clamp` fails if the device printed `EDU: clamping DMA`
(an address above its mask reached it). At 24 bits every streaming buffer
is above the mask; at edu's default 28 bits none of 64 `kmalloc()` buffers
of a 1 GiB guest was, so the bounce path went untested.

### The Mesa upgrade (network)

`--mesa-upgrade` (renga-* images, hard disk) checks the batch 14 Mesa
upgrade (roadmap decisions log, 2026-11-27, option C) the way a user makes
it, from the published Renga repository. It is the only run with a
network: QEMU's user-mode network (`-nic user,model=e1000`; NAT, DHCP and
DNS from QEMU) instead of `-nic none`, so it depends on GitHub Pages and
is never part of the normal runs or the sweep. The image is built with
2000 MB (`MESA_UPGRADE_IMAGE_SIZE`), the guest gets at least 2 GB, and a
copy of the image is booted twice with its writes kept, with
`mesa_upgrade_test` enabled by a flag file (`data/ce-harness/mesa-upgrade`)
and the tests that end a boot left out; pass `--only mesa_upgrade`.
Selecting `mesa_upgrade_test` with `--only` but without `--mesa-upgrade`
(as `renga-test mesa` does) is refused (exit 64): it would pass with no
checks. All other runs get `-nic none` (`nic_args()`, checked by
`selftest.py`):

1. `upgrade`: once `techniix.github.io` resolves, one `pkgman install
   libglvnd mesa mesa_devel mesa_eglvnd mesa_lavapipe` that also removes
   mesa_swpipe. pkgman cannot name a package to remove in an install, and
   `-y` fails on any solver problem, so the test answers it like a user:
   tries ending in `q`/`no` (no change) read each problem, and the
   solution taken is the one that allows the deinstallation of
   mesa_swpipe (a vendor change or a replacement is also accepted,
   anything else fails); the planned changes must remove nothing else;
   then the real run with `yes`. Then the active versions, and OpenGL in
   fresh processes (below), GLInfo and GLTeapot.
2. `after`: the upgraded system boots to the desktop (app_server and the
   session: Deskbar, or FirstBootPrompt in the first-login phase of
   harness images, where the test then starts Deskbar and wants it
   running), the versions are still active, and the OpenGL checks run
   again.

The solver upgrades more than the five packages: the plan of the first
QEMU run (2026-11-27) also upgraded gcc_syslibs and gcc 13.3.0 to 15.3.0,
expat and mpfr, and installed llvm21_libs, vulkan_loader and
libglvnd_devel from HaikuPorts; only mesa_swpipe was removed.

The OpenGL check is a child process per Vulkan loader setup: `no_icd`
(`VK_ICD_FILENAMES` and `VK_DRIVER_FILES` name a file that does not exist)
and `lavapipe` (only lavapipe's ICD file, `add-ons/vulkan/icd.d/lvp_icd.x86_64.json`). A double-buffered BGLView must
report llvmpipe, OpenGL 4.x and GLSL 4.x, and a frame cleared to
64,128,191 with a red square in the middle must read back with those
colours (`glReadPixels` before `SwapBuffers`). GLInfo must still run after
5 s; GLTeapot after 10 s, with its window (from scripting, captured with
`BScreen::GetBitmap`) in at least 16 colours and 2% not its background.
Host check: `mesa_upgrade.setup`.

Since batch 15 (option A, decisions log 2026-11-27) the image itself ships
libglvnd 1.7.0 and mesa 26.3.0 (with the package marker, M-4, revisions
1.7.0-101 and 26.3.0-102), so the transaction above has
nothing left to do on a new image; it describes the move from a batch 14
image. `mesa_image_test` (suite `mesa_image`, suite directory `mesa`,
renga-* images, every run, no network) checks the image instead: the
active packages (libglvnd and libglvnd_devel 1.7.0-101, mesa, mesa_devel,
mesa_eglvnd and mesa_lavapipe 26.3.0-102, gcc_syslibs 15, llvm21_libs 21,
vulkan_loader 1.4), no mesa_swpipe or llvm12_libs (`mesa22_gone`), then
the same OpenGL, GLInfo and GLTeapot checks. Run it alone with
`tools/renga/renga-test mesa_image --profile renga-raw` (`renga-test mesa`
also selects `mesa_upgrade_test` and is refused, see above).

### Package integrity (network)

`--package-integrity` (renga-* images, hard disk; maintainer direction M-3,
batch 17) checks that pkgman and the package repositories never replace
Renga's own work: the system packages built from this tree (`haiku`,
`haiku_devel`, `haiku_loader`, `renga_wayland`, ...: an `hrev` in the
version) and Renga's builds of ports (vendor "Techniix": libsdl3, libsdl2,
libglvnd, mesa, ...). Like `--mesa-upgrade` it gets QEMU's user-mode
network and depends on GitHub Pages and HaikuPorts' servers, so it is never
part of the normal runs or the sweep. One boot of a copy of the image with
the flag file `data/ce-harness/package-integrity`; pass
`--only package_integrity`. `package_integrity_test` (suite
`pkg_integrity`, directory `package_priority`), once both servers resolve
and after `pkgman refresh`:

1. `full_sync.*`, `update.*`: the plans of `pkgman full-sync` and `pkgman
   update`, answered `no` (nothing changes) and copied to the serial log
   (`CE-INFO full_sync plan: ...`). `.system` and `.techniix`: such a
   package may only be upgraded to a newer version from the Renga
   repository; a downgrade, a replacement from HaikuPorts or Haiku, or an
   uninstallation fails, and so does a solver problem (no plan to read).
2. `install_plan`, `install`: `pkgman install sdl2_gfx` (HaikuPorts; needs
   libSDL2, which Renga's libsdl2 provides) plans only sdl2_gfx, then is
   applied.
3. `update_named.*`: the plan of `pkgman update libsdl3 libsdl2`, checked
   the same way.
4. `kept`: afterwards every protected package is still active with its
   vendor and its version or a newer one.

Every renga-* run (also without the flag, no network) checks:

- `priorities`: the configured priorities are Renga 1 and HaikuPorts 2;
  Haiku's repository is not configured on Renga images since batch 17
  (decisions log 2026-11-29; `HAIKU_RENGA_HAIKU_REPOSITORY = 1` ships it
  again), and if it is there, it must have 2.
- `image_pins`: the image ships Renga's haikuwebkit 1.10.0-103, libsdl3
  3.4.16-107 and libsdl2 2.32.74-101 (vendor Techniix), and sqlite
  3.53.4.0-1, lcms 2.20-1 and libpng16 1.6.59-1; Renga's ffmpeg6 6.1.6-101
  (vendor Techniix) with libiconv 1.19.1-1, xz_utils 5.8.4-1 and openjpeg
  2.5.4-1.
- `migration`: the boot job `x-vnd.Renga-repository_migration` (the haiku
  package's `/boot/system/boot/RengaRepositoryMigration`) has run: its
  marker exists and Haiku's repository has no config or cache. For a
  system installed from an older image it removes them once, logs it to
  `/boot/system/var/log/renga-repository-migration.log`, and leaves every
  other repository alone. In a `--package-integrity` run the harness plants
  Haiku's config, a cache file and a user's repository (`CEUserRepository`)
  in the image: the first two must be removed, the third kept (the test
  removes it before the pkgman checks).

The plan checks' details end with the repository caches they were made
from (`<name>:<sha256 prefix>`), so a new build on a server can be told
from a regression. A plan line that names a package but is not one of
pkgman's three forms fails the check, and a pkgman that keeps asking (more
than 256 KB of output) or runs longer than 300 s is stopped.

## Current suites

- **syslog_lines** (every image, `syslog_lines_test`, suite directory
  `posix_compat`; batch 20, upstream bug 72): kernel output reaches
  `/var/log/syslog` as whole lines. `whole_lines`: 200 numbered lines of
  about 200 bytes in one `_kern_debug_output()` burst, each found whole and
  once (the old sender cut lines at message ends, so syslog greps of
  boot-time lines were flaky); `part_line_sent`: output without a newline
  still reaches the syslog after the sender's 5 s timeout.
- **disk_engine** (every image, `disk_engine_test`, suite directory
  `storage`; F-24 first part): Renga's shared disk-management engine
  through `rengadisk`, on a 64 MiB disk image file in the home folder
  only: attach, a plan shown without writing, GPT with two partitions
  applied, the table backup and journal, refusals (the boot disk, a disk
  that is not an image, a step naming a missing partition), restoring a
  saved table, BFS format, detach. `rengadisk` is put into harness images
  by the test's Jamfile.
- **rld_fini** (every image, `rld_fini_test`, suite directory
  `runtime_loader`; fix/rld-fini-order): the runtime loader runs each
  image's term functions once, also when one of them `dlclose()`s a library
  while the program exits (sdl2-compat closing libSDL3, whose libglvnd
  finalizers then ran twice). Three libraries: A, `dlopen()`ed, opens B in
  its constructor and closes it in its destructor; B needs C. Each
  destructor logs its letter; per child (`exit`, `dlclose`): exit status 0,
  A, B and C once each, B before C. fix/rld-tls-hardening adds D (needs E),
  whose destructor calls a hook of the test, and three children checked for
  their exact log: `busy_dlclose` (`exit()` waits for another thread's
  `dlclose()` in progress), `join_loader` (a destructor run by `exit()`
  joins a thread that uses `dlopen()`: no deadlock) and `fork_dlclose` (a
  child `fork()`ed from such a destructor unmaps on `dlclose()`).
- **renga_depot** (renga-* images, `renga_depot_test`, suite directory
  `package_priority`; batch 12): Renga Depot's first part, through
  HaikuDepot's harness hook ('Trdp', harness images only): the window and
  its first menu are "Renga Depot", that menu has "Update all…" next to
  "Check for updates…", the repository column is "Source" with the labels
  Haiku, HaikuPorts, Renga (others by name; "Renga" since M-4 PR 5), and
  the Deskbar's Applications entry is "Renga Depot". Screenshot
  `renga_depot`. M-4 PR 5, with a second hook ('Trdb': install a package
  as the Install button does, the boundary question answered and the
  result window confirmed by the hook): `boundary_question` (installing a
  foreign package that would shadow an installed Renga test package asks
  first; Cancel installs nothing) and `boundary_replace` ("Install
  anyway": the result window marks "replaces a Renga package", the
  package is installed, the restore point line is reported).
- **installer** (`installer_test`): see "Installing over an existing
  installation"; only with `--installer-upgrade`.
- **pkg_integrity** (renga-* images, `package_integrity_test`, suite
  directory `package_priority`; batch 17): `priorities` in every run; the
  pkgman plan and install checks only with `--package-integrity`, see
  "Package integrity (network)".
- **mesa_upgrade** (renga-* images, `mesa_upgrade_test`, suite directory
  `mesa`; batch 14): see "The Mesa upgrade (network)"; only with
  `--mesa-upgrade`.
- **installer_ui** (renga-* images, `installer_ui_test`): the harness
  attaches "CETarget", a 64 MiB BFS disk made with `bfs_shell
  --initialize` holding a system package file
  `haiku-r1~beta5_hrev57937-1-x86_64.hpkg` and a user file (mkfs on a
  `diskimage` file in the guest refused to initialize it). The test checks
  `Installer --list-targets`, starts `Installer --target CETarget
  --begin` (no licence window, Begin pressed after the scan), checks after
  10 s that it is still waiting, takes screenshot `installer_modes`
  (`installer_ui.screenshots`; the mode window over the Installer), kills
  it and checks that CETarget is unchanged. For the window the volume is
  named "Haiku" (F-59: the target is `--target Haiku`), so the screenshot
  also shows "Rename the volume to "Renga"", checked; it is named
  CETarget again afterwards. (Talking to the Installer
  through messengers and scripting hung the test three times; not
  resolved.)
- **bootmenu** (renga-* images, `bootmenu_ui_test`): the Boot menu
  preferences. From the command line: `--set-timeout 7` writes the line
  and keeps every other line of the kernel settings file, `--set-default`
  and `--show`, `--set-timeout 0` removes the boot menu lines, `--list`
  runs. From the window (the messages its controls send, sent by the test):
  the file gets timeout 4 and the default, and the checkbox and spinner
  read back through scripting show it. F-59: "Show the system on each
  volume" off writes `boot_menu_volume_system false` (checkbox read back),
  and Restore defaults removes every boot menu line and keeps the others.
  Screenshot `bootmenu_preferences` (`bootmenu.screenshots`). The
  settings file is put back afterwards.

- **hw_cursor** (every image, `hw_cursor_test`; F-59): drag bitmaps in the
  hardware cursor. Test images only (the `data/ce-harness` marker) let the
  test put a stand-in in place of the accelerant's cursor hooks that keeps
  the image and position it is given, with a size limit, with or without
  `B_GET_CURSOR_MAX_SIZE`. A real drag (`CE-HOST pointer_button`) keeps the
  pointer in hardware with the composited image (size, hot spot, pixels),
  follows the pointer, falls back to the software cursor when the image is
  refused or over the reported limit, and the Input preferences switch
  turns it off and on.
- **screen_read** (every image, `screen_read_test`, `screen_read_direct`;
  F-59): `BScreen::ReadBitmap()` without the front buffer. A test hook
  (harness images only, `AS_TEST_SCREEN_READ`) switches back to the old
  front-buffer read for comparison: the new read equals it except around
  the pointer; without the cursor the window's pixel is under the
  pointer, with it the cursor matches the software cursor; a
  `BDirectWindow`'s content (front buffer only) is read; a window in an
  update session reads as its last completed frame, and the new frame
  after `EndUpdate()`; totals per source. The cost of 15 full-screen reads
  while the host moves the pointer, old and new way (engine locked,
  pointer waits), is printed as INFO.
- **compositor** (every image, `compositor_test`; Kasen phase 2, M-22
  item 2): `is_composited_desktop()` is false by default. With
  `ce-test.py --composited` (harness images only: it writes
  `~/config/settings/Renga/compositor-test`, which app_server reads
  besides the appearance setting) the desktop is composited, and the test
  checks that a window's colour is on the screen, that a window moved off
  another shows the lower one without it drawing again, that each shown
  window has a "window buffer" area and a hidden one's is freed, and that
  a `B_TRANSPARENT_WINDOW` shows the window behind it. front_copy's
  tear-free checks step aside on a composited desktop.
- **front_copy** tear-free checks (every image, `front_copy_test`; M-30,
  Kasen phase 1): on by default; 200 round-trip fills of one rectangle
  reach the screen in at most half as many copies and no more frames than
  the burst's time allows; the last colour is drawn; a fill after an idle
  moment is on the screen within 50 ms; no frames while idle;
  `AS_SET_TEAR_FREE` turns it off (each fill copied at once) and on. The
  Control Panel's Displays page has the switch (`control_panel_ui_test`).
  With `--displays 2` (virtio-gpu) `tearfree_retrace` wants the copies
  paced by the driver's retrace semaphore, released after each transfer
  to the host; the other QEMU drivers have none and pace by a timer.
- **webpositive_history** (every image, `webpositive_test`; F-57, batch 8):
  WebPositive's own `BrowsingHistory.cpp` built into the test: a file of
  8000 items with 100 duplicates loads in under 1 s, in the file's order
  and without the duplicates; 200 visits cost the same with 8000 items as
  with none (at most 3 times plus 50 ms, under 5 ms each); the saver
  thread writes all 2000 visits within 6 s; a visit right before quitting
  is written by the destructor (the test runs itself with
  `--history-child`). The user's history file is restored at the end.
- **webpositive_dark** (renga-* images, `webpositive_test`): a local page
  shows `prefers-color-scheme` in its title, read from WebPositive's
  window: light with light colours, dark after Appearance switches to dark
  colours while the page is open, dark when started with dark colours,
  light with the "follow dark appearance" setting off. Colours and
  WebPositive's settings are restored afterwards. No checks without
  WebPositive or a desktop.
- **tracker_menu** (every image, `tracker_menu_test`; F-59): Tracker's
  folder menus built ahead of time (`'Tnav'` builds one for the test): on
  by default; a folder of 400 files and 3 subfolders gives 403 items with
  and without prefetching; after the first build the next one is a cache
  hit, and so is a subfolder's first build and the Desktop folder's; a
  new file shows in the next build; the Tracker preferences switch
  (screenshot `tracker_prefetch_setting`) turns it off and empties the
  cache, and Defaults turns it on. Starts Tracker if it is not running
  (renga-* images) and quits it again at the end, so later suites run on
  the same desktop as before. Build times are INFO only.
- **screen_outputs** (every image, `screen_outputs_test`; batch 9
  regression test): one thread asks app_server for the screen's outputs
  (`get_screen_outputs()`, `AS_GET_SCREEN_OUTPUTS`) as fast as it can
  while the main thread switches workspaces 40 times and the mode between
  the current one and 800x600 ten times; every request must be answered
  with an output and app_server must still be the same team. Guards the
  crash seen in the batch 9 sweep (the request read the virtual screen's
  HWInterface without the screen lock while a configuration change had
  reset it); the race did not show in two runs of the old code in QEMU.
- **tracker_modern** (every image, `tracker_modern_test`; F-66, F-60,
  batch 9): a folder of 10 000 files opens and shows all of them while
  Tracker keeps answering (window, all-shown and longest-answer times as
  INFO); through Tracker's hook `kTestTrackerState` (harness images only):
  a folder with 10 000 bytes in four files (one a level deeper) is
  computed in the background as 10 000, its row in the list view shows
  "9.77 KiB" (screenshot `tracker_folder_sizes`), "Show folder sizes" off
  in the preferences shows "-" and on shows the size again; "Open
  Terminal here" is in a folder window's context menu only with its
  switch on, and starts a Terminal in that folder; Revert in the
  preferences restores "Hide dotfiles" without touching "List folders
  first" (screenshot `tracker_preferences_batch9`; an upstream bug, the
  check fails on the old code). The name-conflict question runs in the
  test program itself, which copies with Tracker's own engine
  (`FSMoveToFolder()`, libtracker) and answers by posting the buttons'
  messages: Keep both with "Apply to all" (screenshot
  `tracker_conflict_dialog`), Replace with "Apply to all", Skip then Keep
  both, Cancel, a folder kept as "d copy", a move that keeps both, and the
  classic question with the switch off. Quick Look shows a picture (`image`
  on images with a BMP translator, otherwise its icon and information;
  screenshot `tracker_quick_look`) and a text file and closes again, the
  space bar opens and closes it (not with the switch off); the batch
  rename's names (numbers as wide as the largest, the extension kept),
  "Edit name" with three items opening it (screenshot
  `tracker_batch_rename`), a name that exists refused, Rename renaming
  all, nothing with the switch off; type to filter on for new installs.
  Starts Tracker where it is not
  running and quits it again.
- **deskbar** (every image, `deskbar_test`; F-41, F-60, batch 9): the
  Deskbar's harness hooks (harness images only, `BarApp.h`) build the
  Deskbar menu as opening it does: "Search..." heads it, it builds in
  under 2 s (cold and warm times as INFO); Shutdown has "Restart into"
  with "Boot menu" and "Other systems..." when the boot state file is
  writable, and choosing "Boot menu" writes "menu" as the next start's
  one-shot choice (reset at once). The menu search: "2*(3+4)" gives 14
  first, "sqrt(2)^2" 2, "10%3" 1; four unit conversions; "terminal" and
  "5" give no calculation and "terminal" finds the Terminal; "wallpaper"
  finds the Control Panel's Backgrounds page; a new file is found by part
  of its name and, once a recent document, as one; StyledEdit's window
  menu gets "Recent documents" with it. The search window shows
  "2*21 = 42" first (screenshot `deskbar_search`) and opens the Terminal
  as Return does; each of the five switches turns its feature off and on;
  the Deskbar preferences show them (screenshot `deskbar_preferences`).
- **devnotify** (renga-* images, `media_devnotify_test`, before
  media_usb; F-59): the audio device agent. First run records the devices
  and asks nothing; QEMU's `usb-audio` plugged in brings the prompt
  (screenshot `audio_device_prompt`); "Switch to it" makes it the default
  output; pulled out, the previous one is back; "Not now" changes nothing;
  "Switch automatically" (screenshot `audio_device_policy`, the Devices
  page) switches without a prompt and back; "Do nothing" neither asks nor
  switches; Restore defaults; the default input stays. Leaves "do nothing"
  for that device, since later suites plug it in and out.
- **crashlog** (every image, `crashlog_test`): crash reports and System
  logs (roadmap F-51), over three boots of one QEMU session; see "Crash
  reports and planned reboots". Collector on made-up syslogs, an
  application crash (debug_server's report), the kernel report after a
  panic (reason, message, revision, CPUs with backtraces, memory, kernel
  images, syslog tail) and after `kernel_debugger()`, no report saved
  twice. On renga-* images also: the Deskbar entry, the notification at
  login (notification_server's window is shown), System logs opened on the
  report as a click on the notification opens it, the live log (a line
  logged now appears; component, level and search filters), the previous
  boot, "Save a report" from the window and the command line (the ZIP is
  read back: members, CRC of an inflated entry), and screenshots
  `crash_notification`, `systemlogs_crash`, `systemlogs_live`,
  `systemlogs_previous` (`crashlog.screenshots`).
  Batch 14: runs with this suite get two USB keyboards on their own xHCI
  controller (`kdlkbd1`, `kdlkbd2`); the first debugger entry is answered
  by typing "reboot" on the second through QMP `input-send-event`
  (`crashlog.kdl_usb_keyboard`; before, the debugger polled only one USB
  keyboard). A fourth boot: the third entry gets no key and the kernel
  restarts by itself after `kdl_unattended_restart` seconds (15, set by
  the test in the kernel settings file and removed again), showing the
  message and backtrace below "No key was pressed"
  (`crashlog.unattended_restart`); on renga-* images System logs shows
  and sets the setting (`crashlog.unattended_switch`). Before each entry
  the test waits until `bootstate boot` has confirmed the start
  (`crashlog.start_confirmed_<panic|user|unattended>`, up to 120 s):
  otherwise two unconfirmed starts in a row open the recovery menu, which
  `boot.menu` reports and which starts the last working state.
- **wlan_reload** and **driver_override** (every image,
  `wlan_reload_test`, `driver_override_test`; roadmap F-58, the
  maintainer's mt7921e boot panic): `fbsd_wlantest`, a net80211 driver
  with no radio that attaches to QEMU's `pci-testdev` (1b36:0005, given
  to every run) only when the test asks for it (a marker file), is
  attached, its vap deleted and the driver reloaded and unloaded: a KDEBUG
  kernel panicked on the second destruction of an interface's address
  lock (`if_detach()` and `if_free()` both destroyed it). driver_override:
  an older copy of a system driver in `non-packaged` (or `~/config/...`)
  gives way to the system's copy, with a syslog line, and a newer or
  user-only driver is still loaded; the crash report names the driver and
  hook a panic happened in (`driver: <path> (<hook>)`).
- **wlan_reorder** (every image, `wlan_reorder_test`; roadmap F-34): the
  mt7921e driver's A-MPDU receive reordering (mt76 `agg-rx.c`, compiled
  into the test with stand-ins for lists, locks, jiffies and delayed work)
  on a simulated clock: frames in order and swapped, a lost frame with
  slow traffic and with none (released after the 100 ms timeout, at most
  103 ms), the same with the RX path buffering a frame while the reorder
  work runs, a block-ack request, a window move, dropped duplicates, 3000
  frames with 2 % loss, and the `wlan.reorder.*` counters.

- **linuxkpi** (every image, `linuxkpi_test`): the LinuxKPI core
  (roadmap F-26), see "LinuxKPI" below. **linuxkpi_ui** (renga-* images,
  `linuxkpi_ui_test`): `lkpictl` (drivers, hardware, status of a driver
  that is not running, coverage, report), LinuxKPI Manager (window, the
  overview's text read through scripting, `--tab` to three tabs on the
  running instance; `--settings mt7921e` opens the driver's settings
  window, which has to show the "Card does the encryption" check box
  inside the window and fit on the screen, `settings_*`), System logs
  (FreeBSD/LinuxKPI driver lines filed under their driver,
  `hardware/linuxkpi.txt` in "Save a report"); screenshots
  `linuxkpi_overview`, `linuxkpi_drivers`, `linuxkpi_hardware`,
  `linuxkpi_compatibility`, `linuxkpi_settings_mt7921e`
  (`linuxkpi_ui.screenshots`).

- **media** (renga-* images): see "Media Kit tests". In the guest it checks
  recording from the fed card through the Media Kit and its recording gain,
  the output time source's rate while playing, the stream list with
  signatures, the loopback of everything and of one application, volume
  and mute (also that changing them does not click), routing, settings
  remembered by application and across a media service restart, and the
  default output switch.
- **media_ui** (renga-* images): with two applications playing ("Music"
  and "Browser", copies of media_test's player), one of them quieter and on
  the second card, it opens the Deskbar volume popup (`desklink
  --volume-control`: master volume, the output device menu shared with the
  Audio preferences, the applications, "Audio settings…"), the Media preferences (`Media`, and `Media
  --advanced-audio` with the output menus shown) and SoundRecorder recording
  one application (`SoundRecorder --input "What you hear: Music"`), checks
  each window is up and has the harness save `screen-volume_popup.png`,
  `screen-media_preferences.png`, `screen-media_preferences_advanced.png`
  and `screen-soundrecorder_application.png`. `media_ui.screenshots` (host)
  checks that all four were saved and are not blank.
- **sound_settings** (`media_sound_test`, renga-* images, before
  `media_test`): the Audio preferences (roadmap F-32, `src/preferences/
  audio`). With two players ("Music" on the left, "Browser" on the
  right), every page is shown and saved (`sound_output`, `sound_input`,
  `sound_applications`, `sound_devices`, and with advanced settings,
  after the output switch, the hot-plug and a search: 11 screenshots,
  `sound_settings.screenshots`), and every control is used as a click
  uses it, through the window's `'AuCt'` message (a control's value set
  and invoked, a menu item chosen; `'AuSt'` returns the window's state),
  then checked against what it changes: the master volume slider at -12
  (the mixer's master gain) and Mute, the output device menu (the default
  output and the card the mixer plays on, there and back), "Play a test
  sound" (1250 Hz at 0.25 in a loopback recording of the Audio
  preferences' own stream), the buffer size menu (the card's parameter),
  the resampling menu (advanced; the mixer's algorithm, windowed sinc by
  default),
  an application's volume (loopback level ratio on the mixer's scale) and
  mute, its output menu and "Low latency" switch (advanced), the input
  device menu with the level meter (it must show the fed tone's peak on
  the fed card and nothing on the other), the recording gain (-6 dB halves
  what the input records, and the card back at 0 dB afterwards), the device list (both cards; QEMU's
  `usb-audio` plugged in through `CE-HOST usb_audio add` must appear and,
  after `remove`, leave), the search ("microphone" leads to Input,
  "low latency" to Applications with the advanced settings shown) and the
  command line (`Audio --page applications --advanced`). The harness finds
  the phases in what the cards played (`sound_audio.*`): the master
  volume's level, nothing while muted, the default output on the second
  card and back, Browser routed to the second card while Music stays.
  Everything is put back for `media_test`.
- **media_usb** (renga-* images, last of the audio Media Kit tests): plugs QEMU's
  `usb-audio` in with the media services running. The device must be
  listed and get a node within seconds (no restart). One application is
  routed to it by name, another plays on the default output; then the
  device becomes the default output, is pulled out (both streams fall
  back to the first virtio card, the default output with them, the
  mixer connected again), and plugged in again (the saved default and the
  route return by themselves). Screenshots: `Media --device "QEMU USB
  Audio"` (the device's page with its feature unit controls, format and
  rate) and the Media preferences after the unplug. The harness finds the
  phases (`media_usb_audio.*`) in the last two `usb-<n>.wav` files and
  `audio.wav`, and checks the two screenshots (`media_usb.screenshots`).
- **codycam** (`media_video_test`, renga-* images, after the audio
  Media Kit tests): camera
  selection and preview with the synthetic video source every image
  carries (`video_producer_demo`, "Demo Video Producer"). The video
  sources CodyCam's Camera menu lists (the dormant nodes producing raw
  video), `CodyCam --camera "Demo Video Producer"` (window title, preview
  node fed by that source), a camera switch through the menu's message
  (the preview built again in the same window, the old node released),
  quit. Screenshots `codycam_preview` and `codycam_switched`, checked by
  the harness (`codycam.screenshots`).
- **virtual_camera** (`media_vcam_test`, renga-* images): the virtual
  camera (roadmap F-58, OBS Studio's O-12;
  `headers/private/media/VirtualCamera.h`). The flavor is listed among
  the video sources CodyCam's query finds; without a feeder it sends grey
  frames at the asked rate; a feeder's 160x120 red then green frames
  arrive scaled to the recorder's 320x240 in that order; the status
  parameter names the feeding team and size; a second feeder gets
  `B_BUSY`; `CodyCam --camera "Virtual Camera"` previews it (screenshot
  `virtual_camera_codycam`, `virtual_camera.screenshots`); after the
  feeder disconnects, grey frames and "none" again. F-58 batch 2: the
  status has its five values (`status_fields`); against a node of the
  test's own that stops reading, `WriteFrame()` with a timeout of 0
  returns `B_WOULD_BLOCK`, with 300 ms `B_TIMED_OUT`, the feed stays
  connected and `Disconnect()` returns at once (`stalled_*`, O-20).
- **media_codec** (`media_codec_test`, renga-* images): the encode/decode
  API (`headers/private/media/MediaCodec.h`, roadmap F-31 phase 4) and the
  FFmpeg plug-in's encoders behind it. `MediaWriter` writes two seconds of
  160x120 video at 15 fps (red, green, blue, white quarters) and audio
  (440 Hz left, 660 Hz right); `MediaReader` decodes the file again: the
  tracks with their codecs and sizes, every frame in the right colour,
  the audio's length and tones (Goertzel), and seeking where it works.
  Checked: WebM with VP9 + Opus and VP8 + Opus (float samples), Ogg Opus,
  Matroska with MPEG-4 + FLAC (16-bit and float samples), Ogg Vorbis, MP4
  with MPEG-4 + AAC, MP3, and FLV with Sorenson Spark (`flv1`) + AAC, each
  with a seek to 1 s that must land between 0.5 and 1.1 s;
  `ListCodecs("webm")` must list vp8, vp9, opus and vorbis.
- **video_accel** (`media_hwvideo_test`, renga-* images): the hardware
  video plumbing (roadmap F-31 phase 5,
  `headers/private/media/VideoAcceleration.h`) with the "software"
  reference back end (`software_video_accelerator`, in the harness
  images' non-packaged `add-ons/media/video_accelerators`), which
  implements the interface with FFmpeg in software. The roster loads it
  but does not choose it by itself (it is no hardware), chooses it by
  name (`RENGA_VIDEO_ACCELERATION=software`) and nothing with `off`; its
  capabilities; VP9 encoding through the interface (NV12 surfaces in
  areas, one colour per second, key frames asked for once a second) and
  decoding of those packets back to NV12 surfaces in order and in their
  colours; then the FFmpeg plug-in: `MediaWriter` encodes VP9 through the
  back end (the plug-in says so on stderr) and `MediaReader` decodes the
  file through it (the codec name ends in "(accelerated: software)",
  every frame in its colour) and, with `off`, in software.
- **media_stream** (`media_stream_test`, renga-* images): streaming through
  the FFmpeg plug-in's protocols (`FFmpegURLIO.h`, roadmap F-31 phase 4)
  on the guest's loopback interface (the harness attaches no network
  card). HLS: three one-second MPEG-TS segments written with
  `MediaWriter` and a playlist, served by an HTTP/1.0 server thread in the
  test; `MediaReader` opens `http://127.0.0.1:8093/index.m3u8`, all 45
  frames must decode in their segment's colour and the server must see
  the playlist and segment requests. UDP and RTP output: `MediaWriter`
  sends MPEG-TS to `udp://127.0.0.1:5004` and `rtp://127.0.0.1:5006`; a
  socket receives whole TS packets (sync byte every 188 bytes), RTP
  version 2 with payload type 33 and consecutive sequence numbers, and
  what arrived decodes again to the frames sent. The capture session's
  stream output: `Screenshot --record 3 --stream udp://... --system-audio`
  must send MPEG-TS with video and audio that decodes. MediaPlayer opens
  the HLS URL (screenshot `mediaplayer_hls`, `media_stream.screenshots`).
  RTMP: the guest has no network card, so the test runs FFmpeg's RTMP
  protocol in listen mode as the server (through libavformat, on
  `rtmp://127.0.0.1:19350/live/ce`); `MediaWriter` publishes three seconds
  of FLV (Sorenson Spark + AAC), the server must receive both streams and
  every video packet, and what it received must decode to the frames sent.
  SRT is not tested.
- **media_resample** (`media_resample_test`, renga-* images): the mixer's
  resampling quality (roadmap F-31). A 44.1 kHz stream of a pure tone
  (1.1 kHz, then 15 kHz) plays into the 48 kHz mix with each algorithm set
  through the mixer's parameter; the test records the stream's loopback
  and measures THD+N (everything but the tone, against the tone, over 16
  windows). The windowed sinc (32 taps, Kaiser window, 256 phases, the
  new default) must stay under -70 dB at 1.1 kHz and -50 dB at 15 kHz
  (the image at 18.9 kHz included) and beat linear interpolation by
  20 dB. Measured: drop/repeat -26.3 / -2.5 dB, linear interpolation
  -34.7 / -8.8 dB, windowed sinc -74.0 / -52.4 dB. New settings must
  default to the windowed sinc. (Not 1 kHz: the host looks for
  `virtio_sound_test`'s 1 kHz phase on the first card.)
- **media_drift** (`media_drift_test`, renga-* images): clock-drift
  correction of mixer sinks (F-31). A stream routed to the second virtio
  card goes through a sink that compares that card's clock with the
  mixer's (a least-squares line through 16 samples, one a second) and
  resamples the mix to the card's pace. QEMU's two cards do not keep the
  same pace (each follows its own audio back end: the second measured
  4800 to 8000 ppm slow, wandering by about 1000 ppm), so the test skews
  the second card's published clock by +6000 ppm with multi_audio's
  hidden `renga:clock_skew_ppm` test hook and checks the change: the
  estimate settles (full window, no restarts), moves by 6000 +- 1500 ppm,
  the sink produces as many more frames as the estimate says (within
  400 ppm), and comes back when the skew is removed. Two cards with
  their own crystals are needed to hear the correction.
- **html5_media** (`media_html5_test`, renga-* images): HTML5 media in
  WebPositive through the Media Kit (F-57 item 4). A local HTTP server
  in the test (byte ranges, a thread per connection) serves a WebM
  (VP9 + Opus) and an MP4 (MPEG-4 + AAC, index moved to the front with
  libavformat as web MP4s have it) clip with 440 Hz left and 660 Hz
  right, and a page with each. In-tree checks: `BNetworkAddress` resolves
  `127.0.0.1` at once without a network (it took 56 s and failed, so the
  HTTP streamer could not reach a local server), `BMediaFile` on each
  clip's URL decodes both tracks, and WebKit's audio path without WebKit
  (the decoded format handed to a `BSoundPlayer`, one `ReadFrames()` per
  callback) plays both tones cleanly. In WebPositive: `canPlayType()`
  answers for WebM, MP4, Ogg Vorbis, FLAC, MP3 and HLS, and both clips
  start playing ("playing" event); screenshots `html5_webm` and
  `html5_mp4` (`html5_media.screenshots`). WebPositive's own sound is
  logged, not checked: the packaged HaikuWebKit 1.10.0 plays it with gaps
  (WebM) or not at all (MP4), see the roadmap (F-57).
- **media_mixing** (`media_mixing_test`, renga-* images; batch 11): the
  rest of audio routing. Virtual devices (a stream routed to one is heard
  nowhere, left out of "What you hear", recorded by the virtual device's
  loopback), ducking (B lowered by the amount set while trigger A plays,
  released afterwards, off when switched off), microphone processing on
  the input the harness feeds (mute, noise gate with `CE-HOST audio_in` at
  -47 dBFS, automatic gain, 80 Hz high-pass with a 40 Hz/1 kHz tone pair,
  kept per device and removed when all off), several inputs at once (the
  fed input through a virtual device, not played back) and push-to-talk
  and the mute key with `CE-HOST key_hold f9|f10` through input_server's
  audio_keys filter and the audio device agent.
- **media_routing** (`media_routing_test`, renga-* images): the mixer
  interfaces of roadmap F-58 (OBS Studio's O-1 to O-4). Two child
  applications play 5100 Hz on the left and 5300 Hz on the right;
  loopback recordings check exclusions (`renga:loopback_exclude`: one,
  two, normalized, with an application selection, beside a plain
  loopback, cleared), routes by device name (`renga:routes`: to QEMU's
  USB audio before it exists, kept while absent, applied when it is
  plugged in, cleared; the host finds A's 5150 Hz in that device's
  `usb-<n>.wav`, `media_routing_audio.route_to_usb`), the "None (loopback
  only)" route (in the Output menu, out of "every stream", in the
  application's own loopback; the host finds its 5250 Hz on no card,
  `media_routing_audio.loopback_only_silent`) and loopbacks by team
  (`renga:loopback_team`: two processes of one signature told apart; 0
  selects by signature). F-58 batch 2 (O-17, O-18): each stream's team
  (`app_team`), and a team made loopback only for now before its stream
  connects (`transient_*`: listed, out of "every stream", in its team's
  loopback, forgotten when the team quits and not remembered for the
  next process, switching a playing stream both ways, an unknown team
  refused); the host finds its 5700 Hz on no card,
  `media_routing_audio.transient_silent`. Screenshots `routing_loopback_only` (Audio
  preferences) and `routing_loopback_only_media` (Media preferences),
  `media_routing.screenshots`.
- **media_latency** (`sound_latency_test`, renga-* images, last of the
  Media Kit tests): the low-latency audio mode (roadmap F-31,
  `headers/private/media/LowLatencyAudio.h`). A child process plays
  through `BSoundPlayer` with the buffer size left open, logs every
  callback and five 2 kHz bursts, each with `system_time()` at the start
  of its callback; the test records the mix through the loopback and
  converts each burst's performance time to real time with the mixer's
  time source as the buffer arrives: the latency from the callback to the
  card's playout as the Media Kit schedules it (the card's clock, not an
  acoustic measurement). Phases: normal mode (10 ms callbacks); the
  "Low latency" switch set through the mixer (the default output asked
  for 256-frame periods, the mixer's buffers following, the output's
  clock without steps); low-latency mode (callbacks of exactly 256 frames,
  steady, at most half the normal latency and 30 ms, a 6 s tone at
  3100/3300 Hz in the mix with at most one gap); the switch off (the card
  back to its default period after the game); `RENGA_AUDIO_LOW_LATENCY=1`;
  the device's "Buffer size" fixed at 512 frames and back; the Media
  preferences with the switch on and the device page (screenshots
  `media_low_latency`, `media_buffer_size`). On the host,
  `media_latency.device_continuous` looks for the tone on every card's
  recording: each piece of 5 s or more may have at most one gap (QEMU
  without KVM runs the guest slowly and ticks its audio every 10 ms), and
  `media_latency.screenshots` checks the two screenshots. Measured in the
  harness (TCG): about 50-80 ms normally, 16-25 ms in low-latency mode.
- **hda_eld**: the hda driver's ELD parser (HDMI/DisplayPort sinks:
  monitor name, connection type, LPCM channels, rates and sizes, other
  formats, speaker allocation, the output name and the multi_audio
  rates) with ELDs laid out after the HDA specification and CEA-861-D for
  an HDMI TV, a DisplayPort monitor and an AV receiver without a name,
  and five malformed ones it must refuse. Since the HDMI playback commit
  also the playback set-up of `hda_hdmi.h`: the audio InfoFrame bytes
  (HDMI after CEA-861-D with its checksum, DisplayPort as the InfoFrame
  SDP Linux sends, stereo and 8 channels), the stereo ASP channel mapping,
  the verb sequence for a pin and its converter in Linux's order (pin
  output, digital enable, channel count, 8 slots, InfoFrame off, index,
  bytes, best-effort transmission) for HDMI and DisplayPort, the rates
  and sample sizes from the sink's ELD (CEA-861 basic audio without one),
  and the choice of pin. QEMU emulates no HDMI codec: the verbs reaching a
  real codec need hardware.
- **devel** (renga-* images, `devel_test`): `haiku_devel` active and
  providing `renga_devel`, `haiku` providing `renga`, both with the vendor
  "Techniix" of the Renga repository (`system_vendor`), a package requiring
  both activating through the package daemon (it waits for the image's
  first-boot processing, up to 3 minutes), Renga's headers installed,
  gcc building an epoll program and one with `<sys/eventfd.h>`,
  `GpuPresent.h` and `HardwareCursor.h` from the default path without
  `-lgnu`; `ffmpeg -hwaccels` lists vulkan once Renga's ffmpeg6 is
  installed (reported as not checked before). Minimum images only report
  that they have no development files.
- **gamepad** (`gamepad_test`): virtual pads through `/dev/input/uinput`
  set up like an 8BitDo Ultimate 2C in X-input mode: evdev ioctls,
  packets, `SYN_DROPPED`, grab, force feedback timing, player numbers,
  battery, unplug, inotify and `BGamepad` hot-plug, the database mapping,
  the BJoystick node, and no hidraw node for QEMU's USB tablet (roadmap
  F-42).
- **sdl3_gamepad** (renga-* images, `sdl3_gamepad_test`): the system's
  libSDL3 (dlopen) with uinput pads: an Xbox 360 pad listed once by
  `SDL_GetGamepads()` with its name, type and evdev path, a button event,
  rumble reaching the device, a hot-plugged 8BitDo Ultimate 2C added and
  removed, and HIDAPI enumerating hidraw without errors; in child
  processes, SDL_Init(VIDEO|GAMEPAD) with SDL_CreateWindow() from a second
  thread, a B_QUIT_REQUESTED sent to SDL's BApplication from outside
  (SDL_EVENT_QUIT, the application stays, a window opens: OpenCE's crash
  with libsdl3 3.4.16-100 to -102), 200 starts in OpenCE's order (one
  thread with its own stack, OpenGL window, frames; run it with --smp 8 and
  --smp 2), and an idle frame loop with a pad open under 5 % of one CPU;
  minimum images
  only report that SDL3 is not installed. With HaikuPorts' libsdl3 it
  lists no gamepad (the bug found with OpenCE).
- **gamepad_protocol** (`gamepad_protocol_test`): the xinput driver's
  XInput/GIP code, usb_hid's HID-to-evdev mapping (built with
  `USERLAND_HID`) and the SDL mappings, with recorded and constructed
  packets; QEMU has no game controller.
- **gamepad_ui** (renga-* images, `gamepad_ui_test`): the Gamepads
  preferences' icon, window and switches (`Gamepads --get/--set`), and
  the agent's guide-button overlay (short press nothing, long press shown,
  switched off nothing); minimum images only report that the application
  is absent. Batch 11 (configurator polish): the layout family of six
  virtual pads by vendor and name (`Gamepads --family`), the six family
  pictures rendering from the application's resources, the connect notice
  naming the layout, Identify (`--identify`: rumble and the player LEDs
  run through, the pad's number afterwards), quiet notices behind a
  full-screen window (and full ones with `quiet_mode` off), "Don't show
  again for this controller" through the `--connected` window's button
  (screenshot `gamepad_connected`), and the Mapping tab's
  `<input>gamepad_keys` add-on: off by default, A/B and D-pad right as
  Space/Enter/Right in a focused window, the right stick moving the
  pointer, guide and start held 3 s switching it off.
- **welcome** (renga-* images, `welcome_ui_test`): the first-boot
  Welcome's eight pages, its findings, the Quasar offer and the shortcut
  key choice; since batch 11 also a 20-point plain font, under which every
  shown paragraph on all pages must be as high as its text (screenshot
  `welcome_large_font`; the maintainer's larger font cut page 1 off).
- **uvc**: the UVC payload code of the usb_webcam media add-on
  (`addons/uvc/UVCPayload.cpp`) with replayed payloads: frames split into
  1024-byte payloads with 12-byte headers, the FID toggling, EOF set or
  not, header-only payloads, the ERR bit, a lost payload, invalid headers,
  a stream joined mid-frame; the YUY2 to `B_RGB32` conversion (BT.601);
  the default Huffman tables that MJPEG frames leave out. QEMU 8.2 emulates
  no USB video device, so the driver's USB side needs a real camera.
- **nvme**: one NVMe controller with two namespaces (48 MiB with 512-byte
  blocks, 80 MiB with 4096-byte blocks, each with an MBR partition). Checks
  that both are published (`/dev/disk/nvme/<id>/raw` and
  `/dev/disk/nvme/<id>/ns2/raw`) with the right size and block size, that
  writes to one never reach the other, I/O through the partition devices, an
  unaligned write on the 4K namespace, trim and flush. The harness then
  checks on the host that each backing file holds exactly what was written
  to that namespace and that the trimmed space was freed.
- **pkgfs** (`packagefs`, batch 14): packagefs rolls back a package
  activation that fails part-way. Three small packages made in the guest
  (`package create`) and installed in the home location with `pkgman
  install -H -y -R`: a symlink `data/ce_pf/inc/GL`, then a package with a
  directory at that path, which must fail without leaving anything; once
  the first is uninstalled `data/ce_pf` must be gone (the old code kept the
  failed package's directories, held by freed nodes: a use-after-free panic
  on the next activation, hardware report); a third package in the same
  directories then installs and uninstalls cleanly.
- **pkg_priority**: builds two small package repositories in the guest
  (`package create`, `package_repo create`) that offer the same package,
  with equal priorities in their own `repo.info` but configured priorities
  1 and 2, the preferred one with the older version. `pkgman install -R`,
  answered "no", has to plan the package from the repository with priority
  1. Nothing is installed; the test removes what it made.
  Vendor change (2026-11-14): a package from vendor "Haiku Project"
  installed from its file, the same package with revision 100 from
  "Techniix" in a repository with the better priority; `pkgman update -R`
  (answered "no") must plan the upgrade (before: "Nothing to do"). A newer
  package from another vendor must not be offered. The test packages are
  uninstalled again.
- **pkg_autoremove** (`package_autoremove_test`; RenkuOS #241, #242 and
  #485, batch 21): pkgman's autoremove and hold with a local repository
  (other repositories moved aside, no network). Installing a package
  lists its dependency in `administrative/auto_installed_packages`;
  uninstalling removes the dependency unless it was asked for first, or
  the switch (`on_uninstall off` in `/boot/system/settings/
  package-autoremove`, Renga Depot's Settings) is off; `autoremove` and
  `mark-auto`; a held package stays at its version through `update` and
  `full-sync` until `unhold`. An install that commits while package_daemon
  handles the file events of an earlier change waits for it
  (`busy.install_waits`). The test removes what it made.
- **pkg_boundary** (`package_boundary_unit_test`; M-4,
  `docs/design/renga-package-boundary.md`): the Renga package boundary's
  rules against `RengaBoundary` in libpackage, with package infos built in
  memory (no solver, no network): the marker and the transition rule
  (vendor Techniix alone is not Renga's), `Origin()` for every label,
  crossing rules 1-4 with both non-shadow exceptions, rule 3's pairs,
  home before system, the allowed cases, the image's list of system
  package names, the switch's settings (missing or garbage means on) and
  the confirmation pairs (`unit.*`). `marker.coverage`: every package in
  `/boot/system/packages` built from this tree provides `renga_package`;
  packages that count as Renga's only through the transition rule are
  listed as "Renga (unmarked)". `marker.system_list`: the haiku package's
  `data/package-boundary/system-packages` names `haiku` and `haiku_loader`,
  and every name on it is an installed, marked package.
  `daemon.backstop.*` (`package_daemon_backstop_test`, M-4 PR 3): a raw
  client commits transactions straight to package_daemon (no pkgman, no
  solver). Replacing the Renga test package with a foreign build of its name
  is refused with `B_TRANSACTION_RENGA_PACKAGE_REPLACEMENT_REFUSED` (1000)
  and nothing changes, without a confirmation, as an old client's message,
  with a wrong or reversed pair, and as a shadow from home; the exact pair
  is committed; foreign back to Renga, an unrelated foreign package and
  `guard off` are accepted.
  `override.restore_point*` and `cleanup.keeps_restore_point`
  (`package_boundary_test`, M-4 PR 4): after an override the new state
  directory's `restore-point` note has `reason renga-replacement 1` after
  the activation, `renga-replaced` holds the pair, the directory holds the
  replaced Renga package, the label reads "Before replacing Renga packages,
  ..." and pkgman prints it (for home only the old state's path); with
  `guard off` a crossing is labelled too; with package_daemon's
  fault-injection file `administrative/renga-test-fail-restore-point-note`
  the transaction is refused with nothing changed; a clean-up keeping one
  state leaves the labelled one. M-4 PR 5: `cleanup.keep_n_restore_points`
  (`keep_restore_points 1` in the switch's file keeps only the newest
  labelled state) and `switch.off` (the switch written with
  `RengaBoundary::WriteSettings()`, off: the update takes the foreign
  build and warns).
- **background_agents** (`background_agents_test`, renga-* images):
  `gamepad_agent`, `crash_report_notifier` and `audio_device_agent` have
  `B_BACKGROUND_APP` in their app flags; after boot no Renga server or
  agent runs as a foreground application (it would show in Deskbar), the
  gamepad agent runs as a background app, and neither Gamepads nor System
  logs was started for agent work.
- **toolchain** (`toolchain_test`; checks only in images built with
  `ce-test.py --toolchain`, which adds HaikuPorts' nodejs24, python3.14, gn,
  ninja and llvm23 clang/lld from `tests/toolchain/haikuports.pins`; use a
  renga-* profile): the Chromium build readiness gate. `node -e`, 40 node
  starts with a large heap, a node script with worker_threads, fs and
  child_process, python3, gn, ninja, `clang -fuse-ld=lld`, Chromium-HaikuOS'
  `tools/renga-probe.c` built and run as its `renga-tests.sh probe` does,
  and that all of them are native programs. Other options for this kind of
  run: `--cpu max` (a richer emulated CPU without KVM) and
  `--linux-chromium` (Alpine's Chromium in the Linux root for
  `renguin.chrome.*`; batch 17, R6: `chrome.sandbox_layers`,
  `chrome.sandbox_sigsys` and `chrome.sandbox_page` read chrome://sandbox
  over the DevTools pipe and trap a renderer's forbidden call, with
  `linux/chrome-sandbox-probe.c`).
- **renguin** (`renguin_test`, x86_64): Linux programs under Renguin
  (roadmap F-27). The Linux test programs in `tests/renguin/linux` (from
  Techniix/Renguin) are built with the build host's Linux gcc during the
  image build (raw ones without a C library, branded Linux; static glibc
  ones), installed in `/boot/system/non-packaged/data/renguin-tests`,
  run from `/tmp` and compared with `expected.txt` (exit status and
  output); `module` and `native_after` too. Programs in the test's
  `kPending` list are printed as CE-INFO lines, not counted (none now).
  Harness images also carry a Linux root in
  `/boot/system/non-packaged/compat/linux`, built by
  `tests/renguin/root/build-root.sh` from Alpine 3.24's minirootfs and a
  few packages (GNU coreutils), pinned with SHA-256 in `alpine.pins` and
  downloaded once into the download directory (a package Alpine replaced
  is taken in its current version, by `build-flatpak-root.sh` too since
  batch 20, with a "gone from Alpine" line in the build log: run
  `root/update-pins.py alpine.pins` then; host test
  `test-replaced-pin.sh <script>`), plus the `dyn/` programs
  linked dynamically against musl (ld-musl) and the build host's glibc
  (ld-linux, copied in). Absolute links become relative ones, `/tmp` is
  Haiku's, `/etc/resolv.conf` links to Haiku's network settings. Checks
  `root.present`, `dyn.hello_musl`/`_glibc`, `dyn.busybox`,
  `dyn.busybox_applets`, `dyn.coreutils`, `dyn.net_musl`/`_glibc` (TCP
  and UDP over IPv4 and IPv6, AF_UNIX, socketpair, SCM_RIGHTS, socket
  options and timeouts, getaddrinfo, getifaddrs and if_nameindex over
  netlink, an RTM_GETROUTE dump), `dyn.fds_musl`/`_glibc` (epoll,
  eventfd, timerfd, signalfd, inotify, memfd with seals), `dyn.wget`
  (busybox wget from a busybox nc server), `dyn.ip` (busybox ip over
  netlink and ifconfig over SIOCGIF* ioctls), `dyn.resolv_conf` when
  the machine has a name server, and (batch 17, R8) `dyn.udev_musl`:
  the root's libudev-zero (ISC, Alpine's community repository, pinned in
  `alpine.pins`) on Renguin's `/sys` and uevents, from
  `dyn-udev/udev-check.c` (musl only). `libc-sysfs` checks `/sys` and
  `NETLINK_KOBJECT_UEVENT` directly. `libc-chromens` (R6) runs
  Chromium's namespace sandbox step by step: `clone(CLONE_FS)`,
  `/proc/self/fdinfo`, the zygote's `clone()` and ID maps, `chroot()` to
  `/proc/self/fdinfo/`.
  Since batch 14 (Steam groundwork) harness images also carry a Debian 13
  root beside it, in `/boot/system/non-packaged/compat/linux-roots/debian`
  (`tests/renguin/root/build-debian-root.sh`, packages pinned in
  `debian.pins`, `update-debian-pins.py` resolves them, `unpack-deb.py`
  keeps every path and link inside the root, resolving them as a chroot
  would; `test-unpack-deb.sh`, its test with crafted packages, runs first
  in every build of the root): glibc 2.41, libstdc++, dash and SDL2
  (17.6 MB to download once, 44 MB in the image), and in renga-* images
  Mesa's EGL, GLES and desktop GL with llvmpipe too (47.7 MB more, 240 MB
  in all); the dev layer that builds the test programs is another 11.4 MB
  to download. Harness minimum images are 512 MiB for it
  (`3rdparty/ce/build/RengaBuildProfiles`), and `boot_free` fails below
  128 MiB free on /boot. The `debian/` programs are
  built against the root's own libraries and run in it through Renguin's
  `chroot()`: `debian.present`, `debian.dash`, `debian.glibc_no_cache`,
  `debian.ldconfig`, `debian.ld_so_cache_used`, `debian.cxx`,
  `debian.sdl_game` (an SDL2 game, headless), `debian.sdl_gamepad`
  (batch 17, R9: SDL2 with Debian's libudev1 finds a uinput pad
  hot-plugged after `SDL_Init()` through the udev monitor; the root has
  `/run/udev/control`, the name systemd's libudev looks for) and, in
  renga-* images,
  `debian.gl_llvmpipe` (a failure there when the gl layer is missing).
- **renguin_ltp** (`renguin_ltp_test`, x86_64, renga-* images; batch 19,
  R19): a pinned subset of the Linux Test Project's system call tests
  under Renguin, the measure of `COVERAGE.md`. `tests/renguin/root/
  build-ltp-tests.sh` builds the 379 tests of `ltp.list` (LTP 20260930,
  static against Alpine's musl, branded Linux; `ltp.pins`) into renga-*
  harness images only (about 80 MB; LTP is GPL-2.0-or-later, never in
  the tree or a published image). One CE-INFO line per test (PASS, SKIP
  for TCONF, FAIL with LTP's reason, and the syslog after the first test
  a signal ends), then `renguin_ltp.subset`: at least `kLtpPassed` pass
  (205 since R19; the others are in `ltp-known-failures.txt`). Its own
  program because the run (about 4 minutes with KVM) would strain
  `renguin_test`'s watchdog; minimum images print one line and check
  nothing.
- **renguin.bench.\*** (in `renguin_test`; batch 20, R20): `linux/bench.c`
  times a `getpid` round trip, a futex and an epoll ping-pong between two
  threads, and fork plus exec of `/bin/true` (medians of 7 batches); each
  is reported as a multiple of one native system call timed in the same
  run. `bench.getpid` and `bench.spawn` fail 20 % above their baseline;
  `bench.futex` and `bench.epoll`, which spread up to 2.9x between runs
  under nested KVM, fail above twice it (`kBenchBaselines`).
- **wayland** (`wayland_test`, x86_64): Renga's Wayland compositor
  (roadmap F-43 phase C) seen by a native Wayland client on Renga's
  libwayland over `$XDG_RUNTIME_DIR/wayland-0`: the compositor runs,
  the socket exists, connect, the globals (compositor, subcompositor,
  shm, seat, data device manager, xdg_wm_base, viewporter, output), one
  wl_output per screen with the screen's size, the shm formats, an
  xdg_toplevel drawn from a memfd wl_shm buffer that appears on the
  screen (pixels counted with `BScreen::GetBitmap`; the harness saves
  `screen-wayland_shm_window` and checks `wayland.screenshots`), the
  clipboard both ways (a Wayland selection becomes `text/plain` on the
  system clipboard; system clipboard text reaches the client as an
  offer), and that the same compositor team survives the client's
  disconnect. With the Linux root (renguin), `linux_client` and
  `linux_clipboard`: the Linux Wayland client `wlclient-musl` (musl,
  Alpine's libwayland-client, through Renguin's sockets) shows its
  window (screenshot `screen-wayland_linux_window`) and its selection
  reaches the system clipboard. In renga-* images (the Debian root's gl
  layer), `linux_sdl_window`: the SDL2 game from the Debian root in a
  window (SDL's Wayland driver, GLES on llvmpipe; screenshot
  `screen-wayland_linux_sdl_window`). `switch_off` and `switch_on`: `Screen
  --wayland off|on` (the Screen preferences' "Show Wayland programs"
  switch) stops the compositor through the launch daemon (it stays
  stopped, the socket goes, the settings say disabled) and starts it
  again (a client connects); screenshot `screen-wayland_switch` shows
  the switch.
- **pointer**: absolute pointing devices, see "Mouse integration" above.
- **pointer_logic** (`pointer_logic_test`, no desktop needed): Adaptive
  pointer acceleration gives the same distance at 125, 500, 1000 and
  8000 reports a second for the same hand speed (within 3 %), equals
  Classic for a steady 125 Hz mouse; Classic gives Haiku's original
  numbers and depends on the rate; pauses, fractions, factor 0; the mouse
  add-on's grouping of a mouse's interfaces (join, keyless nodes,
  promotion).
- **pointer_rate** (`pointer_rate_test`, harness-only `ce_vmouse` driver):
  a virtual mouse moved at 1000 Hz while app_server holds the Desktop's
  window lock (`AS_TEST_STALL_INPUT`): no backlog replayed afterwards, the
  pointer catches up within 60 ms; presses, a drag, a double and a
  secondary click made meanwhile arrive in order at the right positions;
  a click at the end of a 2 s stall is not dropped (app_server's port
  holds 200 messages); Adaptive acceleration gives the same distance at
  1000 and 125 Hz after a rest (within 5 %); a mouse with two HID mouse
  interfaces is one device, moves with either, and shares its settings.
  On the code before the pointer fix 9 of its 20 checks fail.
  Latency (2026-11-14): `ce_vmouse`'s emulated USB mouse (`CE_VMOUSE_USB`,
  one report per poll, polled with usb_hid's `MousePoller`) gives a quick
  flick (750 counts in 25 ms) at 1000 Hz (`latency.1000hz`) and 8000 Hz
  (`latency.8000hz`, stress); the pointer has to be at the end within one
  60 Hz frame (16.7 ms) of the hand stopping. An INFO line gives the same
  flick polled once per read, as usb_hid did before (about 170 ms).
- **posix_compat**: eventfd, timerfd, memfd, POSIX message queues, System V
  shared memory, the libc additions, user contexts, and TCP (keepalive,
  `TCP_INFO`, orderly and abortive close). `user_locks_test` (suite
  `user_locks`): libroot's `rw_lock` (app_server's `MultiLocker`),
  `pthread_rwlock_t` and libshared's `RWLockManager` when a signal
  interrupts a waiting thread (SIGCHLD, which interrupts even when ignored,
  and SIGUSR1 with a handler): the waiter must use no CPU time while it
  waits, get the lock within 3 s of its release, and the lock must be free
  afterwards. A second writer or a reader must wait for an `RWLockManager`
  write lock.
- **proc** (every image, `proc_test`; Chromium R-1, R-2, R-6): a memfd
  reopened through `/proc/self/fd/N`, `/proc/<pid>/fd/N` and `/dev/fd/N`
  (its own access mode, position and close-on-exec flag, the same node,
  writes refused, `PROT_READ` shared mapping sees the other descriptor's
  writes, `PROT_WRITE` mapping and `mprotect()` refused, seals shared,
  `O_TRUNC` refused when sealed), a temporary file reopened read-write,
  `ENOENT` for a closed descriptor and `ENXIO` for a socket;
  `/proc/self/maps` in Linux's format with the program's executable line
  (load base and inode right) and libroot; `/proc/<pid>/maps`;
  `/proc/sys/fs/inotify/max_user_watches` = 8192 and read-only;
  `/proc/cpuinfo` absent for native programs.
- **wayland_protocols** (x86_64 images, `wayland_protocols_test`; the
  2026-11-14 compositor batch): the new globals and versions (xdg_wm_base
  6, wl_seat 10, wl_output 4), xdg-output per wl_output, wl_fixes,
  wl_fixes v2 (`fixes_v2.*`: a retired spare global stays bindable past
  the 2 s grace until the v2 client acks, then goes; bad acks are
  invalid_ack_remove), configure_bounds before the first configure and within the screen,
  wm_capabilities, xdg-decoration server-side (the window has a tab),
  client-side on request (no tab), unset_mode back to server-side, a
  second decoration object is already_constructed, the GTK 3 server
  decoration interface (Server mode gives a tab, Client and None none,
  release none, objects outliving their surface or left by a departing
  client; xdg-decoration wins on a toplevel with both), no frame without a
  decoration object (`decoration_*`), a never-shown toplevel's window
  goes with it (`unshown_toplevel_gone`), fractional scale, idle inhibit (the
  screen saver's inhibit port exists only while inhibited), cursor shape,
  wl_keyboard 10/9 repeat_info, primary selection and the lazy clipboard
  between two connections (private type read from the source, only the
  mapped text on the system clipboard, source not cancelled), pointer
  constraints and relative pointer objects, toplevel icon.
- **execinfo** (every image, `execinfo_test`; Chromium R-3):
  `backtrace_symbols()` on a program linked with lld's layout (a read-only
  segment before the executable one) at a non-zero image base: a static
  function's frame and an address in the data segment are attributed to
  the program with `+0xOFF` equal to the ELF virtual address (glibc's
  offset from the load bias), an exported function is named, an address in
  no image prints as `[0x...]`.
- **seqpacket** (every image, `seqpacket_test`; roadmap F-58, OBS
  Studio's O-13): `SOCK_SEQPACKET` UNIX sockets: message boundaries
  (10/3000/1 bytes), a message of 0 bytes, `MSG_TRUNC` (the rest of the
  message dropped), the peer's close, descriptors with their message only
  (a memfd shared, both ends of a pipe usable), room for 1 of 3
  descriptors (the message, `MSG_CTRUNC`, nothing leaked), descriptors
  with 0 bytes, and a bound listener with `connect()`/`accept()` passing
  a memfd. F-58 batch 2 (O-19): a message that can never fit the
  receiver's buffer gets `EMSGSIZE` at once (`too_large_emsgsize`,
  `too_large_dontwait`, `too_large_rcvbuf` with SO_RCVBUF 8 KiB,
  `too_large_after_shrink` for a sender waiting while the receiver
  shrinks its buffer, `too_large_dgram` for SOCK_DGRAM), while a message
  that fits but has no room yet still waits (`fits_but_full_waits`).
- **gpu_interfaces** (every image, `gpu_interfaces_test`; GPU item step
  1, M-35): `add_only` (`GpuPresent.h` v2 keeps every version 1 field and
  hook at its offset, checked at compile time), `c_headers` (the GPU
  headers compile as C), `surface_create` (`gpu_surface_create()` makes a
  surface since step 3a, `B_BAD_VALUE` for bad arguments). The syncobj
  suite's `driver_fence` checks the v2 driver fences
  (`generic/syncobj/v2`).
- **gpu_surface** (every image, `gpu_surface_test`; GPU item step 3a):
  `GpuSurface.h` composited, with area buffers: `create` (one surface per
  view), `info`, `import_refused` (another team's area, an image larger
  than its area, a driver descriptor), `shown` (PRESENTED and the colour
  on screen), `replaced` (RELEASED for the previous present), `mailbox`
  (a present replaced before an update is DISCARDED), `damage` (only the
  damage rectangle redrawn), `release_point` (signalled at release),
  `lost` (the view removed). Step 3b, a full-screen surface with the
  cursor hidden: on the VGA card `scanout_absent` (composited, no FLIP
  flag); with `--gpu virtio` (virtio-gpu, one output) `scanout_info`,
  `scanout_flip` (PRESENTED as FLIPPED), `scanout_release`,
  `scanout_covered` (a window over it: composited at once),
  `scanout_back` and `scanout_cursor` (the cursor shown: composited),
  plus the host checks `gpu_surface.scanout_shown` (the screenshot is the
  client's buffer) and `gpu_surface.scanout_covered` (the frame buffer is
  back, the buffer drawn around the window). Run it as
  `ce-test.py --gpu virtio --only gpu_surface_test`. Step 3c, with
  `--displays 2` (two outputs side by side), a surface covering output 1
  instead: `scanout_head_info`, `scanout_head_flip`, `scanout_head_other`
  (a window on output 0: still flipped), `scanout_head_covered` (a window
  on output 1: composited), `scanout_head_back`, `scanout_head_whole` (a
  view over both outputs: composited), plus the host check
  `gpu_surface.scanout_head_shown` (head 1 shows the buffer, head 0 the
  desktop; a composited buffer looks the same, so the FLIPPED checks are
  the ones that tell them apart).
- **appserver_fd** (every image, `appserver_fd_test`; roadmap F-58, the
  Quasar driver's R-1 prerequisite): descriptors sent to app_server with
  `BPrivate::app_server_send_fd()` (`headers/private/app/
  ServerFdTransfer.h`): the socket exists, a memfd goes over and
  app_server reads its size and bytes by token (`AS_CHECK_CLIENT_FD`), a
  token is used once, another team cannot take it, 64 in a row, -1
  refused, and app_server's serving thread is idle after a client's
  connection closed.
- **shortcut_keys**: Ctrl as the shortcut key, see above.
- **usb_audio**: plugs QEMU's `usb-audio` in while the guest runs and
  drives `/dev/audio/hmulti/usb/<n>` with the multi_audio add-on's ioctl
  sequence: the device's product string as its name, its one rate and
  format (others refused), the feature unit's mute and volume controls
  with QEMU's range (-127.996 to +8 dB in steps of 0.53125 dB) and their
  values read back, buffer cycles, frame counters and pacing in five tone
  phases (0 dB, -40 dB, muted, after a force stop, and while the device is
  pulled out), a force stop from a second thread. Pulled out while it
  plays, the waiting exchange must fail within 3 s (not time out), the
  node must go, and ioctls on the open handle must fail; plugged in again
  it must be published and play. The harness then finds the phases in
  `usb-0.wav` and `usb-1.wav` (`usb_audio_out.*`): each in one piece, the
  -40 dB phase at QEMU's level for it (0.6875 of the 0 dB phases), the
  muted one absent.
- **usb_audio_uac2**: the `usb_audio` driver's sources against a mock USB
  stack with a synthetic USB Audio Class 2 device, "Renga UAC2 Test DAC":
  high speed, a programmable clock source (six discrete rates, 44.1 to
  192 kHz) behind a clock selector, playback (24-bit 3-byte and 16-bit
  alternates, asynchronous with an explicit feedback endpoint) and capture
  (24-bit), feature units with mute and volume. The mock answers only the
  UAC2 forms of the class requests, checks every isochronous transfer as
  Haiku's xhci driver does, runs its endpoints in real time, plays and
  records a frame counter, and runs its clock 1000 ppm fast. Checks: rates
  from the clock's RANGE answer, the formats of both alternates, gain
  ranges from RANGE, volume and mute set and read back in UAC2 requests
  only, the input following the output on the shared clock, the clock set
  by SET CUR, the right alternates, playback and capture bit-exact (no
  frame lost, repeated or misplaced) at 44.1 kHz/24-bit and 48 kHz/16-bit,
  packets of only the two neighbours of the feedback's average (5.518 and
  6.006 frames per microframe), force stop, removal while playing (the
  exchange returns `B_DEV_NOT_READY` within 0.2 s, the node goes, the slot
  is free again), and the packet and feedback arithmetic (44.1 kHz at full
  speed, 11.025 kHz at high speed, 10.14 and 16.16 feedback values, and a
  10.14 value sent at high speed).
- **virtio_block**: flush and trim on two scratch disks, one offering
  DISCARD and one only WRITE ZEROES; the harness then checks on the host
  that the trimmed space was freed in the image files.
  It also grows the first scratch disk while the guest runs. The media
  changed flag that follows is cleared by whoever reads it first, the test
  or the kernel's once-a-second media checker; the check passes if either
  saw it (the checker logs "Media changed from <disk>").
- **virtio_sound**: drives `/dev/audio/hmulti/virtio_sound/*` with the same
  ioctl sequence and buffer-cycle rules as the multi_audio media add-on. It
  first tells the two cards apart by recording half a second from each
  (only the SDL card's input carries the fed tone). On the other card it
  plays four tone phases (initial start, restart after force-stop, after a
  44.1 kHz format change, after reopening) and checks the description,
  formats, buffer layout, buffer cycles, frame counters and real-time
  pacing; the harness then checks that every phase is present in
  `audio.wav`, on the right channels, without gaps or corruption. On the SDL
  card it records five phases (48 kHz, after a tone change, after a
  force-stop, at 44.1 kHz, after reopening with longer periods): record
  cycles and frame counters advance one period at a time, capture runs in
  real time, and each channel carries the tone the harness fed, at the
  right level, with no gap (Goertzel purity per 100 ms window). It also
  checks that capture on the card without input does not disturb playback,
  and that playback works without record buffers.

## Revision tags

The build names itself after the nearest upstream `hrev` tag. On Renga
commits the revision also names the commit and its date, for example
`hrev57937+412 (Renga 1a2b3c4d 2026-11-12)`, and says `modified` when
tracked files differ from HEAD (instead of git's `-dirty`); the cached
revision is determined again when HEAD or that state changes (F-59).
Images handed over for real-hardware testing are built with
`3rdparty/ce/build/build-handover-image [<profile>...]` (default
`renga-anyboot renga-raw`), which refuses a tree with modified, staged or
untracked files, drops the cached revision and prints the revision the
images carry; `--check-only` only checks. The
`Renga hrev tag` workflow (`.github/workflows/ce-hrev-tag.yml`) publishes that
tag automatically on every push to `ce/main`, so a fresh clone of the fork
builds without setting `HAIKU_REVISION`. Fetch it with `git fetch --tags
origin`. If ce/main is rebased onto a newer upstream revision, the next push
publishes the new tag; "Run workflow" on the Actions tab does the same on
demand.
